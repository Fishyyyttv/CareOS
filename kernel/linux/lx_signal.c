/* CareOS kernel/linux/lx_signal.c -- Linux signals.
 *
 * Signals are delivered on the way back to ring 3 (end of a syscall, a fault,
 * an IRQ that interrupted user code) by rewriting the saved registers_t into
 * a standard x86-64 rt_sigframe on the user stack:
 *
 *   rsp ->  pretcode (sa_restorer)            8
 *           ucontext {flags, link, stack, sigcontext, sigmask}   304
 *           siginfo                         128
 *   ...     the vector registers (64-aligned)   above the frame: 512 bytes, or
 *           with AVX 832 and a mark behind them, laid out as Linux does
 *
 * rt_sigreturn reads the ucontext back with everything a program may not
 * choose forced: ring 3 selectors, no IOPL, canonical user rip/rsp, a valid
 * MXCSR. A bad context ends in SIGSEGV for the program, never a kernel fault. */
#include "lx.h"
#include "fpu.h"
#include "native.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

#define SIG_DFL 0
#define SIG_IGN 1
#define SA_SIGINFO   0x00000004u
#define SA_ONSTACK   0x08000000u
#define SA_RESTART   0x10000000u
#define SA_NODEFER   0x40000000u
#define SA_RESETHAND 0x80000000u
#define SA_RESTORER  0x04000000u
#define SS_ONSTACK 1
#define SS_DISABLE 2
#define MINSIGSTKSZ 2048
#define LX_SIGKILL 9
#define LX_SIGSEGV 11
#define LX_SIGSTOP 19
#define BIT(s) (1ULL << ((s) - 1))
#define UNBLOCKABLE (BIT(LX_SIGKILL) | BIT(LX_SIGSTOP))
#define SI_USER   0
#define SI_KERNEL 0x80
#define SI_TKILL  (-6)

typedef struct __attribute__((packed)) {
    u64 r8, r9, r10, r11, r12, r13, r14, r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, eflags;
    u16 cs, gs, fs, ss;
    u64 err, trapno, oldmask, cr2, fpstate, reserved[8];
} lx_sigcontext_t;
typedef struct __attribute__((packed)) {
    u64 flags, link;
    u64 ss_sp; i32 ss_flags; i32 pad; u64 ss_size;
    lx_sigcontext_t mc;
    u64 sigmask;
} lx_ucontext_t;
typedef struct __attribute__((packed)) {
    u64 pretcode;
    lx_ucontext_t uc;
    u8 info[128];
} lx_sigframe_t;
_Static_assert(sizeof(lx_sigcontext_t) == 256, "sigcontext");
_Static_assert(sizeof(lx_ucontext_t) == 304, "ucontext");

/* ── process / thread objects ─────────────────────────────────────────────── */
lx_thread_t *lx_thread_current(void) { return (lx_thread_t *)task_lx(); }
lx_proc_t *lx_proc_current(void) { lx_thread_t *t = lx_thread_current(); return t ? t->proc : 0; }

lx_proc_t *lx_proc_new(void) {
    lx_proc_t *p = (lx_proc_t *)kmalloc(sizeof *p);
    lx_sighand_t *h = (lx_sighand_t *)kmalloc(sizeof *h);
    lx_fd_t *c0 = (lx_fd_t *)kmalloc(sizeof(lx_fd_t) * LX_FD_CHUNK);
    if (!p || !h || !c0) { if (p) kfree(p); if (h) kfree(h); if (c0) kfree(c0); return 0; }
    kmemset(p, 0, sizeof *p); kmemset(h, 0, sizeof *h); kmemset(c0, 0, sizeof(lx_fd_t) * LX_FD_CHUNK);
    p->fdc[0] = c0;
    h->refs = 1; p->sighand = h; p->refs = 1;
    return p;
}

void lx_proc_put(lx_proc_t *p) {
    if (!p) return;
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    u32 left = --p->refs;
    u32 hleft = left ? 1 : --p->sighand->refs;
    if (!left && p->pid) task_slot_hold(p->pid - 1, false);   /* its pid may be reused now */
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (left) return;
    if (!hleft) kfree(p->sighand);
    lx_vm_put(p->vm);
    lx_console_put(p->con);
    lx_fd_free(p);
    kfree(p);
}

/* ── sending ──────────────────────────────────────────────────────────────── */
static bool valid_sig(u64 s) { return s >= 1 && s <= LX_NSIG; }

