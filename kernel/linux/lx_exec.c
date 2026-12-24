/* CareOS kernel/linux/lx_exec.c -- start a Linux program from a VFS file.
 * Only pages holding file bytes and the initial stack image get frames here;
 * everything else is filled on first touch (lx_vm.c). */
#include "lx.h"

#define LX_STACK_IMG   (64u * 1024u)       /* at least; more for many arguments */

const char *lx_exec_error(int code) {
    switch (code) {
    case LX_E_NOTELF:  return "not an x86-64 Linux program";
    case LX_E_CAREOS:  return "this is a CareOS program; use `native run`";
    case LX_E_INTERP:  return "its dynamic loader is missing (is the CareOS-Linux disk attached?)";
    case LX_E_LOWADDR: return "built for a fixed address: that needs a computer with two processors or more";
    case LX_E_BAD:     return "damaged or unsupported ELF file";
    case -LX_ENOMEM:   return "out of memory";
    case -LX_E2BIG_:   return "too many arguments";
    case -LX_EACCES:   return "permission denied";
    default:           return "could not start the program";
    }
}

/* Task teardown (task_reap): the thread goes, the process when its last thread does. */
void lx_proc_free(void *p) {
    lx_thread_t *t = (lx_thread_t *)p;
    if (!t) return;
    lx_proc_put(t->proc);
    kfree(t);
}

/* The dynamic loader a program names, from the guest root; held. */
static lx_node_t *interp_node(const char *interp) {
    char *canon = (char *)kmalloc(LX_PATH_MAX);
    if (!canon) return 0;
    lx_node_t *n = 0;
    int rc = lx_walk(0, "/", interp, 0, &n, canon, 0);
    kfree(canon);
    if (rc) return 0;
    if (n->type != LX_NT_REG) { lx_node_put(n); return 0; }
    return n;
}

static int read_all(lx_node_t *n, u64 off, u8 *dst, u64 len) {
    while (len) {
        i64 r = n->ops->read(n, off, dst, len);
        if (r <= 0) return r < 0 ? (int)r : -LX_EIO;
        off += (u64)r; dst += r; len -= (u64)r;
    }
    return 0;
}

/* The first bytes of a program (64 KiB at most): ELF and program headers,
 * PT_INTERP (where that is further on, as patchelf and some linkers have it, it is put
 * behind them here). Segment bytes come from the page cache as they are touched. */
#define HEAD_MAX (64u * 1024u)
static u8 *read_head(lx_node_t *n, u64 *len) {
    if (!n || n->type != LX_NT_REG || !n->ops || !n->ops->read || !n->ops->getpage || n->size < 64) return 0;
    u64 want = n->size < HEAD_MAX ? n->size : HEAD_MAX;
    u8 *b = (u8 *)kmalloc((u32)want + PAGE_SIZE);
    if (!b) return 0;
    if (read_all(n, 0, b, want)) { kfree(b); return 0; }
    *len = want;
    u64 at; u16 num; kmemcpy(&at, b + 32, 8); kmemcpy(&num, b + 56, 2);
    for (u32 i = 0; i < num && at < want && want - at >= (i + 1) * sizeof(lx_phdr_t); i++) {
        lx_phdr_t ph; kmemcpy(&ph, b + at + i * sizeof ph, sizeof ph);
        if (ph.type != 3 || ph.offset < want || ph.filesz > PAGE_SIZE || ph.offset > n->size || ph.filesz > n->size - ph.offset) continue;      /* PT_INTERP */
        if (read_all(n, ph.offset, b + want, ph.filesz)) { kfree(b); return 0; }
        ph.offset = want; kmemcpy(b + at + i * sizeof ph, &ph, sizeof ph);
        *len = want + ph.filesz;
        break;
    }
    return b;
}

#define PGDN(x) ((x) & ~0xFFFULL)
#define PGUP(x) (((x) + 0xFFFULL) & ~0xFFFULL)

/* Each segment's pages: those wholly made of its file bytes become a private
 * file mapping (faulted from the page cache, copy-on-write). The page where
 * the file bytes end (then zeroes), a page another segment shares, and a
 * segment whose file offset is not congruent with its address get frames now
 * with the file bytes copied in; the bss is zero-filled on first touch. */
