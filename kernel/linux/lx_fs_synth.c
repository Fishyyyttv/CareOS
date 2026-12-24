/* CareOS kernel/linux/lx_fs_synth.c -- the files Linux programs expect that no
 * disk holds: /dev devices, /proc, /sys and CareOS's own /etc files.
 *
 * Every entry is a fresh node made when the walk looks it up; a file's text is
 * generated then, so an open file reads one consistent snapshot (as Linux's
 * seq files do per open). Nodes are freed with their last reference. */
#include "lx.h"
#include "lx_vfs.h"
#include "pageref.h"
#include "pcache.h"
#include "cred.h"

#define SYNTH_DEV_DEV  0x0005u     /* devtmpfs */
#define SYNTH_DEV_PROC 0x0016u     /* proc */
#define SYNTH_DEV_SYS  0x0017u     /* sysfs */
#define SYNTH_DEV_ETC  0x0018u     /* CareOS's /etc files */

enum {                              /* what a node is */
    K_FILE = 1, K_LINK, K_DEVNULL, K_DEVZERO, K_DEVFULL, K_DEVRAND, K_DEVTTY, K_DEVPTY, K_DEVPTS,
    K_DEVROOT, K_PROCROOT, K_PID, K_PIDFD, K_PIDTASK, K_PSYS, K_PSYSK, K_PSYSVM, K_PSYSFS, K_PSYSINO, K_PNET,
    K_SYSROOT, K_SYSDEVICES, K_SYSSYSTEM, K_SYSCLASS, K_SYSNET, K_SYSIF, K_SYSCPU, K_EMPTY, K_ETC,
};

typedef struct snode {
    lx_node_t n;
    u8 kind;
    u32 pid;                        /* /proc/<pid>/... */
    char *text; u64 len;            /* file contents or link target */
    lx_node_t *under;               /* /etc: the disk's directory */
    u32 fd1;                        /* /proc/<pid>/fd/<n>: n + 1 */
} snode_t;
#define S(n) ((snode_t *)(n))

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