void lx_signal_send_thread(lx_thread_t *t, int sig, const lx_kinfo_t *info) {
    if (!t || !valid_sig((u64)sig)) return;
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (!(t->pending & BIT(sig))) { t->pending |= BIT(sig); if (info) t->info[sig] = *info; }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

int lx_signal_send_proc(lx_proc_t *p, int sig, const lx_kinfo_t *info) {
    if (!p || !valid_sig((u64)sig)) return -LX_EINVAL;
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    if (!(p->pending & BIT(sig))) { p->pending |= BIT(sig); if (info) p->info[sig] = *info; }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return 0;
}

static u64 deliverable(lx_thread_t *t) {
    return (t->pending | t->proc->pending) & ~(t->sigmask & ~UNBLOCKABLE);
}

/* Its thread is in its own code: should it come out of there? */
bool lx_wants_kernel(void *lx) { lx_thread_t *t = (lx_thread_t *)lx; return t && (t->doomed || deliverable(t)); }
/* On its way there (interrupts off). */
void lx_last_look(registers_t *r) {
    lx_thread_t *t = lx_thread_current();
    if (t->doomed && !t->frame) lx_doomed_exit();
    if (deliverable(t)) lx_signal_deliver(r);
}

/* Is something waiting that would run a handler or end the program? */
bool lx_signal_pending_interrupts(void) {
    lx_thread_t *t = lx_thread_current();
    if (!t) return false;
    if (t->doomed) return true;                    /* killed: every wait unwinds (lx_thread_kill) */
    u64 d = deliverable(t);
    for (int s = 1; d && s <= LX_NSIG; s++, d >>= 1) {
        if (!(d & 1)) continue;
        u64 h = t->proc->sighand->act[s].handler;
        if (h == SIG_IGN) continue;
        if (h == SIG_DFL && (s == 17 || s == 23 || s == 28 || (s >= 18 && s <= 22))) continue;  /* ignored by default */
        return true;
    }
    return false;
}

/* ── default actions ──────────────────────────────────────────────────────── */
static bool default_ignores(int s) { return s == 17 || s == 23 || s == 28; }       /* CHLD URG WINCH */
static bool is_stop_or_cont(int s) { return s == 18 || s == 19 || s == 20 || s == 21 || s == 22; }

static bool s_stop_logged;
__attribute__((noreturn)) static void die_by(int sig) {
    char b[12];
    lx_thread_t *t = lx_thread_current();
    if (t) { lx_crash_died(t->proc->pid, sig); t->exit_word = (u32)sig; t->exit_set = true; lx_group_exit((u32)sig); }
    serial_write("[linux] "); serial_write(task_current()->name); serial_write(" killed by signal ");
    kutoa((u32)sig, b, 10); serial_write(b); serial_write("\n");
    task_exit_with_status(128 + sig);
    for (;;) {}
}

/* ── frame building ───────────────────────────────────────────────────────── */
static bool user_ok(u64 v) { v = lx_addr(lx_vm_current(), v); return v >= LX_USER_MIN && v < LX_USER_MAX; }
static bool on_alt(lx_thread_t *t, u64 sp) { return t->alt_size && sp - t->alt_sp < t->alt_size; }

static u32 s_mxcsr_mask;
#define FP_MAGIC1 0x46505853u              /* at 464 of the 512: there is more, how much, and what */
#define FP_MAGIC2 0x46505845u              /* behind it all */
#define FP_SW     464u

static void fill_info(u8 *out, int sig, const lx_kinfo_t *k) {
    kmemset(out, 0, 128);
    *(i32 *)(out + 0) = sig;                  /* si_signo */
    *(i32 *)(out + 8) = k->code;              /* si_code (si_errno at 4 stays 0) */
    if (sig == 11 || sig == 7 || sig == 4 || sig == 8) *(u64 *)(out + 16) = k->addr;  /* si_addr */
    else { *(u32 *)(out + 16) = k->pid; *(u32 *)(out + 20) = k->uid; }
}

/* Push a frame for sig and point r at the handler. false: the frame could not be written. */
static bool setup_frame(registers_t *r, lx_thread_t *t, int sig, const lx_sigaction_t *a, const lx_kinfo_t *k) {
    u64 old_mask = t->restore_mask ? t->saved_mask : t->sigmask;
    u64 sp = r->rsp;
    bool alt = (a->flags & SA_ONSTACK) && t->alt_size && !(t->alt_flags & SS_DISABLE) && !on_alt(t, sp);
    if (alt) sp = t->alt_sp + t->alt_size; else sp -= 128;               /* skip the red zone */
    u32 fpn = g_fpu_mask ? FPU_WIDE + 4 : 512;
    u64 fp = (sp - fpn) & ~63ULL;
    u64 fr = ((fp - sizeof(lx_sigframe_t)) & ~15ULL) - 8;                 /* (rsp + 8) % 16 == 0 */
    if (!user_ok(fr)) return false;

    u8 fx[FPU_AREA] __attribute__((aligned(64)));      /* per task: another task may deliver meanwhile */
    kmemset(fx, 0, sizeof fx);
    fpu_save(fx);
    if (!s_mxcsr_mask) { u32 m = *(u32 *)(fx + 28); s_mxcsr_mask = m ? m : 0xFFBF; }

    if (g_fpu_mask) {
        u32 *sw = (u32 *)(fx + FP_SW);
        kmemset(sw, 0, 48);
        sw[0] = FP_MAGIC1; sw[1] = fpn; sw[2] = g_fpu_mask; sw[4] = FPU_WIDE;
        *(u32 *)(fx + FPU_WIDE) = FP_MAGIC2;
    }

    lx_sigframe_t f;
    kmemset(&f, 0, sizeof f);
    f.uc.flags = g_fpu_mask ? 1 : 0;                                       /* UC_FP_XSTATE */
    f.pretcode = a->restorer;
    f.uc.ss_sp = t->alt_sp; f.uc.ss_size = t->alt_size;
    f.uc.ss_flags = t->alt_size ? (on_alt(t, r->rsp) ? SS_ONSTACK : 0) : SS_DISABLE;
    lx_sigcontext_t *m = &f.uc.mc;
    m->r8 = r->r8; m->r9 = r->r9; m->r10 = r->r10; m->r11 = r->r11; m->r12 = r->r12; m->r13 = r->r13;
    m->r14 = r->r14; m->r15 = r->r15; m->rdi = r->rdi; m->rsi = r->rsi; m->rbp = r->rbp; m->rbx = r->rbx;
    m->rdx = r->rdx; m->rax = r->rax; m->rcx = r->rcx; m->rsp = r->rsp; m->rip = r->rip; m->eflags = r->rflags;
    m->cs = (u16)r->cs; m->ss = (u16)r->ss;
    m->err = r->int_no < 32 ? r->err_code : 0; m->trapno = r->int_no < 32 ? r->int_no : 0;
    m->oldmask = old_mask; m->cr2 = k->addr; m->fpstate = fp;
    f.uc.sigmask = old_mask;
    fill_info(f.info, sig, k);
    if (copy_to_user((void *)(uintptr_t)fp, fx, fpn) || copy_to_user((void *)(uintptr_t)fr, &f, sizeof f)) return false;

    r->rsp = fr; r->rip = a->handler;
    r->rdi = (u64)sig; r->rsi = fr + 8 + sizeof(lx_ucontext_t); r->rdx = fr + 8; r->rax = 0;
    r->rflags &= ~(u64)(0x400 | 0x100 | 0x10000);                         /* DF TF RF */
    r->cs = 0x1B; r->ss = 0x23;
    t->restore_mask = false;
    t->sigmask |= a->mask | ((a->flags & SA_NODEFER) ? 0 : BIT(sig));
    t->sigmask &= ~UNBLOCKABLE;
    return true;
}

/* Take the lowest deliverable signal; 0 when none. */
static int take(lx_thread_t *t, lx_kinfo_t *k) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    u64 d = deliverable(t);
    int sig = 0;
    if (d) {
        sig = __builtin_ctzll(d) + 1;
        if (t->pending & BIT(sig)) { t->pending &= ~BIT(sig); *k = t->info[sig]; }
        else { t->proc->pending &= ~BIT(sig); *k = t->proc->info[sig]; }
    }
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return sig;
}