static int load_plan(lx_vm_t *vm, const lx_plan_t *p, lx_node_t *f) {
    for (u32 i = 0; i < p->nseg; i++)
        if (lx_mm_insert(&vm->mm, PGDN(p->seg[i].vaddr), PGUP(p->seg[i].vaddr + p->seg[i].memsz), p->seg[i].prot, 0))
            return -LX_ENOMEM;
    for (u32 i = 0; i < p->nseg; i++) {
        const lx_seg_t *s = &p->seg[i];
        u64 ps = PGDN(s->vaddr), pe = PGUP(s->vaddr + s->memsz), fend = s->vaddr + s->filesz;
        u64 fs = ps, fe = PGDN(fend);
        if (((s->vaddr - s->offset) & 0xFFFULL) || fe < fs) fe = fs;
        for (u32 j = 0; j < p->nseg && fs < fe; j++) {           /* pages shared with another segment */
            if (j == i) continue;
            u64 qs = PGDN(p->seg[j].vaddr), qe = PGUP(p->seg[j].vaddr + p->seg[j].memsz);
            if (!(qs < fe && fs < qe)) continue;
            if (qs <= fs) fs = qe < fe ? qe : fe; else fe = qs;
        }
        if (fs < fe && lx_mm_insert_file(&vm->mm, fs, fe, s->prot, 0, f, s->offset - (s->vaddr - fs)))
            return -LX_ENOMEM;
        for (u64 va = ps; va < pe; va += PAGE_SIZE) {
            if (va >= fs && va < fe) continue;
            u64 lo = va > s->vaddr ? va : s->vaddr;                 /* file bytes on this page */
            u64 hi = va + PAGE_SIZE < fend ? va + PAGE_SIZE : fend;
            if (hi <= lo) continue;
            u8 *kva = lx_vm_map_new(vm, va, (s->prot & LX_PROT_W) != 0);
            if (!kva) return -LX_ENOMEM;
            int rc = read_all(f, s->offset + (lo - s->vaddr), kva + (lo - va), hi - lo);
            if (rc) return rc;
        }
    }
    return 0;
}

static u32 cpuid1_edx(void) { u32 a = 1, b, c = 0, d; __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); return d; }

/* Build a program image in a fresh address space: segments, stack, auxv. */
int lx_image_build(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp,
                   u32 uid, lx_vm_t **vm_out, u64 *entry, u64 *rsp_out) {
    u64 flen = 0, ilen = 0;
    lx_node_set_name(f, path);
    u8 *fdata = read_head(f, &flen), *idata = 0;
    if (!fdata) return LX_E_NOTELF;
    lx_plan_t plan, iplan;
    lx_plan_t *pl = &plan, *ip = &iplan;
    int rc = lx_elf_plan(fdata, flen, f->size, pl);
    lx_node_t *in = 0;
    if (!rc && pl->interp[0]) {                         /* a dynamic program: its loader runs first */
        in = interp_node(pl->interp);
        lx_node_set_name(in, pl->interp);
        idata = read_head(in, &ilen);
        rc = idata ? lx_elf_plan(idata, ilen, in->size, ip) : LX_E_INTERP;
        if (!rc && (ip->base == 0 || ip->interp[0])) rc = LX_E_BAD;   /* the loader: ET_DYN, itself static */
    }
    u64 simg = (lx_stack_need(argv, envp, 24, path) + PAGE_SIZE) & ~(u64)(PAGE_SIZE - 1);
    if (simg < LX_STACK_IMG) simg = LX_STACK_IMG;
    if (!rc && pl->low) {                               /* lowmap.h */
#ifdef CAREOS_SMP
        extern bool sched_apart(void);
        if (!sched_apart()) rc = LX_E_LOWADDR;
#else
        rc = LX_E_LOWADDR;
#endif
        for (u32 i = 0; i < pl->nseg; i++) pl->seg[i].vaddr += LOW_BASE;      /* where the kernel puts them */
    }
    if (!rc) {   /* refuse up front what would eat the memory CareOS keeps for itself */
        u64 need = simg + (u64)(pl->nseg + (in ? ip->nseg : 0)) * 2 * PAGE_SIZE;   /* the copied pages */
        if (!lx_can_commit(need)) rc = -LX_ENOMEM;
    }
    lx_vm_t *vm = rc ? 0 : lx_vm_new();
    if (!rc && (!vm || (pl->low && !lx_vm_low(vm)))) rc = -LX_ENOMEM;
    if (!rc) {
        rc = load_plan(vm, pl, f);
        if (!rc && lx_mm_insert(&vm->mm, LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_TOP, LX_PROT_R | LX_PROT_W, 0)) rc = -LX_ENOMEM;
        vm->mm.brk_start = vm->mm.brk_cur = pl->brk_start;
    }
    u64 ibase = 0;
    if (!rc && in) {                                    /* the loader goes below the mmap area */
        u64 span = 0;
        for (u32 i = 0; i < ip->nseg; i++) {
            u64 e = ip->seg[i].vaddr + ip->seg[i].memsz - ip->base;
            if (e > span) span = e;
        }
        ibase = lx_mm_pick(&vm->mm, 0, span, false);
        if (ibase == LX_MAP_FAIL) rc = -LX_ENOMEM;
        if (!rc) rc = lx_elf_plan_base(idata, ilen, in->size, ibase, ip);
        if (!rc) rc = load_plan(vm, ip, in);
    }
    u64 vdso = rc ? 0 : lx_vdso_map(vm);
    u64 ientry = in ? ip->entry : 0;
    kfree(fdata);
    if (idata) kfree(idata);
    if (in) lx_node_put(in);
    if (rc) { if (vm) lx_vm_put(vm); return rc; }

    const user_t *u = user_get_by_uid(uid);
    u32 gid = u ? u->gid : uid;
    lx_auxv_t aux[] = {
        {3, plan.phdr_vaddr}, {4, plan.phentsize}, {5, plan.phnum}, {6, PAGE_SIZE},
        {7, ibase}, {8, 0}, {9, plan.entry}, {11, uid}, {12, uid}, {13, gid}, {14, gid},
        {15, 0}, {16, cpuid1_edx()}, {17, 100}, {23, 0}, {26, 0}, {33, vdso},
    };
    u8 rnd[16]; net_random(rnd, sizeof rnd);
    u8 *img = (u8 *)kmalloc(simg);
    if (!img) { lx_vm_put(vm); return -LX_ENOMEM; }
    kmemset(img, 0, simg);
    u64 rsp = 0;
    if (lx_stack_build(img, simg, LX_STACK_TOP, argv, envp, aux, sizeof aux / sizeof aux[0],
                       rnd, path, &rsp) != 0) {
        kfree(img); lx_vm_put(vm); return -LX_E2BIG_;
    }
    for (u64 off = 0; off < simg; off += PAGE_SIZE) {
        u64 va = LX_STACK_TOP - simg + off;
        u8 *kva = lx_vm_map_new(vm, va, true);
        if (!kva) { kfree(img); lx_vm_put(vm); return -LX_ENOMEM; }
        kmemcpy(kva, img + off, PAGE_SIZE);
    }
    kfree(img);
    *vm_out = vm; *entry = ientry ? ientry : plan.entry; *rsp_out = rsp;
    return 0;
}

