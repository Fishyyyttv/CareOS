/* =============================================================================
 * CareOS - kernel/crash.c
 *
 * Crash isolation for ring-3 processes and a diagnosable kernel panic.
 *
 *  - A fault in ring 3 (#DE #UD #GP #PF #SS ...) is turned into a POSIX-style
 *    signal (SIGFPE/SIGILL/SIGSEGV/SIGBUS), recorded on the task (exit reason,
 *    CR2, RIP, error code) and in a ring-buffer crash log, and the task exits
 *    with status 128+signal. The launcher gets SIGCHLD. The address space,
 *    kernel stack, file descriptors and registered cleanup hooks are released
 *    by task_reap() (see scheduler.c) exactly as for a normal exit.
 *  - A fault in ring 0 while a *user task is on the CPU* (i.e. inside one of its
 *    syscalls) kills that task instead of the machine; any other kernel fault
 *    ends in crash_panic(): register dump on serial and on the framebuffer.
 * ============================================================================= */
#include "crash.h"
#include "native.h"
#include "gui.h"
#include "font.h"
#include "trustlog.h"

/* -- small formatting helpers ------------------------------------------------ */
static void hex64(char *out, u64 v) {           /* writes 16 hex digits + NUL */
    for (int i = 15; i >= 0; i--) { out[i] = "0123456789abcdef"[v & 15]; v >>= 4; }
    out[16] = 0;
}
static void sw(const char *s) { serial_write(s); }
static void swh(const char *label, u64 v) {
    char b[20]; sw(label); sw("0x"); hex64(b, v); sw(b);
}

const char *crash_signal_name(int sig) {
    switch (sig) {
    case 0: return "exit";
    case CRASH_SIGILL: return "SIGILL";
    case CRASH_SIGTRAP: return "SIGTRAP";
    case CRASH_SIGBUS: return "SIGBUS";
    case CRASH_SIGFPE: return "SIGFPE";
    case SIGKILL: return "SIGKILL";
    case CRASH_SIGSEGV: return "SIGSEGV";
    default: return "SIG?";
    }
}

int crash_signal_for_vector(u32 v) {
    switch (v) {
    case 0:  return CRASH_SIGFPE;    /* divide error */
    case 1: case 3: return CRASH_SIGTRAP;
    case 4: case 5: return CRASH_SIGSEGV;   /* INTO / BOUND */
    case 6:  return CRASH_SIGILL;    /* invalid opcode */
    case 7:  return CRASH_SIGILL;    /* no FPU */
    case 16: case 19: return CRASH_SIGFPE;
    case 17: return CRASH_SIGBUS;    /* alignment check */
    default: return CRASH_SIGSEGV;   /* #SS #NP #GP #PF and the rest */
    }
}

static const char *vector_name(u32 v) {
    static const char *n[] = {
        "Divide Error", "Debug", "NMI", "Breakpoint", "Overflow", "Bound Range",
        "Invalid Opcode", "No FPU", "Double Fault", "Coproc Overrun", "Bad TSS",
        "Segment Not Present", "Stack Fault", "General Protection", "Page Fault",
        "Reserved", "x87 FP", "Alignment Check", "Machine Check", "SIMD FP" };
    return v < 20 ? n[v] : "Exception";
}

/* -- crash log ring buffer --------------------------------------------------- */
#define CRASH_LOG_N 16
static crash_info_t crash_log[CRASH_LOG_N];
static u32 crash_total;

void crash_log_record(const crash_info_t *ci) {
    crash_log[crash_total % CRASH_LOG_N] = *ci;
    crash_total++;
}
u32 crash_log_total(void) { return crash_total; }
bool crash_log_get(u32 back, crash_info_t *out) {
    if (back >= crash_total || back >= CRASH_LOG_N) return false;
    *out = crash_log[(crash_total - 1 - back) % CRASH_LOG_N];
    return true;
}

/* -- cleanup hooks ----------------------------------------------------------- */
#define CRASH_HOOKS_MAX 8
static crash_cleanup_fn hooks[CRASH_HOOKS_MAX];
int crash_cleanup_register(crash_cleanup_fn fn) {
    for (int i = 0; i < CRASH_HOOKS_MAX; i++) {
        if (hooks[i] == fn) return 0;
        if (!hooks[i]) { hooks[i] = fn; return 0; }
    }
    return -1;
}
void crash_run_cleanup(u32 tid) {
    for (int i = 0; i < CRASH_HOOKS_MAX; i++) if (hooks[i]) hooks[i](tid);
}