void lx_signal_deliver(registers_t *r) {
    lx_thread_t *t = lx_thread_current();
    if (!t || (r->cs & 3) != 3) return;
    bool from_syscall = r->int_no == 0x81;
    for (;;) {
        lx_kinfo_t k = {0, 0, 0, 0};
        int sig = take(t, &k);
        if (!sig) break;
        lx_sigaction_t *a = &t->proc->sighand->act[sig];
        if (a->handler == SIG_IGN) continue;
        if (sig == 6) lx_crash_note(r, sig, 0);
        if (a->handler == SIG_DFL) {
            if (default_ignores(sig)) continue;
            if (is_stop_or_cont(sig)) {
                if (!s_stop_logged) { s_stop_logged = true; serial_write("[linux] stop/continue signals ignored (no job control yet)\n"); }
                continue;
            }
            die_by(sig);
        }
        if (from_syscall && (i64)r->rax == -LX_ERESTARTSYS) {     /* interrupted call: again, or EINTR */
            if (a->flags & SA_RESTART) { r->rax = t->sys_nr; r->rip -= 2; }
            else r->rax = (u64)-LX_EINTR;
        }
        if (!(a->flags & SA_RESTORER) || !user_ok(a->handler) || !setup_frame(r, t, sig, a, &k)) die_by(LX_SIGSEGV);
        if (a->flags & SA_RESETHAND) a->handler = SIG_DFL;
        return;                                                   /* one frame per return to user */
    }
    if (t->restore_mask) { t->sigmask = t->saved_mask; t->restore_mask = false; }
}