/* A script ("#! program [word]"): the program it names takes its place, and the
 * script's path goes in front of the arguments. *f (held) and path become the
 * program's; av has room for LX_SCRIPT_MORE more; what av points to then is in
 * *keep, to be freed after the start. 0 or -errno. */
int lx_script(const cred_t *c, lx_node_t **f, char *path, const char **av, char **keep) {
    enum { HEAD = 256, EACH = HEAD + LX_PATH_MAX };
    *keep = 0;
    for (u32 deep = 0; ; deep++) {
        char head[HEAD];
        i64 n = (*f)->ops && (*f)->ops->read ? (*f)->ops->read(*f, 0, head, HEAD - 1) : 0;
        if (n < 3 || head[0] != '#' || head[1] != '!') return 0;
        if (deep >= LX_SCRIPT_DEEP) return -LX_ELOOP;
        if (!*keep && !(*keep = (char *)kmalloc(LX_SCRIPT_DEEP * EACH))) return -LX_ENOMEM;
        char *m = *keep + deep * EACH, *p = head + 2, *word = 0;
        head[n] = 0;
        char *end = kstrchr(p, '\n');
        if (!end) return -LX_ENOEXEC;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) end--;
        *end = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) return -LX_ENOEXEC;
        kstrcpy(m, p);
        for (p = m; *p && *p != ' ' && *p != '\t'; p++) {}
        if (*p) { *p++ = 0; while (*p == ' ' || *p == '\t') p++; word = p; }
        kstrcpy(m + HEAD, path);
        lx_node_t *to;
        int rc = lx_walk(c, "/", m, 0, &to, path, 0);
        if (rc) return rc;
        lx_node_put(*f); *f = to;
        if (to->type != LX_NT_REG) return -LX_EACCES;
        if ((rc = lx_node_access(to, c, ACC_X))) return rc;
        u32 more = word ? 2 : 1, k = 0;
        while (av[k]) k++;
        if (!k) av[++k] = 0;
        for (u32 i = k + 1; i-- > 1;) av[i + more] = av[i];
        av[0] = m; if (word) av[1] = word;
        av[more] = m + HEAD;
    }
}

int lx_exec_vfs(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp, int session,
                lx_console_t *con, void (*ready)(int tid, void *ctx), void *ctx) {
    lx_vm_t *vm; u64 entry, rsp;
    int rc = lx_image_build(f, path, argv, envp, (u32)session, &vm, &entry, &rsp);
    if (rc) return rc;

    lx_proc_t *lx = lx_proc_new();
    lx_thread_t *th = (lx_thread_t *)kmalloc(sizeof *th);
    if (!lx || !th) { if (th) kfree(th); if (lx) lx_proc_put(lx); lx_vm_put(vm); return -LX_ENOMEM; }
    kmemset(th, 0, sizeof *th);
    th->proc = lx;
    kstrncpy(lx->exe, path, sizeof lx->exe - 1);
    lx_proc_set_cmdline(lx, argv);
    lx_fd_init(lx);
    lx->vm = vm;
    lx->con = con; if (con) con->refs++;
    lx->nthreads = 1; lx->ppid = 1; lx->root = true;

    const char *name = path;
    for (const char *s = path; *s; s++) if (*s == '/' && s[1]) name = s + 1;
    u64 fl; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    int tid = task_create_user(name, entry, vm->dir, session);
    if (tid >= 0) { task_set_linux(tid, rsp, th); lx->pid = (u32)tid + 1; lx_proc_register(lx); }
    if (tid >= 0 && ready) ready(tid, ctx);         /* before it can be scheduled */
    if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (tid < 0) { lx_proc_free(th); return -LX_ENOMEM; }
    serial_write("[linux] started "); serial_write(path); serial_write("\n");
    return tid;
}