/* -- fault reporting --------------------------------------------------------- */
static u64 read_cr2(void) { u64 v; __asm__ volatile ("mov %%cr2,%0" : "=r"(v)); return v; }
static u64 read_cr3(void) { u64 v; __asm__ volatile ("mov %%cr3,%0" : "=r"(v)); return v; }
static u64 read_cr4(void) { u64 v; __asm__ volatile ("mov %%cr4,%0" : "=r"(v)); return v; }
static u64 read_cr0(void) { u64 v; __asm__ volatile ("mov %%cr0,%0" : "=r"(v)); return v; }

static void log_fault(const char *who, const registers_t *r, int sig, u64 cr2, const task_t *t) {
    char nb[12];
    sw("\n[crash] "); sw(who); sw(": task '"); sw(t ? t->name : "?");
    sw("' id="); kitoa(t ? (i32)t->id : 0, nb, 10); sw(nb);
    sw(" "); sw(vector_name((u32)r->int_no)); sw(" -> "); sw(crash_signal_name(sig));
    swh("\n  rip=", r->rip); swh(" rsp=", r->rsp); swh(" err=", r->err_code);
    if (r->int_no == 14) swh(" cr2=", cr2);
    if (r->int_no == 6 && (r->cs & 3)) {
        u8 at[12];
        if (!copy_from_user(at, (const void *)(uintptr_t)r->rip, sizeof at)) for (u32 i = 0; i < sizeof at; i++) swh(i ? " " : " code ", at[i]);
    }
    sw("\n");
}

static void record(const task_t *t, u32 vec, int sig, u64 cr2, const registers_t *r, bool kmode) {
    crash_info_t ci;
    kmemset(&ci, 0, sizeof ci);
    ci.tid = t ? t->id : 0;
    if (t) kstrncpy(ci.name, t->name, 31);
    ci.exit_code = 128 + sig; ci.exit_signal = sig; ci.vector = vec;
    ci.fault_addr = cr2; ci.fault_rip = r->rip; ci.err_code = r->err_code;
    ci.time_ms = timer_ms(); ci.kernel_mode = kmode;
    crash_log_record(&ci);
}

void crash_user_fault(registers_t *r) {
    task_t *t = task_current();
    u64 cr2 = (r->int_no == 14) ? read_cr2() : 0;
    int sig = crash_signal_for_vector((u32)r->int_no);
    log_fault("user fault", r, sig, cr2, t);
    task_set_exit_reason(sig, (u32)r->int_no, cr2, r->rip, r->err_code, false);
    record(t, (u32)r->int_no, sig, cr2, r, false);
    task_exit_with_status(128 + sig);
}

/* A kernel-mode exception taken while a user task is current is a bug reached
 * from that task's syscall (the kernel never faults in IRQ context on purpose).
 * Contain it by killing the task. Never do this for NMI/double fault/machine
 * check, or when we are already handling a fault (recursion). */
static int in_recovery;
void crash_kernel_fault_try_recover(registers_t *r) {
    u32 v = (u32)r->int_no;
    task_t *t = task_current();
    if (!(v == 0 || v == 6 || v == 12 || v == 13 || v == 14 || v == 16 || v == 19)) return;
    if (!t || t->cr3 == 0 || in_recovery) return;
    in_recovery++;
    u64 cr2 = (v == 14) ? read_cr2() : 0;
    int sig = crash_signal_for_vector(v);
    log_fault("KERNEL fault in syscall context, killing task", r, sig, cr2, t);
    task_set_exit_reason(sig, v, cr2, r->rip, r->err_code, true);
    record(t, v, sig, cr2, r, true);
    in_recovery = 0;   /* the task is torn down below; the kernel carries on */
    task_exit_with_status(128 + sig);
}

/* -- panic screen ------------------------------------------------------------ */
static i32 py, px0;
static const font_face_t *pface;
static void pline(const char *s) {
    sw(s); sw("\n");
    if (!pface || !FRAMEBUFFER || !SCREEN_W) return;
    i32 x = px0;
    for (const char *p = s; *p; p++) {
        u8 c = (u8)*p;
        if (c < FONT_FIRST_CH || c > FONT_LAST_CH) { x += pface->advance; continue; }
        const glyph_t *g = &pface->glyphs[c - FONT_FIRST_CH];
        i32 ox = x + g->bearing_x, oy = py + ((i32)pface->baseline - g->bearing_y);
        for (i32 row = 0; row < g->h; row++)
            for (i32 col = 0; col < g->w; col++) {
                u8 a = pface->coverage[g->offset + (u32)row * g->w + (u32)col];
                i32 X = ox + col, Y = oy + row;
                if (a < 96 || X < 0 || Y < 0 || (u32)X >= SCREEN_W || (u32)Y >= SCREEN_H) continue;
                FRAMEBUFFER[(u32)Y * (SCREEN_PITCH / 4) + (u32)X] = 0x00FFFFFF;
            }
        x += pface->advance;
    }
    py += pface->line_h + 2;
}