/* A CPU exception in user code: hand it to the program's handler if it has one. */
#ifdef CAREOS_QA_WL
/* QA: a program faulted: where (file+offset), Firefox's own reason if it has one, and the code
 * addresses on the stack, to be looked up on the PC. */
static void qa_where(char *l, u64 va) {
    va = lx_addr(lx_vm_current(), va);
    const lx_region_t *g = lx_vm_region(lx_vm_current(), va);
    const lx_node_t *n = g ? (const lx_node_t *)g->file : 0;
    const char *nm = n && n->name ? n->name : "?", *b = nm;
    for (const char *c = nm; *c; c++) if (*c == '/') b = c + 1;
    ksprintf(l, "%s+%lx", b, n ? g->foff + (va - g->start) : va);
}
bool g_qa_faulted;
static void qa_fault(registers_t *r, int sig, u64 addr) {
    g_qa_faulted = true;
    static u32 shown; if (shown >= 12) return;
    lx_thread_t *t = lx_thread_current(); lx_vm_t *vm = lx_vm_current(); if (!t || !vm) return;
    shown++;
    char l[320], w[160]; qa_where(w, r->rip);
    ksprintf(l, "[fault] %u %s: signal %d at %s, address %lx\n", t->proc->pid, t->comm[0] ? t->comm : "main", sig, w, addr); serial_write(l);
    u8 at[8]; if (sig == 4 && !copy_from_user(at, (const void *)(uintptr_t)r->rip, 8)) { ksprintf(l, "[fault]   code %x %x %x %x %x %x %x %x\n", at[0], at[1], at[2], at[3], at[4], at[5], at[6], at[7]); serial_write(l); }
    for (u32 i = 0; i < vm->mm.n; i++) {
        const lx_node_t *n = (const lx_node_t *)vm->mm.r[i].file;
        if (!n || !n->name || vm->mm.r[i].foff || kstrcmp(n->name, "/usr/lib/firefox-esr/firefox-esr")) continue;
        u64 p = 0;
        if (!copy_from_user(&p, (const void *)(uintptr_t)(vm->mm.r[i].start + 0x8fc40), 8) && p && !copy_from_user(w, (const void *)(uintptr_t)p, 150)) { w[150] = 0; ksprintf(l, "[fault]   reason: %s\n", w); serial_write(l); }
        break;
    }
    u32 k = 0;
    for (u64 sp = r->rsp & ~7ULL; k < 40 && sp < r->rsp + 16384; sp += 8) {
        u64 v; if (copy_from_user(&v, (const void *)(uintptr_t)sp, 8)) break;
        const lx_region_t *g = lx_vm_region(vm, v);
        if (!g || !g->file || !(g->prot & LX_PROT_X)) continue;
        qa_where(w, v); ksprintf(l, "[fault]   %s\n", w); serial_write(l); k++;
    }
}
#endif
bool lx_signal_fault(registers_t *r, int sig, i32 code, u64 addr) {
    lx_thread_t *t = lx_thread_current();
    if (!t) return false;
    if (t->proc->pending & BIT(LX_SIGKILL)) { lx_signal_deliver(r); return true; }     /* ended for its memory (lx_oom), not for a fault */
#ifdef CAREOS_QA_WL
    qa_fault(r, sig, addr);
#endif
    lx_crash_note(r, sig, addr);
    lx_sigaction_t *a = &t->proc->sighand->act[sig];
    if ((t->sigmask & BIT(sig)) || a->handler == SIG_IGN) {     /* forced: blocked/ignored faults kill */
        a->handler = SIG_DFL; t->sigmask &= ~BIT(sig);
    }
    if (a->handler == SIG_DFL) {                                  /* the crash path kills this thread */
        lx_crash_died(t->proc->pid, sig);
        t->exit_word = (u32)sig; t->exit_set = true; lx_group_exit((u32)sig);
        return false;
    }
    lx_kinfo_t k = { code, 0, 0, addr };
    lx_signal_send_thread(t, sig, &k);
    lx_signal_deliver(r);
    return true;
}

