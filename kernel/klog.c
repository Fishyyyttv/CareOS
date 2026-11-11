/* =============================================================================
 * CareOS - kernel/klog.c
 * Centralized kernel log ring buffer, persistence to /var/log, and crash
 * reports in /var/crash.  See include/klog.h for the contract.
 * ============================================================================= */
#include "kernel.h"
#include "klog.h"
#include "ext2.h"
#include <stdarg.h>

extern int  copy_to_user(void *user_dst, const void *src, u32 len);
extern int  copy_from_user(void *dst, const void *user_src, u32 len);
extern char _kernel_end[];

/* -- Ring buffer ------------------------------------------------------------ */
#define KLOG_RING   512
#define KLOG_TAGMAX 10
#define KLOG_MSGMAX 112

typedef struct {
    u32  seq, ms;
    u8   level;
    char tag[KLOG_TAGMAX];
    char msg[KLOG_MSGMAX];
} klog_rec_t;

static klog_rec_t ring[KLOG_RING];
static u32 ring_head;      /* index of next write */
static u32 ring_count;     /* valid records */
static u32 ring_seq;       /* total ever written */
static volatile int in_mirror;
static u32 flushed_seq;
static u32 last_flush_ms;
static bool boot_online, ext2_ok;

static inline u64 irq_save(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f;
}
static inline void irq_restore(u64 f) {
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

static void copy_trunc(char *dst, u32 cap, const char *src) {
    u32 i = 0;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void ring_commit(int level, const char *tag, const char *msg) {
    u64 f = irq_save();
    klog_rec_t *r = &ring[ring_head];
    r->seq = ++ring_seq;
    r->ms = timer_ms();
    r->level = (u8)(level < 0 ? 0 : level > 7 ? 7 : level);
    copy_trunc(r->tag, sizeof r->tag, tag && *tag ? tag : "kern");
    copy_trunc(r->msg, sizeof r->msg, msg);
    ring_head = (ring_head + 1) % KLOG_RING;
    if (ring_count < KLOG_RING) ring_count++;
    irq_restore(f);
}

static void raw_serial(const char *s) {
    in_mirror = 1;
    serial_write(s);
    in_mirror = 0;
}

void klog(int level, const char *tag, const char *fmt, ...) {
    char msg[KLOG_MSGMAX];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    ring_commit(level, tag, msg);
    if (level <= KLOG_INFO) {
        char line[KLOG_MSGMAX + KLOG_TAGMAX + 8];
        ksprintf(line, "[%s] %s\n", tag && *tag ? tag : "kern", msg);
        raw_serial(line);
    }
}

void klog_init(void) {
    ring_head = ring_count = ring_seq = 0;
    flushed_seq = 0;
}

void klog_clear(void) {
    u64 f = irq_save();
    ring_head = ring_count = 0;
    irq_restore(f);
}

u32 klog_count(void) { return ring_count; }

static const char *const level_names[8] = {
    "emerg", "alert", "crit", "err", "warn", "notice", "info", "debug"
};
const char *klog_level_name(int l) { return (l >= 0 && l < 8) ? level_names[l] : "?"; }

int klog_level_from_name(const char *s) {
    if (!s || !*s) return -1;
    if (s[0] >= '0' && s[0] <= '7' && !s[1]) return s[0] - '0';
    for (int i = 0; i < 8; i++) if (!kstrcmp(s, level_names[i])) return i;
    if (!kstrcmp(s, "warning")) return KLOG_WARNING;
    if (!kstrcmp(s, "error")) return KLOG_ERR;
    return -1;
}

/* -- Serial ingest: every serial_write() line becomes a record -------------- */
static char hook_line[KLOG_MSGMAX + KLOG_TAGMAX + 4];
static u32  hook_len;

static bool has_sub(const char *h, const char *n) {
    u32 nl = (u32)kstrlen(n);
    for (; *h; h++) if (!kstrncmp(h, n, nl)) return true;
    return false;
}

static void hook_flush_line(void) {
    hook_line[hook_len] = '\0';
    hook_len = 0;
    const char *p = hook_line;
    while (*p == ' ' || *p == '\r') p++;
    if (!*p) return;
    char tag[KLOG_TAGMAX] = "kern";
    if (*p == '[') {
        const char *q = p + 1; u32 n = 0;
        char t2[KLOG_TAGMAX];
        while (*q && *q != ']' && n < KLOG_TAGMAX - 1) { t2[n++] = *q++; }
        if (*q == ']' && n) {
            t2[n] = '\0'; kstrcpy(tag, t2); p = q + 1;
            while (*p == ' ') p++;
        }
    }
    for (char *t = tag; *t; t++) if (*t >= 'A' && *t <= 'Z') *t = (char)(*t + 32);
    int lvl = KLOG_INFO;
    if (has_sub(hook_line, "PANIC") || has_sub(hook_line, "FATAL") || has_sub(hook_line, "EXCEPTION")) lvl = KLOG_CRIT;
    else if (has_sub(hook_line, "FAULT") || has_sub(hook_line, "ERROR") || has_sub(hook_line, "error")) lvl = KLOG_ERR;
    else if (has_sub(hook_line, "WARN") || has_sub(hook_line, "fail") || has_sub(hook_line, "FAIL")) lvl = KLOG_WARNING;
    ring_commit(lvl, tag, p);
}

void klog_serial_hook(char c) {
    if (in_mirror) return;
    if (c == '\n') { hook_flush_line(); return; }
    if (c == '\r') return;
    if (hook_len < sizeof hook_line - 1) hook_line[hook_len++] = c;
}

/* -- Formatting / reading ---------------------------------------------------- */
static u32 fmt_rec(char *out, const klog_rec_t *r) {
    int n = ksprintf(out, "[%5u.%03u] %-6s %-9s %s\n", r->ms / 1000, r->ms % 1000,
                     level_names[r->level], r->tag, r->msg);
    return n < 0 ? 0 : (u32)n;
}

static bool match(const klog_rec_t *r, const klog_filter_t *f) {
    if (!f) return true;
    if (f->max_level >= 0 && r->level > f->max_level) return false;
    if (f->tag && *f->tag && kstrcmp(r->tag, f->tag)) return false;
    if (f->grep && *f->grep && !has_sub(r->msg, f->grep) && !has_sub(r->tag, f->grep)) return false;
    return true;
}

u32 klog_read(char *buf, u32 max, const klog_filter_t *f) {
    if (!buf || max == 0) return 0;
    buf[0] = '\0';
    static u16 lens[KLOG_RING];
    static u8  hit[KLOG_RING];
    char tmp[KLOG_MSGMAX + KLOG_TAGMAX + 40];
    u64 fl = irq_save();
    u32 start = (ring_head + KLOG_RING - ring_count) % KLOG_RING;
    u32 m = 0;
    for (u32 i = 0; i < ring_count; i++) {
        const klog_rec_t *r = &ring[(start + i) % KLOG_RING];
        hit[i] = match(r, f);
        if (hit[i]) { lens[i] = (u16)fmt_rec(tmp, r); m++; }
    }
    u32 skip = (f && f->last_n && m > f->last_n) ? m - f->last_n : 0;
    u32 total = 0, seen = 0;
    for (u32 i = 0; i < ring_count; i++)
        if (hit[i] && seen++ >= skip) total += lens[i];
    /* drop oldest matches until the rest fits */
    {
        u32 s = 0;
        for (u32 i = 0; i < ring_count && total + 1 > max; i++) {
            if (!hit[i]) continue;
            if (s++ >= skip) { total -= lens[i]; skip++; }
        }
    }
    u32 w = 0; seen = 0;
    for (u32 i = 0; i < ring_count; i++) {
        if (!hit[i] || seen++ < skip) continue;
        w += fmt_rec(buf + w, &ring[(start + i) % KLOG_RING]);
    }
    irq_restore(fl);
    buf[w] = '\0';
    return w;
}

/* -- Small string builder ----------------------------------------------------- */
typedef struct { char *p; u32 cap, len; } sb_t;
static void sb_printf(sb_t *s, const char *fmt, ...) {
    if (s->len + 1 >= s->cap) return;
    va_list ap; va_start(ap, fmt);
    int n = kvsnprintf(s->p + s->len, s->cap - s->len, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    s->len += (u32)n;
    if (s->len >= s->cap) s->len = s->cap - 1;
}

/* -- Persistence --------------------------------------------------------------- */
static char flush_buf[96 * 1024];
static char crash_buf[16 * 1024];
static char *prev_log;          /* previous boot's kernel.log (kmalloc) */
static u32   prev_len;

static u32 ext2_dir(u32 parent, const char *name) {
    u32 i = ext2_lookup(parent, name);
    if (!i) i = ext2_mkdir(parent, name);
    return i;
}

static int ext2_put(const char *dir, const char *name, const char *data, u32 len) {
    if (!ext2_ok) return -1;
    u32 var = ext2_dir(EXT2_ROOT_INODE, "var");
    if (!var) return -2;
    u32 d = ext2_dir(var, dir);
    if (!d) return -3;
    if (ext2_lookup(d, name)) ext2_unlink(d, name);
    u32 ino = ext2_create_file(d, name);
    if (!ino) return -4;
    if (len && ext2_write_data(ino, 0, data, len) < 0) return -5;
    return 0;
}

static void vfs_put(const char *dir, const char *name, const char *data, u32 len) {
    fs_node_t *root = vfs_root();
    if (!root) return;
    fs_node_t *var = vfs_find(root, "var");
    if (!var) var = vfs_mkdir(root, "var");
    if (!var) return;
    fs_node_t *d = vfs_find(var, dir);
    if (!d) d = vfs_mkdir(var, dir);
    if (!d) return;
    fs_node_t *f = vfs_find(d, name);
    if (!f) f = vfs_mkfile(d, name);
    if (f) vfs_write(f, data, len);
}

static u32 snapshot(void) {
    klog_filter_t all = { -1, 0, 0, 0 };
    return klog_read(flush_buf, sizeof flush_buf, &all);
}

int klog_flush(void) {
    u32 seq = ring_seq;
    u32 n = snapshot();
    int rc = ext2_put("log", "kernel.log", flush_buf, n);
    vfs_put("log", "kernel.log", flush_buf, n);
    flushed_seq = seq;
    last_flush_ms = timer_ms();
    return rc;
}

void klog_boot_online(void) {
    u64 tot, fr;
    ext2_ok = ext2_space(&tot, &fr);
    boot_online = true;
    if (!ext2_ok) { klog(KLOG_WARNING, "klog", "ext2 unavailable; logs are memory-only"); return; }
    u32 ino = ext2_path_to_inode("/var/log/kernel.log");
    if (ino) {
        ext2_inode_t in;
        if (ext2_read_inode(ino, &in) == 0 && in.i_size && in.i_size <= sizeof flush_buf) {
            prev_log = (char *)kmalloc(in.i_size + 1);
            if (prev_log) {
                int n = ext2_read_data(&in, 0, prev_log, in.i_size);
                if (n > 0) {
                    prev_len = (u32)n; prev_log[n] = '\0';
                    ext2_put("log", "kernel.log.1", prev_log, prev_len);
                    vfs_put("log", "kernel.log.1", prev_log, prev_len);
                } else { kfree(prev_log); prev_log = NULL; }
            }
        }
    }
    ext2_dir(ext2_dir(EXT2_ROOT_INODE, "var"), "crash");
    fs_node_t *root = vfs_root();
    fs_node_t *var = root ? vfs_find(root, "var") : NULL;
    if (var && !vfs_find(var, "crash")) vfs_mkdir(var, "crash");
    klog(KLOG_INFO, "klog", "persistent log online (previous boot: %u bytes)", prev_len);
}

void klog_boot_done(void) {
    if (!boot_online) return;
    klog(KLOG_NOTICE, "klog", "boot complete, %u records", ring_count);
    u32 n = snapshot();
    ext2_put("log", "boot.log", flush_buf, n);
    vfs_put("log", "boot.log", flush_buf, n);
    klog_flush();
}

u32 klog_prev_read(char *buf, u32 max) {
    if (!buf || !max) return 0;
    buf[0] = '\0';
    if (!prev_log) return 0;
    u32 n = prev_len, off = 0;
    if (n >= max) { off = n - (max - 1); n = max - 1; }
    kmemcpy(buf, prev_log + off, n);
    buf[n] = '\0';
    return n;
}

/* -- Crash capture ------------------------------------------------------------- */
typedef struct {
    bool used;
    char name[32];
    char reason[72];
    u32  pid, ms;
    rtc_time_t t;
    u64  cr2;
    bool user;
    registers_t regs;
    u64  bt[16]; u32 nbt;
    u64  stack[16]; u32 nstack;
} crash_slot_t;

#define CRASH_SLOTS 4
static crash_slot_t slots[CRASH_SLOTS];
static registers_t last_fault; static bool have_fault; static u64 last_fault_cr2;
static u32 last_fault_ms;
static char last_stamp[48]; static u32 stamp_dups;

static const char *exc_name(u64 n) {
    static const char *const m[] = {
        "Division By Zero", "Debug", "NMI", "Breakpoint", "Overflow", "Bound Range",
        "Invalid Opcode", "No Coprocessor", "Double Fault", "Coprocessor Overrun",
        "Bad TSS", "Segment Not Present", "Stack Fault", "General Protection Fault",
        "Page Fault", "Reserved", "x87 Fault", "Alignment Check", "Machine Check",
        "SIMD Fault" };
    return n < 20 ? m[n] : "Interrupt";
}

void klog_fault_regs(const registers_t *r) {
    if (!r || r->int_no >= 20) return;
    last_fault = *r;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(last_fault_cr2));
    last_fault_ms = timer_ms();
    have_fault = true;
}

static void capture_user_bt(crash_slot_t *s) {
    u64 cr3 = task_current_cr3();
    s->nbt = 0; s->nstack = 0;
    if (!cr3) return;
    pde_t *dir = (pde_t *)cr3;
    s->bt[s->nbt++] = s->regs.rip;
    u64 bp = s->regs.rbp;
    while (s->nbt < 16 && bp && !(bp & 7) &&
           paging_user_range_ok(dir, bp, 16, false)) {
        u64 *fr = (u64 *)bp;
        u64 ret = fr[1], nbp = fr[0];
        if (!ret) break;
        s->bt[s->nbt++] = ret;
        if (nbp <= bp) break;
        bp = nbp;
    }
    u64 sp = s->regs.rsp;
    if (!(sp & 7) && paging_user_range_ok(dir, sp, sizeof s->stack, false)) {
        for (u32 i = 0; i < 16; i++) s->stack[i] = ((u64 *)sp)[i];
        s->nstack = 16;
    }
}

static void capture_kernel_bt(crash_slot_t *s) {
    s->nbt = 0; s->nstack = 0;
    s->bt[s->nbt++] = s->regs.rip;
    u64 sp = s->regs.rsp;
    if (sp < 0x100000ULL || sp >= 0x100000000ULL || (sp & 7)) return;
    /* No frame pointers in the kernel: scan the stack for words that point
     * into the kernel image and report them as probable return addresses. */
    u64 lo = 0x100000ULL, hi = (u64)(uintptr_t)_kernel_end;
    for (u32 i = 0; i < 256 && s->nbt < 16; i++) {
        u64 v = ((u64 *)sp)[i];
        if (v >= lo && v < hi) s->bt[s->nbt++] = v;
    }
    for (u32 i = 0; i < 16; i++) s->stack[i] = ((u64 *)sp)[i];
    s->nstack = 16;
}

static void fill_slot(crash_slot_t *s, const char *name, const char *reason,
                      const registers_t *r, bool user) {
    kmemset(s, 0, sizeof *s);
    task_t *t = task_current();
    copy_trunc(s->name, sizeof s->name, name ? name : (t && t->name[0] ? t->name : "unknown"));
    copy_trunc(s->reason, sizeof s->reason, reason);
    s->pid = t ? t->id : 0;
    s->ms = timer_ms();
    rtc_read(&s->t);
    __asm__ volatile ("mov %%cr2, %0" : "=r"(s->cr2));
    s->user = user;
    if (r) {
        s->regs = *r;
        if (user) capture_user_bt(s); else capture_kernel_bt(s);
    }
}

#define LLU(x) ((unsigned long long)(x))

static void render_report(sb_t *o, const crash_slot_t *s, const char *tail, u32 tail_n) {
    sb_printf(o, "CareOS crash report\n");
    sb_printf(o, "format: 1\n");
    sb_printf(o, "process: %s\npid: %u\n", s->name, s->pid);
    sb_printf(o, "kind: %s\n", s->user ? "user" : "kernel");
    sb_printf(o, "reason: %s\n", s->reason);
    sb_printf(o, "time: %04u-%02u-%02u %02u:%02u:%02u\nuptime_ms: %u\n",
              s->t.year, s->t.month, s->t.day, s->t.hour, s->t.minute, s->t.second, s->ms);
    if (s->regs.rip || s->regs.cs) {
        const registers_t *r = &s->regs;
        sb_printf(o, "exception: %llu (%s) err=0x%llx cr2=0x%llx\n",
                  LLU(r->int_no), exc_name(r->int_no), LLU(r->err_code), LLU(s->cr2));
        sb_printf(o, "registers:\n");
        sb_printf(o, "  rip=%016llx rsp=%016llx rbp=%016llx rflags=%llx cs=%llx ss=%llx\n",
                  LLU(r->rip), LLU(r->rsp), LLU(r->rbp), LLU(r->rflags), LLU(r->cs), LLU(r->ss));
        sb_printf(o, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n",
                  LLU(r->rax), LLU(r->rbx), LLU(r->rcx), LLU(r->rdx));
        sb_printf(o, "  rsi=%016llx rdi=%016llx r8 =%016llx r9 =%016llx\n",
                  LLU(r->rsi), LLU(r->rdi), LLU(r->r8), LLU(r->r9));
        sb_printf(o, "  r10=%016llx r11=%016llx r12=%016llx r13=%016llx\n",
                  LLU(r->r10), LLU(r->r11), LLU(r->r12), LLU(r->r13));
        sb_printf(o, "  r14=%016llx r15=%016llx\n", LLU(r->r14), LLU(r->r15));
    }
    sb_printf(o, "backtrace:\n");
    for (u32 i = 0; i < s->nbt; i++)
        sb_printf(o, "  #%u 0x%016llx\n", i, LLU(s->bt[i]));
    if (!s->user) sb_printf(o, "  (kernel: stack-scan guess; resolve with addr2line -e kernel/kernel.elf)\n");
    if (s->nstack) {
        sb_printf(o, "stack:\n");
        for (u32 i = 0; i + 1 < s->nstack; i += 2)
            sb_printf(o, "  %016llx %016llx\n", LLU(s->stack[i]), LLU(s->stack[i + 1]));
    }
    sb_printf(o, "recent log:\n");
    if (tail_n) sb_printf(o, "%s", tail);
}

static int write_crash_file(const crash_slot_t *s, char *path_out, u32 path_max, bool allow_vfs) {
    static char tail[3072];
    klog_filter_t f = { -1, 0, 0, 20 };
    u32 tn = klog_read(tail, sizeof tail, &f);
    sb_t o = { crash_buf, sizeof crash_buf, 0 };
    crash_buf[0] = '\0';
    render_report(&o, s, tail, tn);

    char nm[28]; u32 k = 0;
    for (u32 i = 0; s->name[i] && k < sizeof nm - 1; i++) {
        char c = s->name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        nm[k++] = ok ? c : '_';
    }
    if (!k) nm[k++] = 'x';
    nm[k] = '\0';
    char stamp[48];
    ksprintf(stamp, "%s-%04u%02u%02u-%02u%02u%02u", nm, s->t.year, s->t.month, s->t.day,
             s->t.hour, s->t.minute, s->t.second);
    char file[80];
    if (!kstrcmp(stamp, last_stamp)) { stamp_dups++; ksprintf(file, "%s-%u.txt", stamp, stamp_dups + 1); }
    else { kstrcpy(last_stamp, stamp); stamp_dups = 0; ksprintf(file, "%s.txt", stamp); }

    int rc = ext2_put("crash", file, crash_buf, o.len);
    if (allow_vfs) vfs_put("crash", file, crash_buf, o.len);
    if (path_out && path_max) {
        char p[110];
        ksprintf(p, "%s/%s", KLOG_CRASH_DIR, file);
        copy_trunc(path_out, path_max, p);
    }
    return rc;
}

int log_crash_report(const char *name, const char *reason, const registers_t *r,
                     char *path_out, u32 path_max) {
    static crash_slot_t s;
    fill_slot(&s, name, reason, r, r && (r->cs & 3) == 3);
    char p[110];
    int rc = write_crash_file(&s, p, sizeof p, true);
    klog(KLOG_ERR, "crash", "report %s (%s)", p, s.reason);
    if (path_out) copy_trunc(path_out, path_max, p);
    return rc;
}

/* Called from the exception handler (interrupts off, possibly mid-ext2 in
 * another task): only capture; the disk write happens later in klog_poll(). */
void klog_user_crash(const registers_t *r) {
    char reason[72], m[KLOG_MSGMAX];
    task_t *t = task_current();
    ksprintf(reason, "%s at rip=0x%llx", exc_name(r->int_no), LLU(r->rip));
    ksprintf(m, "process '%s' pid %u killed: %s", t ? t->name : "?", t ? t->id : 0, reason);
    ring_commit(KLOG_ERR, "crash", m);
    u64 f = irq_save();
    for (u32 i = 0; i < CRASH_SLOTS; i++) {
        if (slots[i].used) continue;
        fill_slot(&slots[i], NULL, reason, r, true);
        slots[i].used = true;
        break;
    }
    irq_restore(f);
}

void klog_poll(void) {
    if (!boot_online) return;
    for (u32 i = 0; i < CRASH_SLOTS; i++) {
        if (!slots[i].used) continue;
        static crash_slot_t copy;
        char p[110];
        copy = slots[i];
        slots[i].used = false;
        write_crash_file(&copy, p, sizeof p, true);
        klog(KLOG_NOTICE, "crash", "crash report written: %s", p);
    }
    u32 now = timer_ms();
    if (ring_seq != flushed_seq && (u32)(now - last_flush_ms) > 60000u)
        klog_flush();
}

/* Reentrancy guard: a fault while reporting a panic must not loop. */
static volatile int panicking;

void klog_panic_report(u32 code, const char *msg) {
    if (panicking) return;
    panicking = 1;
    char reason[72];
    ksprintf(reason, "kernel panic 0x%x: %s", code, msg ? msg : "(null)");
    ring_commit(KLOG_EMERG, "panic", reason);
    /* Dump the tail of the log to serial so it survives even if disk fails. */
    static char tail[2048];
    klog_filter_t f = { -1, 0, 0, 24 };
    klog_read(tail, sizeof tail, &f);
    raw_serial("---- klog tail ----\n");
    raw_serial(tail);
    raw_serial("-------------------\n");

    static crash_slot_t s;
    registers_t cur; kmemset(&cur, 0, sizeof cur);
    bool recent = have_fault && (u32)(timer_ms() - last_fault_ms) < 1000u;
    if (recent) {
        cur = last_fault;
    } else {
        cur.int_no = 0xFF;
        __asm__ volatile ("mov %%rsp, %0" : "=r"(cur.rsp));
        cur.rip = (u64)__builtin_return_address(0);
        cur.cs = 0x08;
    }
    fill_slot(&s, "kernel", reason, &cur, false);
    if (recent) s.cr2 = last_fault_cr2;
    /* Disk write is best effort and happens after the screen/serial message;
     * skip the VFS mirror (it allocates) to keep this path minimal. */
    if (ext2_ok) {
        char p[110];
        write_crash_file(&s, p, sizeof p, false);
        raw_serial("[klog] crash report: "); raw_serial(p); raw_serial("\n");
        klog_flush();
    }
}

/* -- Syscall backends -------------------------------------------------------------- */
i32 klog_sys_log(u32 level, const char *user_msg) {
    char tmp[KLOG_MSGMAX];
    u32 n = 0;
    /* Byte-wise validated copy so a short string at the end of a mapped page
     * still works and an unmapped pointer returns -EFAULT. */
    for (; n < sizeof tmp - 1; n++) {
        char c;
        if (copy_from_user(&c, user_msg + n, 1) != 0) return n ? 0 : -14;
        tmp[n] = c;
        if (!c) break;
    }
    tmp[n] = '\0';
    task_t *t = task_current();
    ring_commit(level > 7 ? KLOG_INFO : (int)level, t && t->name[0] ? t->name : "user", tmp);
    return 0;
}

i32 klog_sys_read(char *user_buf, u32 cap, u32 max_level) {
    static char kb[4096];
    if (cap > sizeof kb) cap = sizeof kb;
    if (!cap) return 0;
    klog_filter_t f = { max_level > 7 ? -1 : (int)max_level, 0, 0, 0 };
    u32 n = klog_read(kb, cap, &f);
    if (copy_to_user(user_buf, kb, n + 1) != 0) return -14;
    return (i32)n;
}

/* -- libc syslog() ------------------------------------------------------------------- */
void syslog(int priority, const char *fmt, ...) {
    char msg[KLOG_MSGMAX];
    va_list ap; va_start(ap, fmt);
    kvsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    task_t *t = task_current();
    ring_commit(priority & 7, t && t->name[0] ? t->name : "app", msg);
}

/* -- Terminal commands: dmesg / logview ---------------------------------------------- */
static char cmd_out[12 * 1024];

static void cmd_usage(sb_t *o, const char *cmd) {
    sb_printf(o, "usage: %s [-l LEVEL] [-t TAG] [-g TEXT] [-n COUNT] [-a]\n", cmd);
    sb_printf(o, "  -l LEVEL  show LEVEL and more severe (emerg..debug or 0-7)\n");
    sb_printf(o, "  -t TAG    only this subsystem tag     -g TEXT  substring filter\n");
    sb_printf(o, "  -n COUNT  newest COUNT lines (default 60)   -a all (newest that fit)\n");
    sb_printf(o, "  -p        previous boot's log         clear   empty the ring buffer\n");
    sb_printf(o, "  logview also: crashes | crash <file> | flush | tags\n");
}

static void list_crashes(sb_t *o) {
    if (!ext2_ok) { sb_printf(o, "(storage offline: no persisted crash reports)\n"); return; }
    u32 ino = ext2_path_to_inode(KLOG_CRASH_DIR);
    static ext2_dirent_info_t ents[32];
    u32 cnt = 0;
    if (!ino || ext2_list_dir(ino, ents, 32, &cnt) != 0) { sb_printf(o, "(no crash reports)\n"); return; }
    u32 shown = 0;
    for (u32 i = 0; i < cnt; i++) {
        if (ents[i].name[0] == '.') continue;
        sb_printf(o, "%s/%s\n", KLOG_CRASH_DIR, ents[i].name);
        shown++;
    }
    if (!shown) sb_printf(o, "(no crash reports)\n");
}

static void show_crash(sb_t *o, const char *file) {
    char path[160];
    if (!file || kstrchr(file, '/') ) {
        /* accept a full /var/crash/x path or a bare name */
        const char *base = file ? file : "";
        const char *sl = kstrrchr(base, '/');
        file = sl ? sl + 1 : base;
    }
    ksprintf(path, "%s/%s", KLOG_CRASH_DIR, file);
    u32 ino = ext2_ok ? ext2_path_to_inode(path) : 0;
    if (!ino) { sb_printf(o, "logview: no such report: %s\n", path); return; }
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0) { sb_printf(o, "logview: read error\n"); return; }
    u32 n = in.i_size;
    u32 room = o->cap - o->len - 1;
    if (n > room) n = room;
    int got = ext2_read_data(&in, 0, o->p + o->len, n);
    if (got > 0) o->len += (u32)got;
    o->p[o->len] = '\0';
}

const char *klog_command(int argc, char **argv) {
    sb_t o = { cmd_out, sizeof cmd_out, 0 };
    cmd_out[0] = '\0';
    const char *cmd = argc > 0 ? argv[0] : "dmesg";
    bool is_logview = !kstrcmp(cmd, "logview");
    klog_filter_t f = { -1, 0, 0, 60 };
    bool prev = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!kstrcmp(a, "clear") || !kstrcmp(a, "-c")) { klog_clear(); sb_printf(&o, "%s: cleared\n", cmd); return cmd_out; }
        if (!kstrcmp(a, "-h") || !kstrcmp(a, "--help") || !kstrcmp(a, "help")) { cmd_usage(&o, cmd); return cmd_out; }
        if (!kstrcmp(a, "-a")) { f.last_n = 0; continue; }
        if (!kstrcmp(a, "-p") || !kstrcmp(a, "prev")) { prev = true; continue; }
        if (is_logview && !kstrcmp(a, "crashes")) { list_crashes(&o); return cmd_out; }
        if (is_logview && !kstrcmp(a, "crash")) { show_crash(&o, i + 1 < argc ? argv[i + 1] : NULL); return cmd_out; }
        if (is_logview && !kstrcmp(a, "flush")) {
            int rc = klog_flush();
            if (rc == 0) sb_printf(&o, "flushed to %s/kernel.log\n", KLOG_LOG_DIR);
            else sb_printf(&o, "flushed to memory only (disk rc=%d)\n", rc);
            return cmd_out;
        }
        if (is_logview && !kstrcmp(a, "tags")) {
            static char tags[16][KLOG_TAGMAX]; u32 nt = 0;
            for (u32 k = 0; k < ring_count && nt < 16; k++) {
                const klog_rec_t *r = &ring[(ring_head + KLOG_RING - ring_count + k) % KLOG_RING];
                bool dup = false;
                for (u32 t = 0; t < nt; t++) if (!kstrcmp(tags[t], r->tag)) { dup = true; break; }
                if (!dup) { kstrcpy(tags[nt++], r->tag); }
            }
            for (u32 t = 0; t < nt; t++) sb_printf(&o, "%s ", tags[t]);
            sb_printf(&o, "\n");
            return cmd_out;
        }
        if (i + 1 < argc && (!kstrcmp(a, "-l") || !kstrcmp(a, "-t") || !kstrcmp(a, "-g") || !kstrcmp(a, "-n"))) {
            const char *v = argv[++i];
            if (a[1] == 'l') {
                f.max_level = klog_level_from_name(v);
                if (f.max_level < 0) { sb_printf(&o, "%s: bad level '%s'\n", cmd, v); return cmd_out; }
            } else if (a[1] == 't') f.tag = v;
            else if (a[1] == 'g') f.grep = v;
            else f.last_n = (u32)katoi(v);
            continue;
        }
        sb_printf(&o, "%s: unknown option '%s'\n", cmd, a);
        cmd_usage(&o, cmd);
        return cmd_out;
    }
    if (prev) {
        if (!prev_log) { sb_printf(&o, "(no previous boot log)\n"); return cmd_out; }
        klog_prev_read(cmd_out, sizeof cmd_out);
        return cmd_out;
    }
    u32 n = klog_read(cmd_out, sizeof cmd_out, &f);
    if (!n) sb_printf(&o, "(no matching log records)\n");
    return cmd_out;
}