static void pkv(const char *a, u64 va, const char *b, u64 vb, const char *c, u64 vc) {
    char l[128]; int n = 0; char h[20];
    const char *lab[3] = {a, b, c}; u64 val[3] = {va, vb, vc};
    for (int i = 0; i < 3; i++) {
        if (!lab[i]) continue;
        for (const char *p = lab[i]; *p && n < 100; p++) l[n++] = *p;
        l[n++] = '0'; l[n++] = 'x'; hex64(h, val[i]);
        for (int k = 0; k < 16; k++) l[n++] = h[k];
        l[n++] = ' ';
    }
    l[n] = 0; pline(l);
}

static int cat(char *l, int n, const char *s) {
    while (*s && n < 110) l[n++] = *s++;
    return n;
}

static bool panicking;

void crash_panic(u32 code, const char *msg, const registers_t *r, u64 caller) {
    __asm__ volatile ("cli");
    if (panicking) { for (;;) __asm__ volatile ("hlt"); }   /* panic inside panic */
    panicking = true;

    pface = font_face_at(FONT_BODY);
    px0 = 24; py = 20;
    vgpu_handoff();                          /* the panic is drawn into the framebuffer: show it */
    if (FRAMEBUFFER && SCREEN_W && SCREEN_H) {
        u32 pitch = SCREEN_PITCH / 4;
        for (u32 y = 0; y < SCREEN_H; y++)
            for (u32 x = 0; x < SCREEN_W; x++) FRAMEBUFFER[y * pitch + x] = 0x00700000;
    }
    task_t *t = task_current();
    char l[128]; int n;

    pline("*** CareOS KERNEL PANIC ***");
    pline(msg ? msg : "(no message)");
    pkv("code=", code, "caller=", caller, NULL, 0);
    n = cat(l, 0, "task: "); if (t) n = cat(l, n, t->name);
    l[n] = 0; pline(l);

    if (r) {
        n = cat(l, 0, "exception: "); n = cat(l, n, vector_name((u32)r->int_no));
        l[n] = 0; pline(l);
        pkv("vec=", r->int_no, "err=", r->err_code, "cr2=", read_cr2());
        pkv("rip=", r->rip, "cs=", r->cs, "rflags=", r->rflags);
        pkv("rsp=", r->rsp, "ss=", r->ss, NULL, 0);
        pkv("rax=", r->rax, "rbx=", r->rbx, "rcx=", r->rcx);
        pkv("rdx=", r->rdx, "rsi=", r->rsi, "rdi=", r->rdi);
        pkv("rbp=", r->rbp, "r8 =", r->r8, "r9 =", r->r9);
        pkv("r10=", r->r10, "r11=", r->r11, "r12=", r->r12);
        pkv("r13=", r->r13, "r14=", r->r14, "r15=", r->r15);
        if (r->int_no == 14) {
            n = cat(l, 0, "pf: ");
            n = cat(l, n, (r->err_code & 1) ? "protection " : "not-present ");
            n = cat(l, n, (r->err_code & 2) ? "write " : "read ");
            n = cat(l, n, (r->err_code & 4) ? "user " : "kernel ");
            if (r->err_code & 16) n = cat(l, n, "ifetch");
            l[n] = 0; pline(l);
        }
        /* Stack words: only where the identity map certainly covers them. */
        u64 sp = r->rsp;
        if ((r->cs & 3) == 0 && sp > 0x1000 && sp < 0xC0000000ULL && !(sp & 7)) {
            pline("stack:");
            for (int i = 0; i < 4; i++) {
                const u64 *w = (const u64 *)(sp + (u64)i * 24);
                pkv("", w[0], "", w[1], "", w[2]);
            }
        }
    } else {
        u64 rsp, rbp;
        __asm__ volatile ("mov %%rsp,%0; mov %%rbp,%1" : "=r"(rsp), "=r"(rbp));
        pkv("rsp=", rsp, "rbp=", rbp, NULL, 0);
    }
    pkv("cr0=", read_cr0(), "cr3=", read_cr3(), "cr4=", read_cr4());
    {
        char nb[12]; kitoa((i32)crash_total, nb, 10);
        n = cat(l, 0, "user crashes so far: "); n = cat(l, n, nb); l[n] = 0; pline(l);
    }
    pline("System halted.");
    /* Leave a note for the next boot (raw sector, PIO): it is shown once after sign-in. */
    trustlog_panic_write(code, msg, r ? (u32)r->int_no : 0xFFu, r ? r->rip : caller,
                         (r && r->int_no == 14) ? read_cr2() : 0, t ? t->name : "");
    for (;;) __asm__ volatile ("hlt");
}