/* ── syscalls ─────────────────────────────────────────────────────────────── */
static u32 cur_pid(void) { return (u32)lx_sys_getpid(0, 0, 0, 0, 0, 0); }

i64 lx_sys_rt_sigaction(u64 sig, u64 act, u64 oact, u64 sz, u64 e, u64 f) {
    (void)e; (void)f;
    lx_thread_t *t = lx_thread_current();
    if (!t || !valid_sig(sig) || sz != 8) return -LX_EINVAL;
    if (act && (sig == LX_SIGKILL || sig == LX_SIGSTOP)) return -LX_EINVAL;
    lx_sigaction_t *a = &t->proc->sighand->act[sig], n;
    if (act && copy_from_user(&n, (const void *)(uintptr_t)act, sizeof n)) return -LX_EFAULT;
    if (oact && copy_to_user((void *)(uintptr_t)oact, a, sizeof *a)) return -LX_EFAULT;
    if (act) { n.mask &= ~UNBLOCKABLE; *a = n; }
    return 0;
}

i64 lx_sys_rt_sigprocmask(u64 how, u64 set, u64 oset, u64 sz, u64 e, u64 f) {
    (void)e; (void)f;
    lx_thread_t *t = lx_thread_current();
    if (!t || sz != 8) return -LX_EINVAL;
    u64 n = 0;
    if (set && copy_from_user(&n, (const void *)(uintptr_t)set, 8)) return -LX_EFAULT;
    if (set && how > 2) return -LX_EINVAL;
    if (oset && copy_to_user((void *)(uintptr_t)oset, &t->sigmask, 8)) return -LX_EFAULT;
    if (set) {
        if (how == 0) t->sigmask |= n; else if (how == 1) t->sigmask &= ~n; else t->sigmask = n;
        t->sigmask &= ~UNBLOCKABLE;
    }
    return 0;
}

i64 lx_sys_rt_sigpending(u64 set, u64 sz, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_thread_t *t = lx_thread_current();
    if (!t || sz != 8) return -LX_EINVAL;
    u64 p = (t->pending | t->proc->pending) & t->sigmask;
    return copy_to_user((void *)(uintptr_t)set, &p, 8) ? -LX_EFAULT : 0;
}

i64 lx_sys_rt_sigsuspend(u64 set, u64 sz, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_thread_t *t = lx_thread_current();
    if (!t || sz != 8) return -LX_EINVAL;
    u64 n;
    if (copy_from_user(&n, (const void *)(uintptr_t)set, 8)) return -LX_EFAULT;
    t->saved_mask = t->sigmask; t->restore_mask = true;
    t->sigmask = n & ~UNBLOCKABLE;
    while (!lx_signal_pending_interrupts()) { task_block_timed(timer_ms() + 10); task_yield(); }
    return -LX_EINTR;
}