/* ── text building ────────────────────────────────────────────────────────── */
typedef struct { char *p; u32 n, cap; bool oom; } tb_t;
#define TB_MAX (512u * 1024u)
static void tb_put(tb_t *t, const char *s, u32 len) {
    if (t->oom) return;
    if (t->n + len + 1 > t->cap) {
        u32 cap = t->cap ? t->cap : 256;
        while (cap < t->n + len + 1) cap *= 2;
        if (cap > TB_MAX) { t->oom = true; return; }
        char *np = (char *)kmalloc(cap);
        if (!np) { t->oom = true; return; }
        if (t->p) { kmemcpy(np, t->p, t->n); kfree(t->p); }
        t->p = np; t->cap = cap;
    }
    kmemcpy(t->p + t->n, s, len);
    t->n += len;
    t->p[t->n] = 0;
}
static void tb_s(tb_t *t, const char *s) { tb_put(t, s, (u32)kstrlen(s)); }
static void tb_c(tb_t *t, char c) { tb_put(t, &c, 1); }
static void tb_u(tb_t *t, u64 v) {
    char d[24]; int i = 23; d[i] = 0;
    do { d[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    tb_s(t, d + i);
}
static void tb_i(tb_t *t, i64 v) { if (v < 0) { tb_c(t, '-'); v = -v; } tb_u(t, (u64)v); }
static void tb_x(tb_t *t, u64 v, int width) {
    char d[20]; int i = 19; d[i] = 0;
    do { d[--i] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v || 19 - i < width);
    tb_s(t, d + i);
}
static void tb_kv(tb_t *t, const char *k, u64 v, const char *unit) { tb_s(t, k); tb_u(t, v); tb_s(t, unit); tb_c(t, '\n'); }

/* ── nodes ────────────────────────────────────────────────────────────────── */
static const lx_node_ops_t synth_ops, dev_ops;
static void s_release(lx_node_t *n) {
    snode_t *s = S(n);
    if (s->text) kfree(s->text);
    if (s->under) lx_node_put(s->under);
    if (n->name) kfree(n->name);
    kfree(s);
}
static snode_t *snew(u8 type, u8 kind, u32 mode, u32 dev, u64 ino) {
    snode_t *s = (snode_t *)kmalloc(sizeof *s);
    if (!s) return 0;
    kmemset(s, 0, sizeof *s);
    s->n.refs = 1; s->n.type = type; s->n.mode = mode; s->n.nlink = type == LX_NT_DIR ? 2 : 1;
    s->n.dev = dev; s->n.ino = ino; s->kind = kind; s->n.ops = &synth_ops;
    s->n.atime = s->n.mtime = s->n.ctime = (i64)(lx_realtime_ms() / 1000);
    return s;
}
/* A file holding t's text (taken over), or a link to it. */
static lx_node_t *from_text(u8 type, u32 dev, u64 ino, tb_t *t) {
    if (t->oom) { if (t->p) kfree(t->p); return 0; }
    snode_t *s = snew(type, type == LX_NT_LNK ? K_LINK : K_FILE, type == LX_NT_LNK ? 0777 : 0444, dev, ino);
    if (!s) { if (t->p) kfree(t->p); return 0; }
    s->text = t->p; s->len = t->n;
    s->n.size = t->n;
    return &s->n;
}
static lx_node_t *link_to(u32 dev, u64 ino, const char *target) {
    tb_t t = {0}; tb_s(&t, target);
    return from_text(LX_NT_LNK, dev, ino, &t);
}

static u64 ino_of(u32 pid, u32 slot) { return ((u64)pid << 12) | slot | 0x1000000; }

/* ── /dev ─────────────────────────────────────────────────────────────────── */
typedef struct { const char *name; u8 type, kind; u32 rdev; const char *target; } dent_t;
static const dent_t dev_ents[] = {
    { "null",    LX_NT_CHR, K_DEVNULL, 0x103, 0 }, { "zero",   LX_NT_CHR, K_DEVZERO, 0x105, 0 },
    { "full",    LX_NT_CHR, K_DEVFULL, 0x107, 0 }, { "random", LX_NT_CHR, K_DEVRAND, 0x108, 0 },
    { "urandom", LX_NT_CHR, K_DEVRAND, 0x109, 0 }, { "tty",    LX_NT_CHR, K_DEVTTY,  0x500, 0 },
    { "fd",      LX_NT_LNK, K_LINK, 0, "/proc/self/fd" },
    { "stdin",   LX_NT_LNK, K_LINK, 0, "/proc/self/fd/0" },
    { "stdout",  LX_NT_LNK, K_LINK, 0, "/proc/self/fd/1" },
    { "stderr",  LX_NT_LNK, K_LINK, 0, "/proc/self/fd/2" },
    { "shm",     LX_NT_DIR, K_EMPTY, 0, 0 },                       /* a tmpfs mounted over it */
    { "ptmx",    LX_NT_CHR, K_DEVPTY, 0x502, 0 },                  /* number 11: LX_INO_PTMX */
    { "pts",     LX_NT_DIR, K_DEVPTS, 0, 0 },
};
#define NDEV (sizeof dev_ents / sizeof dev_ents[0])

static lx_node_t *dev_node(u32 i) {
    const dent_t *e = &dev_ents[i];
    if (e->type == LX_NT_LNK) return link_to(SYNTH_DEV_DEV, 100 + i, e->target);
    snode_t *s = snew(e->type, e->kind, e->kind == K_DEVPTS ? 0755 : e->type == LX_NT_DIR ? 01777 : e->kind == K_DEVTTY ? 0666 : 0666, SYNTH_DEV_DEV, 100 + i);
    if (s && e->type == LX_NT_CHR) { s->n.rdev = e->rdev; s->n.ops = &dev_ops; }
    return s ? &s->n : 0;
}

/* ── generated files ──────────────────────────────────────────────────────── */
static void cpuid(u32 leaf, u32 sub, u32 r[4]) {
    __asm__ volatile ("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
/* The processors programs run on: the others, or the only one. */
static u32 cpus(void) { u32 n = smp_user_cpus(); return n ? n : 1; }
static void gen_cpu(tb_t *t, u32 no) {
    u32 r[4], v[4], ext[4] = {0}, l7[4] = {0};
    cpuid(0, 0, v);
    char vendor[13]; kmemcpy(vendor, &v[1], 4); kmemcpy(vendor + 4, &v[3], 4); kmemcpy(vendor + 8, &v[2], 4); vendor[12] = 0;
    cpuid(1, 0, r);
    if (v[0] >= 7) cpuid(7, 0, l7);
    char brand[49]; kmemset(brand, 0, sizeof brand);
    cpuid(0x80000000u, 0, ext);
    if (ext[0] >= 0x80000004u) for (u32 i = 0; i < 3; i++) cpuid(0x80000002u + i, 0, (u32 *)(brand + 16 * i));
    u32 e1[4] = {0};
    if (ext[0] >= 0x80000001u) cpuid(0x80000001u, 0, e1);
    u32 fam = (r[0] >> 8) & 15, model = (r[0] >> 4) & 15, step = r[0] & 15;
    if (fam == 15) fam += (r[0] >> 20) & 0xff;
    if (fam == 6 || fam >= 15) model |= ((r[0] >> 16) & 15) << 4;
    tb_s(t, "processor\t: "); tb_u(t, no); tb_s(t, "\nvendor_id\t: "); tb_s(t, vendor);
    tb_s(t, "\ncpu family\t: "); tb_u(t, fam);
    tb_s(t, "\nmodel\t\t: "); tb_u(t, model);
    tb_s(t, "\nmodel name\t: "); { const char *b = brand; while (*b == ' ') b++; tb_s(t, *b ? b : "x86-64 CPU"); }
    tb_s(t, "\nstepping\t: "); tb_u(t, step);
    tb_s(t, "\ncpu MHz\t\t: 2000.000\ncache size\t: 4096 KB\nphysical id\t: 0\nsiblings\t: "); tb_u(t, cpus());
    tb_s(t, "\ncore id\t\t: "); tb_u(t, no); tb_s(t, "\ncpu cores\t: "); tb_u(t, cpus()); tb_s(t, "\napicid\t\t: "); tb_u(t, no);
    tb_s(t, "\nfpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: ");
    tb_u(t, v[0]);
    tb_s(t, "\nwp\t\t: yes\nflags\t\t:");
    static const struct { u8 reg, bit; const char *name; } fl[] = {
        {3,0,"fpu"},{3,4,"tsc"},{3,5,"msr"},{3,8,"cx8"},{3,15,"cmov"},{3,19,"clflush"},{3,23,"mmx"},{3,24,"fxsr"},
        {3,25,"sse"},{3,26,"sse2"},{7,11,"syscall"},{7,20,"nx"},{7,29,"lm"},{2,0,"pni"},{2,1,"pclmulqdq"},{2,9,"ssse3"},
        {2,13,"cx16"},{2,19,"sse4_1"},{2,20,"sse4_2"},{2,22,"movbe"},{2,23,"popcnt"},{2,25,"aes"},{2,26,"xsave"},
        {2,30,"rdrand"},{6,0,"lahf_lm"},{6,5,"abm"},{5,3,"bmi1"},{5,8,"bmi2"},{5,9,"erms"},
    };
    for (u32 i = 0; i < sizeof fl / sizeof fl[0]; i++) {
        u32 w = fl[i].reg == 3 ? r[3] : fl[i].reg == 2 ? r[2] : fl[i].reg == 5 ? l7[1] : fl[i].reg == 6 ? e1[2] : e1[3];
        if (w & (1u << fl[i].bit)) { tb_c(t, ' '); tb_s(t, fl[i].name); }
    }
    if ((r[2] & (1u << 27)) && (r[2] & (1u << 28))) {   /* AVX only when the OS enabled XSAVE (OSXSAVE) */
        tb_s(t, " avx");
        if (r[2] & (1u << 12)) tb_s(t, " fma");
        if (r[2] & (1u << 29)) tb_s(t, " f16c");
        if (l7[1] & (1u << 5)) tb_s(t, " avx2");
    }
    tb_s(t, "\nbogomips\t: 4000.00\nclflush size\t: 64\ncache_alignment\t: 64\naddress sizes\t: 48 bits physical, 48 bits virtual\npower management:\n\n");
}
static void gen_cpuinfo(tb_t *t) { for (u32 i = 0; i < cpus(); i++) gen_cpu(t, i); }
static void gen_meminfo(tb_t *t) {
    u64 total = (u64)pmm_ram_mib() * 1024, free = (u64)pmm_free_count() * 4, cached = 0;
    pc_stats(&cached, 0, 0);
    cached *= 4;
    tb_kv(t, "MemTotal:       ", total, " kB"); tb_kv(t, "MemFree:        ", free, " kB");
    tb_kv(t, "MemAvailable:   ", free + cached > LX_RESERVE_FRAMES * 4 ? free + cached - LX_RESERVE_FRAMES * 4 : 0, " kB"); tb_kv(t, "Buffers:        ", 0, " kB");
    tb_kv(t, "Cached:         ", cached, " kB"); tb_kv(t, "SwapCached:     ", 0, " kB");
    tb_kv(t, "Active:         ", total - free, " kB"); tb_kv(t, "Inactive:       ", 0, " kB");
    tb_kv(t, "SwapTotal:      ", 0, " kB"); tb_kv(t, "SwapFree:       ", 0, " kB");
    tb_kv(t, "Shmem:          ", 0, " kB"); tb_kv(t, "CommitLimit:    ", total, " kB");
    tb_kv(t, "HugePages_Total:", 0, ""); tb_kv(t, "Hugepagesize:   ", 2048, " kB");
}
static void gen_stat(tb_t *t) {
    u64 up = timer_ms() / 10;                          /* USER_HZ ticks */
    u32 pids[64]; u32 np = lx_proc_pids(pids, 64);
    tb_s(t, "cpu  0 0 0 "); tb_u(t, up * cpus());
    for (u32 i = 0; i < cpus(); i++) { tb_s(t, " 0 0 0 0 0 0\ncpu"); tb_u(t, i); tb_s(t, " 0 0 0 "); tb_u(t, up); }
    tb_s(t, " 0 0 0 0 0 0\nintr 0\nctxt 0\nbtime "); tb_u(t, lx_realtime_ms() / 1000 - timer_ms() / 1000);
    tb_s(t, "\nprocesses "); tb_u(t, np);
    tb_s(t, "\nprocs_running 1\nprocs_blocked 0\nsoftirq 0\n");
}
static void gen_uptime(tb_t *t) {
    u64 ms = timer_ms();
    tb_u(t, ms / 1000); tb_c(t, '.'); if ((ms / 10) % 100 < 10) tb_c(t, '0'); tb_u(t, (ms / 10) % 100);
    tb_c(t, ' '); tb_u(t, ms / 1000); tb_c(t, '.'); if ((ms / 10) % 100 < 10) tb_c(t, '0'); tb_u(t, (ms / 10) % 100);
    tb_c(t, '\n');
}
static void gen_mounts(tb_t *t) {
    char *p = (char *)kmalloc(LX_PATH_MAX);
    if (!p) { t->oom = true; return; }
    u32 dev;
    for (u32 i = 0; lx_mount_at(i, p, LX_PATH_MAX, &dev); i++) {
        const char *src = "none", *type = "tmpfs", *opt = "rw";
        if (dev == 0x0810) { src = "/dev/sdb"; type = "ext2"; opt = "ro"; }
        else if (dev == LX_DEV_HOME) { src = "/dev/sdb"; type = "ext2"; }
        else if (dev == 0x0801) { src = "careos"; type = "careosfs"; }
        else if (dev == SYNTH_DEV_DEV) { src = "udev"; type = "devtmpfs"; }
        else if (dev == SYNTH_DEV_PROC) { src = "proc"; type = "proc"; }
        else if (dev == SYNTH_DEV_SYS) { src = "sysfs"; type = "sysfs"; opt = "ro"; }
        else if (dev == SYNTH_DEV_ETC) { src = "careos"; type = "careosfs"; opt = "ro"; }
        else if (dev < 0x0f10) { src = "rootfs"; type = "rootfs"; opt = "ro"; }
        else src = "tmpfs";
        tb_s(t, src); tb_c(t, ' '); tb_s(t, p); tb_c(t, ' '); tb_s(t, type); tb_c(t, ' '); tb_s(t, opt); tb_s(t, " 0 0\n");
    }
    kfree(p);
}

/* /proc/<pid>/... from that process, held while it is read. */
static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *s = path; *s; s++) if (*s == '/' && s[1]) b = s + 1;
    return b;
}
static void put_comm(tb_t *t, const lx_proc_t *p) {
    const char *b = base_name(p->exe);
    u32 n = (u32)kstrlen(b);
    tb_put(t, b, n > 15 ? 15 : n);
}
/* p's address space, held (exec may swap it and drop the old one meanwhile), or NULL. */
static lx_vm_t *proc_vm(lx_proc_t *p) {
    u64 f = lx_irq_save();
    lx_vm_t *vm = p->vm;
    if (vm) lx_vm_get(vm);
    lx_irq_restore(f);
    return vm;
}
static u64 vm_size(lx_vm_t *vm) {
    u64 s = 0, irq = lx_irq_save();
    for (u32 i = 0; i < vm->mm.n; i++) s += vm->mm.r[i].end - vm->mm.r[i].start;
    lx_irq_restore(irq);
    return s;
}
static void gen_status(tb_t *t, lx_proc_t *p) {
    cred_t *c = cred_of_tid((int)p->pid);
    u32 uid = c ? c->uid : 0, euid = c ? c->euid : 0, gid = c ? c->gid : 0, egid = c ? c->egid : 0;
    lx_vm_t *vm = proc_vm(p);
    u64 rss = vm ? lx_vm_rss_pages(vm) * 4 : 0, vsz = vm ? vm_size(vm) / 1024 : 0;
    if (vm) lx_vm_put(vm);
    tb_s(t, "Name:\t"); put_comm(t, p);
    tb_s(t, "\nUmask:\t0"); tb_x(t, p->umask, 3);
    tb_s(t, "\nState:\tR (running)\nTgid:\t"); tb_u(t, p->pid);
    tb_s(t, "\nNgid:\t0\nPid:\t"); tb_u(t, p->pid);
    tb_s(t, "\nPPid:\t"); tb_u(t, p->ppid);
    tb_s(t, "\nTracerPid:\t0\nUid:\t"); tb_u(t, uid); tb_c(t, '\t'); tb_u(t, euid); tb_c(t, '\t'); tb_u(t, euid); tb_c(t, '\t'); tb_u(t, euid);
    tb_s(t, "\nGid:\t"); tb_u(t, gid); tb_c(t, '\t'); tb_u(t, egid); tb_c(t, '\t'); tb_u(t, egid); tb_c(t, '\t'); tb_u(t, egid);
    tb_s(t, "\nFDSize:\t"); tb_u(t, LX_FD_LIMIT);
    tb_s(t, "\nGroups:\t\nVmPeak:\t"); tb_u(t, vsz); tb_s(t, " kB\nVmSize:\t"); tb_u(t, vsz);
    tb_s(t, " kB\nVmRSS:\t"); tb_u(t, rss); tb_s(t, " kB\nThreads:\t"); tb_u(t, p->nthreads);
    tb_s(t, "\nSigQ:\t0/0\nSigPnd:\t0000000000000000\nShdPnd:\t"); tb_x(t, p->pending, 16);
    tb_s(t, "\nCapEff:\t"); tb_x(t, euid == 0 ? 0x1ffffffffffULL : 0, 16);
    tb_s(t, "\nCpus_allowed:\t1\nCpus_allowed_list:\t0\nvoluntary_ctxt_switches:\t0\nnonvoluntary_ctxt_switches:\t0\n");
}
static void gen_pidstat(tb_t *t, lx_proc_t *p) {
    lx_vm_t *vm = proc_vm(p);
    u64 rss = vm ? lx_vm_rss_pages(vm) : 0, vsz = vm ? vm_size(vm) : 0;
    if (vm) lx_vm_put(vm);
    tb_u(t, p->pid); tb_s(t, " ("); put_comm(t, p); tb_s(t, ") R "); tb_u(t, p->ppid);
    tb_c(t, ' '); tb_u(t, p->pgid); tb_c(t, ' '); tb_u(t, p->sid);           /* pgrp, session */
    tb_s(t, " 0 -1 4194560 0 0 0 0 0 0 0 0 20 0 "); tb_u(t, p->nthreads);
    tb_s(t, " 0 0 "); tb_u(t, vsz); tb_c(t, ' '); tb_u(t, rss);
    tb_s(t, " 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
}
/* /proc/<pid>/maps: one line per region, under the address-space lock. */
static void gen_maps(tb_t *t, lx_proc_t *p) {
    lx_vm_t *vm = proc_vm(p);
    if (!vm) return;
    u64 irq = lx_irq_save();
    for (u32 i = 0; i < vm->mm.n && !t->oom; i++) {
        const lx_region_t *r = &vm->mm.r[i];
        u32 at = t->n;
        tb_x(t, lx_addr_out(vm, r->start), 8); tb_c(t, '-'); tb_x(t, lx_addr_out(vm, r->end), 8); tb_c(t, ' ');
        tb_c(t, (r->prot & LX_PROT_R) ? 'r' : '-'); tb_c(t, (r->prot & LX_PROT_W) ? 'w' : '-');
        tb_c(t, (r->prot & LX_PROT_X) ? 'x' : '-'); tb_c(t, (r->flags & 1u) && !(r->flags & LX_REGION_BRK) ? 's' : 'p');
        tb_c(t, ' '); tb_x(t, r->file ? r->foff : 0, 8); tb_c(t, ' ');
        const lx_node_t *f = (const lx_node_t *)r->file;
        if (f) { tb_x(t, (f->dev >> 8) & 0xfff, 2); tb_c(t, ':'); tb_x(t, f->dev & 0xff, 2); tb_c(t, ' '); tb_u(t, f->ino); }
        else tb_s(t, "00:00 0");
        const char *name = f ? f->name : (r->flags & LX_REGION_BRK) ? "[heap]" : r->end == LX_STACK_TOP ? "[stack]" : lx_vdso_name(vm, r->start);
        if (name) { while (t->n - at < 73 && !t->oom) tb_c(t, ' '); tb_s(t, name); }
        tb_c(t, '\n');
    }
    lx_irq_restore(irq);
    lx_vm_put(vm);
}

/* The target of /proc/<pid>/fd/<n>, or false if it is not open. */
static bool fd_target(lx_proc_t *p, u32 fd, tb_t *t) {
    if (fd >= LX_FD_LIMIT) return false;
    char *path = (char *)kmalloc(LX_PATH_MAX);
    if (!path) { t->oom = true; return true; }
    u64 irq = lx_irq_save();
    lx_fd_t *c = p->fdc[fd / LX_FD_CHUNK];
    lx_fd_t x = c ? c[fd % LX_FD_CHUNK] : (lx_fd_t){0};
    bool open = x.kind != LX_FD_FREE && x.kind != LX_FD_CLAIMED;
    if (open && (x.kind == LX_FD_FILE || x.kind == LX_FD_DIR)) kstrncpy(path, ((lx_file_t *)x.obj)->path, LX_PATH_MAX - 1);
    lx_irq_restore(irq);
    if (open) {
        switch (x.kind) {
        case LX_FD_FILE: case LX_FD_DIR: tb_s(t, path); break;
        case LX_FD_STDIO: tb_s(t, "/dev/tty"); break;
        case LX_FD_PIPE_R: case LX_FD_PIPE_W: tb_s(t, "pipe:["); tb_u(t, (u64)(uintptr_t)x.obj >> 4 & 0xffffff); tb_c(t, ']'); break;
        case LX_FD_SOCK: tb_s(t, "socket:["); tb_u(t, (u64)(uintptr_t)x.obj >> 4 & 0xffffff); tb_c(t, ']'); break;
        case LX_FD_EVENT: tb_s(t, ((lx_event_t *)x.obj)->inotify ? "anon_inode:inotify" : "anon_inode:[eventfd]"); break;
        case LX_FD_PTM: tb_s(t, "/dev/ptmx"); break;
        case LX_FD_PTS: tb_s(t, "/dev/pts/"); tb_u(t, lx_pty_number((lx_pty_t *)x.obj)); break;
        case LX_FD_EPOLL: tb_s(t, "anon_inode:[eventpoll]"); break;
        default: tb_s(t, "anon_inode:[unknown]"); break;
        }
    }
    kfree(path);
    return open;
}

/* ── /etc ─────────────────────────────────────────────────────────────────── */
void lx_home_of(u32 uid, char *out, u32 cap) {
    if (uid == 0) { kstrncpy(out, "/root", cap - 1); return; }
    const user_t *u = (const user_t *)user_get_by_uid(uid);
    bool ok = u && u->name[0] && kstrcmp(u->name, ".") && kstrcmp(u->name, "..") && !kstrchr(u->name, '/') && !kstrchr(u->name, ':');
    if (ok && kstrlen(u->name) + 7 < cap) ksprintf(out, "/home/%s", u->name);
    else ksprintf(out, "/home/u%u", uid);
}
static void user_name(u32 uid, char *out, u32 cap) {
    const user_t *u = (const user_t *)user_get_by_uid(uid);
    if (uid == 0) kstrncpy(out, "root", cap - 1);
    else if (u && u->name[0] && !kstrchr(u->name, ':') && !kstrchr(u->name, '\n')) kstrncpy(out, u->name, cap - 1);
    else ksprintf(out, "u%u", uid);
}
/* The users a Linux program may meet: root, the session user and the caller. */
static u32 users(u32 out[3]) {
    u32 n = 0;
    out[n++] = 0;
    u32 s = user_current_uid();
    if (s) out[n++] = s;
    cred_t *c = cred_of_current();
    if (c && c->uid && c->uid != s) out[n++] = c->uid;
    return n;
}
static void gen_passwd(tb_t *t) {
    u32 u[3], n = users(u);
    char name[40], home[64];
    for (u32 i = 0; i < n; i++) {
        const user_t *r = (const user_t *)user_get_by_uid(u[i]);
        user_name(u[i], name, sizeof name); lx_home_of(u[i], home, sizeof home);
        tb_s(t, name); tb_s(t, ":x:"); tb_u(t, u[i]); tb_c(t, ':'); tb_u(t, r ? r->gid : u[i]); tb_c(t, ':');
        tb_s(t, name); tb_c(t, ':'); tb_s(t, home); tb_s(t, ":/bin/sh\n");
    }
    tb_s(t, "nobody:x:65534:65534:nobody:/nonexistent:/usr/sbin/nologin\n");
}
static void gen_group(tb_t *t) {
    u32 u[3], n = users(u);
    char name[40];
    for (u32 i = 0; i < n; i++) {
        const user_t *r = (const user_t *)user_get_by_uid(u[i]);
        user_name(u[i], name, sizeof name);
        tb_s(t, name); tb_s(t, ":x:"); tb_u(t, r ? r->gid : u[i]); tb_s(t, ":\n");
    }
    tb_s(t, "nogroup:x:65534:\n");
}
static void gen_resolv(tb_t *t) {
    u32 ip = net_get_dns_server();
    if (!ip) ip = 0x0a000203;                           /* QEMU user networking's resolver */
    tb_s(t, "nameserver ");
    tb_u(t, ip >> 24); tb_c(t, '.'); tb_u(t, (ip >> 16) & 255); tb_c(t, '.'); tb_u(t, (ip >> 8) & 255); tb_c(t, '.'); tb_u(t, ip & 255);
    tb_c(t, '\n');
}
/* Stable for an install: derived from root's password salt (made at install), never the salt itself. */
static void gen_machine_id(tb_t *t) {
    const user_t *r = (const user_t *)user_get_by_uid(0);
    u64 h1 = 0xcbf29ce484222325ULL, h2 = 0x84222325cbf29ce4ULL;
    const u8 *s = r ? r->salt : (const u8 *)"careos";
    u32 n = r ? USER_SALT_LEN : 6;
    for (u32 round = 0; round < 3; round++)
        for (u32 i = 0; i < n; i++) { h1 = (h1 ^ s[i]) * 0x100000001b3ULL; h2 = (h2 ^ (u8)(s[i] + round + 0x5a)) * 0x100000001b3ULL; }
    tb_x(t, h1, 16); tb_x(t, h2, 16); tb_c(t, '\n');
}

/* ── directory tables ─────────────────────────────────────────────────────── */
typedef struct { const char *name; u8 type; } fent_t;
static const fent_t proc_root[] = { {"self",LX_NT_LNK},{"thread-self",LX_NT_LNK},{"cpuinfo",LX_NT_REG},{"meminfo",LX_NT_REG},
    {"stat",LX_NT_REG},{"uptime",LX_NT_REG},{"version",LX_NT_REG},{"filesystems",LX_NT_REG},{"mounts",LX_NT_LNK},{"net",LX_NT_LNK},{"sys",LX_NT_DIR} };
static const fent_t pid_ents[] = { {"exe",LX_NT_LNK},{"cwd",LX_NT_LNK},{"fd",LX_NT_DIR},{"maps",LX_NT_REG},{"status",LX_NT_REG},
    {"stat",LX_NT_REG},{"cmdline",LX_NT_REG},{"environ",LX_NT_REG},{"comm",LX_NT_REG},{"task",LX_NT_DIR},{"mounts",LX_NT_REG},{"net",LX_NT_DIR} };
static const fent_t pnet_ents[] = { {"dev",LX_NT_REG},{"route",LX_NT_REG} };
static const fent_t psys_ents[] = { {"kernel",LX_NT_DIR},{"vm",LX_NT_DIR},{"fs",LX_NT_DIR} };
static const fent_t psysk_ents[] = { {"osrelease",LX_NT_REG},{"ostype",LX_NT_REG},{"hostname",LX_NT_REG},{"pid_max",LX_NT_REG} };
static const fent_t psysvm_ents[] = { {"overcommit_memory",LX_NT_REG} };
static const fent_t psysfs_ents[] = { {"inotify",LX_NT_DIR} };
static const fent_t psysino_ents[] = { {"max_user_watches",LX_NT_REG},{"max_user_instances",LX_NT_REG},{"max_queued_events",LX_NT_REG} };
static const fent_t sys_ents[] = { {"devices",LX_NT_DIR},{"class",LX_NT_DIR} };
static const fent_t sysclass_ents[] = { {"net",LX_NT_DIR} };
static const fent_t sysnet_ents[] = { {"lo",LX_NT_DIR},{"eth0",LX_NT_DIR} };
static const fent_t sysif_ents[] = { {"address",LX_NT_REG},{"operstate",LX_NT_REG},{"carrier",LX_NT_REG},{"mtu",LX_NT_REG},{"type",LX_NT_REG},{"ifindex",LX_NT_REG},{"flags",LX_NT_REG},{"speed",LX_NT_REG} };
u32 lx_netif_proc(const char *what, char *b);               /* lx_netif.c */
bool lx_netif_sys(u32 index, const char *what, char b[64]);
static const fent_t sysdev_ents[] = { {"system",LX_NT_DIR} };
static const fent_t syssys_ents[] = { {"cpu",LX_NT_DIR} };
static const fent_t syscpu_ents[] = { {"online",LX_NT_REG},{"possible",LX_NT_REG},{"present",LX_NT_REG},{"cpu0",LX_NT_DIR},
    {"cpu1",LX_NT_DIR},{"cpu2",LX_NT_DIR},{"cpu3",LX_NT_DIR},{"cpu4",LX_NT_DIR},{"cpu5",LX_NT_DIR},{"cpu6",LX_NT_DIR},{"cpu7",LX_NT_DIR} };
static const fent_t etc_ents[] = { {"passwd",LX_NT_REG},{"group",LX_NT_REG},{"hostname",LX_NT_REG},{"hosts",LX_NT_REG},
    {"resolv.conf",LX_NT_REG},{"machine-id",LX_NT_REG} };
#define N(a) (sizeof a / sizeof a[0])

static const fent_t *table(u8 kind, u32 *n) {
    switch (kind) {
    case K_PROCROOT: *n = N(proc_root); return proc_root;
    case K_PID:      *n = N(pid_ents); return pid_ents;
    case K_PSYS:     *n = N(psys_ents); return psys_ents;
    case K_PSYSK:    *n = N(psysk_ents); return psysk_ents;
    case K_PSYSVM:   *n = N(psysvm_ents); return psysvm_ents;
    case K_PSYSFS:   *n = N(psysfs_ents); return psysfs_ents;
    case K_PSYSINO:  *n = N(psysino_ents); return psysino_ents;
    case K_PNET:     *n = N(pnet_ents); return pnet_ents;
    case K_SYSCLASS: *n = N(sysclass_ents); return sysclass_ents;
    case K_SYSNET:   *n = N(sysnet_ents); return sysnet_ents;
    case K_SYSIF:    *n = N(sysif_ents); return sysif_ents;
    case K_SYSROOT:  *n = N(sys_ents); return sys_ents;
    case K_SYSDEVICES: *n = N(sysdev_ents); return sysdev_ents;
    case K_SYSSYSTEM:  *n = N(syssys_ents); return syssys_ents;
    case K_SYSCPU:   *n = 3 + cpus(); return syscpu_ents;
    case K_ETC:      *n = N(etc_ents); return etc_ents;
    }
    *n = 0; return 0;
}
static u32 dev_of(u8 kind) {
    return kind == K_ETC ? SYNTH_DEV_ETC : kind >= K_SYSROOT && kind <= K_SYSCPU ? SYNTH_DEV_SYS : SYNTH_DEV_PROC;
}

static lx_node_t *dir(u8 kind, u32 pid, u32 dev, u64 ino, u32 mode) {
    snode_t *s = snew(LX_NT_DIR, kind, mode, dev, ino);
    if (s) s->pid = pid;
    return s ? &s->n : 0;
}
static u32 self_pid(void) { lx_proc_t *p = lx_proc_current(); return p ? p->pid : 0; }

/* Entry name (index i of a fixed table) inside a directory of kind; a fresh node. */
static int make_entry(snode_t *d, u32 i, lx_node_t **out) {
    u32 n; const fent_t *tab = table(d->kind, &n);
    const char *name = tab[i].name;
    u32 dev = dev_of(d->kind);
    u64 ino = ino_of(d->pid, (d->kind << 6) + i + 1);
    tb_t t = {0};
    lx_proc_t *p = 0;
    if (d->kind == K_PID && !(p = lx_proc_get(d->pid))) return -LX_ENOENT;
    *out = 0;
    switch (d->kind) {
    case K_PROCROOT:
        if (!kstrcmp(name, "self")) { tb_u(&t, self_pid()); *out = from_text(LX_NT_LNK, dev, ino, &t); }
        else if (!kstrcmp(name, "thread-self")) { tb_u(&t, self_pid()); tb_s(&t, "/task/"); tb_u(&t, self_pid()); *out = from_text(LX_NT_LNK, dev, ino, &t); }
        else if (!kstrcmp(name, "mounts")) *out = link_to(dev, ino, "self/mounts");
        else if (!kstrcmp(name, "net")) *out = link_to(dev, ino, "self/net");
        else if (!kstrcmp(name, "sys")) *out = dir(K_PSYS, 0, dev, ino, 0555);
        else {
            if (!kstrcmp(name, "cpuinfo")) gen_cpuinfo(&t);
            else if (!kstrcmp(name, "meminfo")) gen_meminfo(&t);
            else if (!kstrcmp(name, "stat")) gen_stat(&t);
            else if (!kstrcmp(name, "uptime")) gen_uptime(&t);
            else if (!kstrcmp(name, "version")) tb_s(&t, "Linux version " LX_OSRELEASE " (careos@careos) (gcc) #1 CareOS Linux personality\n");
            else if (!kstrcmp(name, "filesystems")) tb_s(&t, "\text2\nnodev\ttmpfs\nnodev\tproc\nnodev\tsysfs\nnodev\tdevtmpfs\n");
            *out = from_text(LX_NT_REG, dev, ino, &t);
        }
        break;
    case K_PID:
        if (!kstrcmp(name, "exe")) *out = link_to(dev, ino, p->exe);
        else if (!kstrcmp(name, "cwd")) *out = link_to(dev, ino, p->cwd);
        else if (!kstrcmp(name, "fd")) *out = dir(K_PIDFD, p->pid, dev, ino, 0555);
        else if (!kstrcmp(name, "net")) *out = dir(K_PNET, p->pid, dev, ino, 0555);
        else if (!kstrcmp(name, "task")) { *out = dir(K_PIDTASK, p->pid, dev, ino, 0555); if (*out) (*out)->nlink = 2 + p->nthreads; }     /* Chromium counts its threads this way */
        else {
            if (!kstrcmp(name, "maps")) gen_maps(&t, p);
            else if (!kstrcmp(name, "status")) gen_status(&t, p);
            else if (!kstrcmp(name, "stat")) gen_pidstat(&t, p);
            else if (!kstrcmp(name, "cmdline")) tb_put(&t, p->cmdline, p->cmdlen);
            else if (!kstrcmp(name, "comm")) { put_comm(&t, p); tb_c(&t, '\n'); }
            else if (!kstrcmp(name, "mounts")) gen_mounts(&t);
            *out = from_text(LX_NT_REG, dev, ino, &t);
        }
        break;
    case K_PSYS: *out = dir(i == 2 ? K_PSYSFS : i ? K_PSYSVM : K_PSYSK, 0, dev, ino, 0555); break;
    case K_PSYSK:
        tb_s(&t, i == 0 ? LX_OSRELEASE "\n" : i == 1 ? "Linux\n" : i == 2 ? "careos\n" : "4194304\n");
        *out = from_text(LX_NT_REG, dev, ino, &t);
        break;
    case K_PSYSFS: *out = dir(K_PSYSINO, 0, dev, ino, 0555); break;
    case K_PSYSINO: tb_s(&t, i == 0 ? "65536\n" : i == 1 ? "128\n" : "16384\n"); *out = from_text(LX_NT_REG, dev, ino, &t); break;
    case K_PSYSVM: tb_s(&t, "0\n"); *out = from_text(LX_NT_REG, dev, ino, &t); break;
    case K_PNET: { char *b = (char *)kmalloc(2048); if (b) { tb_put(&t, b, lx_netif_proc(name, b)); kfree(b); *out = from_text(LX_NT_REG, dev, ino, &t); } break; }
    case K_SYSCLASS: *out = dir(K_SYSNET, 0, dev, ino, 0555); break;
    case K_SYSNET: { char b[64]; if (!lx_netif_sys(i + 1, "", b)) return -LX_ENOENT; *out = dir(K_SYSIF, i + 1, dev, ino, 0555); break; }     /* its number stands in pid */
    case K_SYSIF: { char b[64]; if (!lx_netif_sys(d->pid, name, b)) return -LX_ENOENT; tb_s(&t, b); *out = from_text(LX_NT_REG, dev, ino, &t); break; }
    case K_SYSROOT: *out = dir(i ? K_SYSCLASS : K_SYSDEVICES, 0, dev, ino, 0555); break;
    case K_SYSDEVICES: *out = dir(K_SYSSYSTEM, 0, dev, ino, 0555); break;
    case K_SYSSYSTEM: *out = dir(K_SYSCPU, 0, dev, ino, 0555); break;
    case K_SYSCPU:
        if (i >= 3) *out = dir(K_EMPTY, 0, dev, ino, 0555);
        else { tb_s(&t, "0"); if (cpus() > 1) { tb_c(&t, '-'); tb_u(&t, cpus() - 1); } tb_c(&t, '\n'); *out = from_text(LX_NT_REG, dev, ino, &t); }
        break;
    case K_ETC:
        if (i == 0) gen_passwd(&t);
        else if (i == 1) gen_group(&t);
        else if (i == 2) tb_s(&t, "careos\n");
        else if (i == 3) tb_s(&t, "127.0.0.1\tlocalhost\n127.0.1.1\tcareos\n::1\tlocalhost ip6-localhost ip6-loopback\n");
        else if (i == 4) gen_resolv(&t);
        else gen_machine_id(&t);
        *out = from_text(LX_NT_REG, dev, ino, &t);
        if (*out) (*out)->mode = 0644;
        break;
    }
    if (p) lx_proc_put(p);
    return *out ? 0 : -LX_ENOMEM;
}

static bool parse_u32(const char *s, u32 len, u32 *v) {
    if (!len || len > 9 || (len > 1 && s[0] == '0')) return false;
    u32 x = 0;
    for (u32 i = 0; i < len; i++) { if (s[i] < '0' || s[i] > '9') return false; x = x * 10 + (u32)(s[i] - '0'); }
    *v = x;
    return true;
}

/* ── ops ──────────────────────────────────────────────────────────────────── */
static int s_lookup(lx_node_t *dn, const char *name, u32 len, lx_node_t **out) {
    snode_t *d = S(dn);
    if (d->kind == K_DEVROOT) {
        for (u32 i = 0; i < NDEV; i++)
            if (kstrlen(dev_ents[i].name) == len && !kstrncmp(dev_ents[i].name, name, len)) { *out = dev_node(i); return *out ? 0 : -LX_ENOMEM; }
        return -LX_ENOENT;
    }
    if (d->kind == K_DEVPTS) {                             /* a terminal that is there (lx_pty.c) */
        u32 no, uid;
        if (!parse_u32(name, len, &no) || !lx_pty_there(no, &uid)) return -LX_ENOENT;
        snode_t *s = snew(LX_NT_CHR, K_DEVPTY, 0620, SYNTH_DEV_DEV, LX_INO_PTS + no);
        if (s) { s->n.rdev = 0x8800 + no; s->n.uid = uid; s->n.ops = &dev_ops; }
        *out = s ? &s->n : 0;
        return s ? 0 : -LX_ENOMEM;
    }
    u32 n; const fent_t *tab = table(d->kind, &n);
    for (u32 i = 0; i < n; i++)
        if (kstrlen(tab[i].name) == len && !kstrncmp(tab[i].name, name, len)) return make_entry(d, i, out);
    u32 v;
    if ((d->kind == K_PROCROOT || d->kind == K_PIDTASK) && parse_u32(name, len, &v)) {
        if (d->kind == K_PIDTASK && v != d->pid) return -LX_ENOENT;   /* threads are not listed separately */
        lx_proc_t *p = lx_proc_get(v);
        if (!p) return -LX_ENOENT;
        lx_proc_put(p);
        *out = dir(K_PID, v, SYNTH_DEV_PROC, ino_of(v, 1), 0555);
        return *out ? 0 : -LX_ENOMEM;
    }
    if (d->kind == K_PIDFD && parse_u32(name, len, &v)) {
        lx_proc_t *p = lx_proc_get(d->pid);
        if (!p) return -LX_ENOENT;
        tb_t t = {0};
        bool open = fd_target(p, v, &t);
        lx_proc_put(p);
        if (!open) { if (t.p) kfree(t.p); return -LX_ENOENT; }
        *out = from_text(LX_NT_LNK, SYNTH_DEV_PROC, ino_of(d->pid, 0x800 + v), &t);
        if (*out) { S(*out)->pid = d->pid; S(*out)->fd1 = v + 1; }
        return *out ? 0 : -LX_ENOMEM;
    }
    if (d->kind == K_ETC && d->under && d->under->ops && d->under->ops->lookup)
        return d->under->ops->lookup(d->under, name, len, out);
    return -LX_ENOENT;
}

/* The open file a link in /proc/<pid>/fd stands for, or -1. */
int lx_synth_fd(lx_node_t *n, u32 pid) { return n->ops == &synth_ops && S(n)->fd1 && S(n)->pid == pid ? (int)S(n)->fd1 - 1 : -1; }

static int s_readdir(lx_node_t *dn, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    snode_t *d = S(dn);
    static const u8 dt[] = { 0, LX_DT_REG, LX_DT_DIR, LX_DT_LNK, LX_DT_CHR, LX_DT_FIFO, LX_DT_SOCK };
    if (d->kind == K_ETC && d->under && d->under->ops && d->under->ops->readdir) {
        /* The disk's /etc first, with the disk's own cookies ("." and ".." included);
         * then CareOS's names the disk lacks, in a cookie space past any offset. */
        const u64 SYN = 1ULL << 62;
        if (*cookie < SYN) {
            int r = d->under->ops->readdir(d->under, cookie, name, ino, dtype);
            if (r != 0) return r;
            *cookie = SYN;
        }
        for (u64 k = *cookie - SYN; k < N(etc_ents); k++) {
            lx_node_t *o = 0;
            const char *nm = etc_ents[k].name;
            if (d->under->ops->lookup && !d->under->ops->lookup(d->under, nm, (u32)kstrlen(nm), &o)) { lx_node_put(o); continue; }
            kstrncpy(name, nm, LX_NAME_MAX); *ino = ino_of(0, (K_ETC << 6) + (u32)k + 1); *dtype = LX_DT_REG;
            *cookie = SYN + k + 1;
            return 1;
        }
        *cookie = SYN + N(etc_ents);
        return 0;
    }
    u64 i = *cookie;
    if (i < 2) { kstrncpy(name, i ? ".." : ".", LX_NAME_MAX); *ino = dn->ino; *dtype = LX_DT_DIR; (*cookie)++; return 1; }
    i -= 2;
    if (d->kind == K_DEVROOT) {
        if (i >= NDEV) return 0;
        kstrncpy(name, dev_ents[i].name, LX_NAME_MAX); *ino = 100 + i; *dtype = dt[dev_ents[i].type]; (*cookie)++;
        return 1;
    }
    if (d->kind == K_DEVPTS) {
        for (u32 uid; i < 1024; i++) if (lx_pty_there((u32)i, &uid)) { ksprintf(name, "%u", (u32)i); *ino = LX_INO_PTS + i; *dtype = LX_DT_CHR; *cookie = i + 3; return 1; }
        return 0;
    }
    u32 n; const fent_t *tab = table(d->kind, &n);
    if (i < n) { kstrncpy(name, tab[i].name, LX_NAME_MAX); *ino = ino_of(d->pid, (d->kind << 6) + (u32)i + 1); *dtype = dt[tab[i].type]; (*cookie)++; return 1; }
    i -= n;
    if (d->kind == K_PROCROOT || d->kind == K_PIDTASK) {   /* then the processes */
        u32 pids[LX_FD_CHUNK * 8];
        u32 np = d->kind == K_PIDTASK ? (pids[0] = d->pid, 1) : lx_proc_pids(pids, sizeof pids / sizeof pids[0]);
        if (i >= np) return 0;
        ksprintf(name, "%u", pids[i]); *ino = ino_of(pids[i], 1); *dtype = LX_DT_DIR; (*cookie)++;
        return 1;
    }
    if (d->kind == K_PIDFD) {                           /* open fds, in order; the cookie is fd + 1 */
        lx_proc_t *p = lx_proc_get(d->pid);
        if (!p) return 0;
        int rc = 0;
        for (u64 fd = i; fd < LX_FD_LIMIT && !rc; fd++) {
            u64 irq = lx_irq_save();                    /* the process may be closing fds or exiting */
            lx_fd_t *c = p->fdc[fd / LX_FD_CHUNK];
            u8 k = c ? c[fd % LX_FD_CHUNK].kind : LX_FD_FREE;
            lx_irq_restore(irq);
            if (!c) { fd = (fd / LX_FD_CHUNK + 1) * LX_FD_CHUNK - 1; continue; }
            if (k == LX_FD_FREE || k == LX_FD_CLAIMED) continue;
            ksprintf(name, "%u", (u32)fd); *ino = ino_of(d->pid, 0x800 + (u32)fd); *dtype = LX_DT_LNK;
            *cookie = fd + 3;
            rc = 1;
        }
        lx_proc_put(p);
        return rc;
    }
    return 0;
}

static int s_readlink(lx_node_t *n, char *buf, u32 cap) {
    snode_t *s = S(n);
    if (n->type != LX_NT_LNK || !s->text) return -LX_EINVAL;
    u32 k = s->len < cap - 1 ? (u32)s->len : cap - 1;
    kmemcpy(buf, s->text, k); buf[k] = 0;
    return (int)k;
}

static i64 s_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    snode_t *s = S(n);
    switch (s->kind) {
    case K_DEVNULL: return 0;
    case K_DEVZERO: case K_DEVFULL: kmemset(kbuf, 0, (size_t)len); return (i64)len;
    case K_DEVTTY: { lx_proc_t *p = lx_proc_current(); return p ? lx_console_kread(p->con, kbuf, len) : 0; }
    case K_DEVRAND: net_random((u8 *)kbuf, (u32)(len > 0x100000 ? 0x100000 : len)); return (i64)(len > 0x100000 ? 0x100000 : len);
    case K_FILE:
        if (off >= s->len) return 0;
        if (len > s->len - off) len = s->len - off;
        kmemcpy(kbuf, s->text + off, (size_t)len);
        return (i64)len;
    }
    return n->type == LX_NT_DIR ? -LX_EISDIR : -LX_EINVAL;
}
static i64 s_write(lx_node_t *n, u64 off, const void *kbuf, u64 len) {
    (void)off; (void)kbuf;
    switch (S(n)->kind) {
    case K_DEVNULL: case K_DEVZERO: case K_DEVRAND: return (i64)len;
    case K_DEVFULL: return -LX_ENOSPC;
    case K_DEVTTY: { lx_proc_t *p = lx_proc_current(); return p ? lx_console_kwrite(p->con, kbuf, len) : (i64)len; }
    }
    return -LX_EACCES;
}
static u32 s_getpage(lx_node_t *n, u64 index) {        /* /dev/zero mappings: fresh zeroed pages */
    (void)index;
    if (S(n)->kind != K_DEVZERO) return ~0u;
    return pc_zero_frame();                            /* mapped copy-on-write: writes get their own page */
}

static const lx_node_ops_t synth_ops = {
    .read = s_read, .lookup = s_lookup, .readdir = s_readdir, .readlink = s_readlink, .release = s_release,
};
static const lx_node_ops_t dev_ops = {                 /* devices: also written to (and /dev/zero mapped) */
    .read = s_read, .write = s_write, .getpage = s_getpage, .release = s_release,
};

lx_node_t *lx_fs_dev_new(void) { return dir(K_DEVROOT, 0, SYNTH_DEV_DEV, 2, 0755); }
lx_node_t *lx_fs_proc_new(void) { return dir(K_PROCROOT, 0, SYNTH_DEV_PROC, 1, 0555); }
lx_node_t *lx_fs_sys_new(void) { return dir(K_SYSROOT, 0, SYNTH_DEV_SYS, 1, 0555); }
lx_node_t *lx_fs_etc_new(lx_node_t *under) {
    snode_t *s = snew(LX_NT_DIR, K_ETC, 0755, SYNTH_DEV_ETC, under ? under->ino : 2);
    if (!s) { if (under) lx_node_put(under); return 0; }
    s->under = under;
    return &s->n;
}