i64 lx_sys_sigaltstack(u64 ss, u64 oss, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_thread_t *t = lx_thread_current();
    if (!t) return -LX_EINVAL;
    u64 sp = t->frame ? t->frame->rsp : 0;
    if (oss) {
        u64 o[3] = { t->alt_sp, t->alt_size ? (on_alt(t, sp) ? SS_ONSTACK : 0) : SS_DISABLE, t->alt_size };
        if (copy_to_user((void *)(uintptr_t)oss, o, sizeof o)) return -LX_EFAULT;
    }
    if (ss) {
        u64 v[3];
        if (copy_from_user(v, (const void *)(uintptr_t)ss, sizeof v)) return -LX_EFAULT;
        if (on_alt(t, sp)) return -LX_EPERM;
        u32 fl = (u32)v[1] & ~0x80000000u;                 /* SS_AUTODISARM accepted, not honoured */
        if (fl & SS_DISABLE) { t->alt_sp = t->alt_size = 0; t->alt_flags = SS_DISABLE; return 0; }
        if (fl & ~(u32)SS_ONSTACK) return -LX_EINVAL;
        if (v[2] < MINSIGSTKSZ) return -LX_ENOMEM;
        if (v[0] + v[2] < v[0] || !user_ok(v[0]) || v[0] + v[2] > LX_USER_MAX) return -LX_EFAULT;
        t->alt_sp = v[0]; t->alt_size = v[2]; t->alt_flags = 0;
    }
    return 0;
}

/* rt_sigreturn(15): the frame sits right above the stack pointer (the handler's
 * `ret` popped pretcode). */
i64 lx_sys_rt_sigreturn(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    lx_thread_t *t = lx_thread_current();
    registers_t *r = t ? t->frame : 0;
    if (!r) return -LX_EINVAL;
    lx_sigframe_t f;
    if (copy_from_user(&f, (const void *)(uintptr_t)(r->rsp - 8), sizeof f)) die_by(LX_SIGSEGV);
    lx_sigcontext_t *m = &f.uc.mc;
    r->r8 = m->r8; r->r9 = m->r9; r->r10 = m->r10; r->r11 = m->r11; r->r12 = m->r12; r->r13 = m->r13;
    r->r14 = m->r14; r->r15 = m->r15; r->rdi = m->rdi; r->rsi = m->rsi; r->rbp = m->rbp; r->rbx = m->rbx;
    r->rdx = m->rdx; r->rcx = m->rcx; r->rax = m->rax;
    r->rflags = 0x202 | (m->eflags & 0x40DD5ULL);          /* CF PF AF ZF SF TF DF OF AC; IF on, IOPL 0 */
    r->cs = 0x1B; r->ss = 0x23;
    t->sigmask = f.uc.sigmask & ~UNBLOCKABLE;
    if (m->fpstate) {
        u8 fx[FPU_AREA] __attribute__((aligned(64)));
        kmemset(fx, 0, sizeof fx);
        if (copy_from_user(fx, (const void *)(uintptr_t)m->fpstate, 512) == 0) {
            if (!s_mxcsr_mask) s_mxcsr_mask = 0xFFBF;
            *(u32 *)(fx + 24) &= s_mxcsr_mask;              /* reserved MXCSR bits would #GP */
            u64 *head = (u64 *)(fx + 512); u32 *sw = (u32 *)(fx + FP_SW), end = 0;
            bool wide = g_fpu_mask && sw[0] == FP_MAGIC1 && sw[4] == FPU_WIDE &&
                        !copy_from_user(&end, (const void *)(uintptr_t)(m->fpstate + FPU_WIDE), 4) && end == FP_MAGIC2 &&
                        !copy_from_user(fx + 512, (const void *)(uintptr_t)(m->fpstate + 512), FPU_WIDE - 512);
            head[0] = wide ? head[0] & g_fpu_mask : 3;      /* anything else in the header would #GP */
            for (u32 i = 1; i < 8; i++) head[i] = 0;
            fpu_load(fx);
        }
    }
    bool bad = false;
    if (m->rip < LX_USER_MAX) r->rip = m->rip; else { r->rip = 0; bad = true; }
    if (m->rsp < LX_USER_MAX) r->rsp = m->rsp; else { r->rsp = 0; bad = true; }
    if (bad) {                                             /* forced, as for a fault */
        lx_sigaction_t *a = &t->proc->sighand->act[LX_SIGSEGV];
        if ((t->sigmask & BIT(LX_SIGSEGV)) || a->handler == SIG_IGN) { a->handler = SIG_DFL; t->sigmask &= ~BIT(LX_SIGSEGV); }
        lx_kinfo_t k = { SI_KERNEL, 0, 0, 0 };
        lx_signal_send_thread(t, LX_SIGSEGV, &k);
    }
    return (i64)r->rax;
}

static int send_self(int sig, i32 code, bool thread) {
    lx_thread_t *t = lx_thread_current();
    if (sig == 0) return 0;
    if (!valid_sig((u64)sig)) return -LX_EINVAL;
    lx_kinfo_t k = { code, cur_pid(), (u32)lx_sys_getuid(0, 0, 0, 0, 0, 0), 0 };
    if (thread) lx_signal_send_thread(t, sig, &k); else lx_signal_send_proc(t->proc, sig, &k);
    return 0;
}

/* Phase 2, Task 2: one process per run is all there is to signal; Task 3 adds the process table. */
/* kill(0) and kill(-1) mean this process here: there are no process groups yet. */
i64 lx_sys_kill(u64 pid, u64 sig, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    i64 p = (i64)(i32)pid;
    if (p == 0 || p == -1 || p == (i64)cur_pid() || p == -(i64)cur_pid()) return send_self((int)sig, SI_USER, false);
    if (!valid_sig(sig) && sig) return -LX_EINVAL;
    lx_kinfo_t k = { SI_USER, cur_pid(), (u32)lx_sys_getuid(0, 0, 0, 0, 0, 0), 0 };
    u64 fl = lx_irq_save();                        /* find and send as one step: no reap in between */
    lx_proc_t *q = lx_proc_find((u32)(p < 0 ? -p : p));
    i64 rc = !q || q->state != LX_PS_ALIVE ? -LX_ESRCH : !sig ? 0 : lx_signal_send_proc(q, (int)sig, &k);
    lx_irq_restore(fl);
    return rc;
}
static i64 to_thread(u32 tgid, u32 tid, int sig, const lx_kinfo_t *with) {
    if (sig && !valid_sig((u64)sig)) return -LX_EINVAL;
    lx_kinfo_t k = { SI_TKILL, cur_pid(), (u32)lx_sys_getuid(0, 0, 0, 0, 0, 0), 0 };
    if (with) k = *with;
    u64 fl = lx_irq_save();                        /* find and send as one step: no reap in between */
    lx_thread_t *t = (lx_thread_t *)task_slot_lx((int)tid - 1);
    i64 rc = 0;
    if (!t || task_slot_dead((int)tid - 1) || (tgid && t->proc->pid != tgid)) rc = -LX_ESRCH;
    else if (sig) lx_signal_send_thread(t, sig, &k);
    lx_irq_restore(fl);
    return rc;
}
i64 lx_sys_tkill(u64 tid, u64 sig, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if ((i32)tid <= 0) return -LX_EINVAL;
    return to_thread(0, (u32)tid, (int)sig, 0);
}
i64 lx_sys_tgkill(u64 tgid, u64 tid, u64 sig, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    if ((i32)tgid <= 0 || (i32)tid <= 0) return -LX_EINVAL;
    return to_thread((u32)tgid, (u32)tid, (int)sig, 0);
}
/* The same with what is to come along: a crash handler sends itself the signal again this way, to die of it. */
static i64 brought(u64 pid, u64 info, lx_kinfo_t *k) {
    u8 b[32];
    if (copy_from_user(b, (const void *)(uintptr_t)info, sizeof b)) return -LX_EFAULT;
    k->code = *(i32 *)(b + 8); k->pid = *(u32 *)(b + 16); k->uid = *(u32 *)(b + 20); k->addr = *(u64 *)(b + 16);
    return (k->code >= 0 || k->code == SI_TKILL) && (u32)pid != cur_pid() ? -LX_EPERM : 0;       /* nobody poses as the kernel towards another */
}
i64 lx_sys_rt_tgsigqueueinfo(u64 tgid, u64 tid, u64 sig, u64 info, u64 e, u64 f) {
    (void)e; (void)f;
    lx_kinfo_t k; i64 rc = brought(tgid, info, &k); if (rc) return rc;
    if ((i32)tgid <= 0 || (i32)tid <= 0) return -LX_EINVAL;
    return to_thread((u32)tgid, (u32)tid, (int)sig, &k);
}
i64 lx_sys_rt_sigqueueinfo(u64 pid, u64 sig, u64 info, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_kinfo_t k; i64 rc = brought(pid, info, &k); if (rc) return rc;
    if (sig && !valid_sig(sig)) return -LX_EINVAL;
    u64 fl = lx_irq_save();
    lx_proc_t *q = lx_proc_find((u32)pid);
    rc = !q || q->state != LX_PS_ALIVE ? -LX_ESRCH : !sig ? 0 : lx_signal_send_proc(q, (int)sig, &k);
    lx_irq_restore(fl);
    return rc;
}
