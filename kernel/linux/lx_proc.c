/* CareOS kernel/linux/lx_proc.c -- Linux processes: the process table, fork
 * and clone, execve, wait4/waitid, zombies, and the console a run's
 * processes share for stdio.
 *
 * A process's pid is the CareOS task id of its first thread. When its last
 * thread dies (noticed by lx_reap_dead, which runs from waiters and from
 * linux_run), it becomes a zombie holding its wait status until the parent
 * collects it; orphans are dropped at once. Every process belongs to a session,
 * the run (lx_run.c) that its first ancestor was started by. */
#ifdef CAREOS_QA_WL
#define LOG_MAX (1u << 20)              /* of what a program says that nobody collects */
#else
#define LOG_MAX (1u << 16)
#endif
#include "pure.h"
#include "fpu.h"
#include "lx.h"
#include "lx_sock.h"
#include "cred.h"
#include "native.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);
void syscall_ui_cleanup(int tid);

#define CLONE_VM             0x00000100u
#define CLONE_FS             0x00000200u
#define CLONE_FILES          0x00000400u
#define CLONE_SIGHAND        0x00000800u
#define CLONE_VFORK          0x00004000u
#define CLONE_THREAD         0x00010000u
#define CLONE_SETTLS         0x00080000u
#define CLONE_PARENT_SETTID  0x00100000u
#define CLONE_CHILD_CLEARTID 0x00200000u
#define CLONE_CHILD_SETTID   0x01000000u
#define WNOHANG 1
#define WNOWAIT 0x01000000u
#define LX_SIGCHLD 17
#define CLD_EXITED 1
#define CLD_KILLED 2

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)

/* ── console ──────────────────────────────────────────────────────────────── */
lx_console_t *lx_console_new(const char *in, u32 cap) {
    u32 n = in ? (u32)kstrlen(in) : 0;
    lx_console_t *c = (lx_console_t *)kmalloc(sizeof *c + n + 1 + cap);
    if (!c) return 0;
    kmemset(c, 0, sizeof *c);
    char *own = (char *)(c + 1);
    if (n) kmemcpy(own, in, n);
    own[n] = 0;
    c->refs = 1; c->in = own; c->in_len = n;
    if (cap) { c->out = own + n + 1; c->out[0] = 0; c->cap = cap; }
    return c;
}
void lx_console_put(lx_console_t *c) {
    if (!c) return;
    u64 f; IRQ_OFF(f);
    u32 left = --c->refs;
    IRQ_ON(f);
    if (!left) kfree(c);
}
/* A terminal shows it: wait for it to take what is there, but not for ever. */
static void con_room(lx_console_t *c, u32 n) {
    for (u32 t0 = timer_ms(); c->live && c->len + n + 1 > c->cap && timer_ms() - t0 < 2000 && !lx_signal_pending_interrupts();) task_sleep_until(timer_ms() + 8);
}
/* What was typed, up to the end of a line. */
static i64 con_typed(lx_console_t *c, char *to, u32 n) {
    for (;;) {
        u64 f; IRQ_OFF(f);
        u32 k = 0;
        while (k < c->nline && k < n && (!k || c->line[k - 1] != '\n')) k++;
        if (k) { kmemcpy(to, c->line, k); c->nline -= k; kmemmove(c->line, c->line + k, c->nline); }
        bool end = c->eof || !c->live;
        IRQ_ON(f);
        if (k || end || !n) return k;
        if (lx_signal_pending_interrupts()) return -LX_ERESTARTSYS;
        task_sleep_until(timer_ms() + 12);
    }
}
i64 lx_console_write(lx_console_t *c, u64 ubuf, u64 n) {
    char tmp[257];
    u64 done = 0;
    while (done < n) {
        u32 k = n - done > 256 ? 256 : (u32)(n - done);
        if (copy_from_user(tmp, (const void *)(uintptr_t)(ubuf + done), k)) return done ? (i64)done : -LX_EFAULT;
        lx_crash_output(tmp, k);
        if (!c) { done += k; continue; }
        con_room(c, k);
        u64 f; IRQ_OFF(f);
        for (u32 i = 0; i < k && c->out && c->len + 1 < c->cap; i++) c->out[c->len++] = tmp[i];
        if (c->out && c->cap) c->out[c->len] = 0;
        IRQ_ON(f);
        if (c->log && c->logged < LOG_MAX) { tmp[k] = 0; c->logged += k; serial_write("[linux-out] "); serial_write(tmp); if (tmp[k - 1] != '\n') serial_write("\n"); }
        done += k;
    }
    return (i64)n;                                   /* past the buffer's end output is dropped */
}
i64 lx_console_read(lx_console_t *c, u64 ubuf, u64 n) {
    if (!c) return 0;
    if (c->live) { char t[256]; i64 r = con_typed(c, t, n < sizeof t ? (u32)n : (u32)sizeof t); return r > 0 && copy_to_user((void *)(uintptr_t)ubuf, t, (u64)r) ? -LX_EFAULT : r; }
    u64 f; IRQ_OFF(f);
    u32 left = c->in_len - c->in_off, k = n < left ? (u32)n : left;
    u32 at = c->in_off; c->in_off += k;
    IRQ_ON(f);
    if (k && copy_to_user((void *)(uintptr_t)ubuf, c->in + at, k)) return -LX_EFAULT;
    return k;
}
/* /dev/tty: the same console, from kernel buffers. */
i64 lx_console_kwrite(lx_console_t *c, const void *kbuf, u64 n) {
    if (!c) return (i64)n;
    const char *s = (const char *)kbuf;
    u64 f; IRQ_OFF(f);
    for (u64 i = 0; i < n && c->out && c->len + 1 < c->cap; i++) c->out[c->len++] = s[i];
    if (c->out && c->cap) c->out[c->len] = 0;
    IRQ_ON(f);
    return (i64)n;
}
i64 lx_console_kread(lx_console_t *c, void *kbuf, u64 n) {
    if (!c) return 0;
    if (c->live) return con_typed(c, (char *)kbuf, (u32)(n < 4096 ? n : 4096));
    u64 f; IRQ_OFF(f);
    u32 left = c->in_len - c->in_off, k = n < left ? (u32)n : left;
    kmemcpy(kbuf, c->in + c->in_off, k); c->in_off += k;
    IRQ_ON(f);
    return k;
}

/* ── process table ────────────────────────────────────────────────────────── */
#define LX_PROC_MAX 512
static lx_proc_t *s_tab[LX_PROC_MAX];

void lx_proc_register(lx_proc_t *p) {
    if (!p->pgid) p->pgid = p->sid = p->pid;                /* the first of a run */
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; i < LX_PROC_MAX; i++) if (!s_tab[i]) { s_tab[i] = p; p->refs++; break; }
    if (p->pid) task_slot_hold(p->pid - 1, true);          /* released when the process is freed */
    IRQ_ON(f);
}
static lx_proc_t *find_pid(u32 pid) {
    for (u32 i = 0; i < LX_PROC_MAX; i++) if (s_tab[i] && s_tab[i]->pid == pid) return s_tab[i];
    return 0;
}
u32 lx_signal_group(u32 pgid, int sig) {
    u32 n = 0; lx_kinfo_t k = { 0x80, 0, 0, 0 };           /* SI_KERNEL */
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; pgid && i < LX_PROC_MAX; i++) if (s_tab[i] && s_tab[i]->pgid == pgid && s_tab[i]->state == LX_PS_ALIVE) { n++; if (sig) lx_signal_send_proc(s_tab[i], sig, &k); }
    IRQ_ON(f);
    return n;
}
bool lx_group_there(u32 pgid) { return lx_signal_group(pgid, 0) != 0; }
/* Drop p from the table; the caller has interrupts off and puts the ref after. */
static void unlist(lx_proc_t *p) {
    for (u32 i = 0; i < LX_PROC_MAX; i++) if (s_tab[i] == p) { s_tab[i] = 0; return; }
}

static u32 word_of(lx_thread_t *t) {
    if (t->proc->group_set) return t->proc->group_word;
    return t->exit_set ? t->exit_word : 9u /* SIGKILL */;
}

lx_proc_t *lx_proc_get(u32 pid) {
    u64 f; IRQ_OFF(f);
    lx_proc_t *p = find_pid(pid);
    if (p && p->state == LX_PS_ZOMBIE) p = 0;
    if (p) p->refs++;
    IRQ_ON(f);
    return p;
}
u32 lx_proc_pids(u32 *out, u32 max) {
    u32 n = 0;
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; i < LX_PROC_MAX && n < max; i++)
        if (s_tab[i] && s_tab[i]->state != LX_PS_ZOMBIE) out[n++] = s_tab[i]->pid;
    IRQ_ON(f);
    for (u32 i = 1; i < n; i++) for (u32 j = i; j > 0 && out[j - 1] > out[j]; j--) { u32 t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}
void lx_proc_set_cmdline(lx_proc_t *p, const char *const *argv) {
    u32 n = 0;
    for (u32 i = 0; argv && argv[i]; i++) {
        u32 l = (u32)kstrlen(argv[i]) + 1;
        if (n + l > sizeof p->cmdline) break;
        kmemcpy(p->cmdline + n, argv[i], l);
        n += l;
    }
    p->cmdlen = (u16)n;
}

lx_proc_t *lx_proc_find(u32 pid) {
    u64 f; IRQ_OFF(f);
    lx_proc_t *p = find_pid(pid);
    IRQ_ON(f);
    return p;
}

/* A page is needed and there is none: the process whose end gives back the most
 * is killed, but a program's first process only when its helpers are small (of
 * Firefox a tab goes, not the browser). True: something is ending, the caller
 * waited a little and may try again. False: the caller is the one to go. */
static u32 s_ooms; static volatile u32 s_giving;           /* address spaces being given back at this moment (lx_reap_dead) */
u32 lx_oom_count(void);                                   /* lx_dl.h: the desktop tells */
u32 lx_oom_count(void) { return s_ooms; }
static bool ending(lx_proc_t *p) { return p->group_set || (p->pending & (1ULL << (LX_SIGKILL - 1))); }
bool lx_oom(void) {
    static u32 s_since, s_victim;
    lx_thread_t *t = lx_thread_current();
    if (!t || t->doomed || ending(t->proc)) return false;
    u64 f; IRQ_OFF(f);
    if (s_giving) { IRQ_ON(f); task_block_timed(timer_ms() + 5); task_yield(); return true; }     /* it has ended, its memory is on its way */
    lx_proc_t *v = s_victim ? find_pid(s_victim) : 0;
    if (!v || v->state != LX_PS_ALIVE || !ending(v) || timer_ms() - s_since > 3000) {   /* else the last one is still going */
        lx_proc_t *root = 0; u32 most = 0, rmost = 0; v = 0;
        for (u32 i = 0; i < LX_PROC_MAX; i++) {
            lx_proc_t *p = s_tab[i];
            if (!p || p->state != LX_PS_ALIVE || !p->vm || ending(p)) continue;
            u32 n = lx_vm_own(p->vm);
            if (p->root) { if (n > rmost) { rmost = n; root = p; } }
            else if (n > most) { most = n; v = p; }
        }
        if (most < 4096 && rmost > most) v = root;       /* helpers under 16 MB: ending them helps nobody */
        if (v) {
            lx_kinfo_t k = { 0x80, 0, 0, 0 };            /* SI_KERNEL */
            lx_signal_send_proc(v, LX_SIGKILL, &k);
            s_victim = v->pid; s_since = timer_ms(); s_ooms++;
            lx_crash_oom(v, (v == root ? rmost : most) / 256);
            char l[120]; ksprintf(l, "[linux] out of memory: %u (%u MB, %s) ended\n", v->pid, (v == root ? rmost : most) / 256, v->root ? "a program" : "a helper"); serial_write(l);
        }
    }
    bool wait = v && v != t->proc;
    IRQ_ON(f);
    if (wait) { task_block_timed(timer_ms() + 5); task_yield(); }
    return wait;
}

/* A thread in user mode (or not yet into its syscall) holds nothing in the
 * kernel and ends at once. One inside a syscall or a page fault may hold references, buffers
 * or half-built objects: it is marked, woken, and its wait returns as for a
 * signal (lx_signal_pending_interrupts); lx_syscall_handler ends it after the
 * call unwound. Callers run with interrupts off or accept a stale decision. */
void lx_thread_kill(int slot) {
    u64 f; IRQ_OFF(f);
    lx_thread_t *t = (lx_thread_t *)task_slot_lx(slot);
    if (!task_slot_dead(slot)) {
        if (t && (t->frame || t->faults || task_held(task_get((u32)slot + 1)))) { t->doomed = 1; task_wake(slot); }
        else task_kill(slot);
    }
    IRQ_ON(f);
}
/* It does not come out of the kernel: ended there, unless it has a disk in its hands (then it is only told). */
static void end_hard(int slot) { if (task_held(task_get((u32)slot + 1))) lx_thread_kill(slot); else task_kill(slot); }
__attribute__((noreturn)) void lx_doomed_exit(void) {
    lx_thread_t *t = lx_thread_current();
    t->frame = 0;
    task_exit_with_status(128 + 9);                 /* word_of: the group's word, else SIGKILL */
    for (;;) {}
}

/* Every other thread of the caller's process ends (it never runs user code
 * again). With wait, return only once they are all gone: execve is about to
 * free the address space they run in. */
static void kill_siblings(bool wait) {
    lx_proc_t *p = lx_proc_current();
    int self = task_current_idx();
    u32 start = timer_ms();
    for (;;) {
        bool alive = false;
        u64 f; IRQ_OFF(f);
        for (int i = 1; i < task_slots(); i++) {
            lx_thread_t *t = (lx_thread_t *)task_slot_lx(i);
            if (!t || t->proc != p || i == self || task_slot_dead(i)) continue;
            if (timer_ms() - start > 2000) end_hard(i);    /* stuck in the kernel: last resort */
            else lx_thread_kill(i);
            alive = !task_slot_dead(i) || alive;
        }
        IRQ_ON(f);
        if (!wait || !alive) return;
        task_block_timed(timer_ms() + 5); task_yield();
    }
}
void lx_group_exit(u32 word) {
    lx_proc_t *p = lx_proc_current();
    if (!p) return;
    if (!p->group_set) { p->group_set = true; p->group_word = word; }
    kill_siblings(false);
}

void lx_robust_exit(lx_thread_t *t, u32 tid);
__attribute__((noreturn)) void lx_thread_exit(u32 code) {
    lx_thread_t *t = lx_thread_current();
    u32 tid = task_current()->id;
    lx_robust_exit(t, tid);
    if (t->clear_child_tid) {                            /* pthread_join waits on this word */
        u32 z = 0;
        if (!copy_to_user((void *)(uintptr_t)t->clear_child_tid, &z, 4)) lx_futex_wake(t->proc->vm, t->clear_child_tid, 1);
    }
    t->exit_word = (code & 0xFF) << 8; t->exit_set = true;
    task_exit_with_status((int)(code & 0xFF));
}

/* p's last thread is gone: it becomes a zombie, children become orphans. */
static void proc_exit(lx_proc_t *p, u32 word, lx_proc_t **drop, u32 *ndrop) {
    p->state = LX_PS_ZOMBIE; p->status = word; p->vfork_done = true;
    lx_fd_free(p);                                    /* pipe ends close now: readers see EOF */
    if (p->sid == p->pid) lx_pty_session_over(p->sid);
    for (u32 i = 0; i < LX_PROC_MAX; i++) {
        lx_proc_t *q = s_tab[i];
        if (!q || q->ppid != p->pid || q == p) continue;
        q->ppid = 0;
        if (q->state == LX_PS_ZOMBIE && !q->root) { s_tab[i] = 0; drop[(*ndrop)++] = q; }
    }
    lx_proc_t *parent = p->ppid ? find_pid(p->ppid) : 0;
    if (parent && parent->state == LX_PS_ALIVE) {
        lx_kinfo_t k = { (word & 0x7f) ? CLD_KILLED : CLD_EXITED, p->pid, 0, 0 };
        lx_signal_send_proc(parent, LX_SIGCHLD, &k);
    } else if (!p->root) {
        unlist(p); drop[(*ndrop)++] = p;                /* nobody will wait for it */
    }
}

void lx_reap_dead(void) {
    lx_proc_t *drop[LX_PROC_MAX];                       /* on the stack: two tasks may reap at once */
    lx_vm_t *room[32]; u32 nroom = 0;                   /* memory goes back now, not when a parent waits */
    u32 ndrop = 0;
    u64 f; IRQ_OFF(f);
    int self = task_current_idx();
    for (int i = 1; i < task_slots(); i++) {
        lx_thread_t *t = (lx_thread_t *)task_slot_lx(i);
        if (!t || i == self || !task_slot_dead(i)) continue;
        lx_proc_t *p = t->proc;
        if (p->nthreads && --p->nthreads == 0 && p->state == LX_PS_ALIVE) {
            proc_exit(p, word_of(t), drop, &ndrop);
            if (nroom < 32 && p->vm) { room[nroom++] = p->vm; p->vm = 0; s_giving++; }
        }
        syscall_ui_cleanup(i);
        lx_futex_forget(i);
        task_reap(i);                                   /* frees the thread, puts the process */
    }
    IRQ_ON(f);
    for (u32 i = 0; i < nroom; i++) { lx_vm_put(room[i]); __asm__ volatile ("lock decl %0" : "+m"(s_giving)); }
    for (u32 i = 0; i < ndrop; i++) lx_proc_put(drop[i]);
}

bool lx_procs_left(void) {
    bool any = false;
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; i < LX_PROC_MAX && !any; i++) any = s_tab[i] != 0;
    for (int i = 1; i < task_slots() && !any; i++) any = task_slot_lx(i) != 0;
    IRQ_ON(f);
    return any;
}
u32 lx_alarms_tick(u32 until) {
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; i < LX_PROC_MAX; i++) if (s_tab[i]) until = lx_alarm_tick(s_tab[i], until);
    IRQ_ON(f);
    return until;
}
bool lx_node_shared_rw(lx_node_t *n) {
    for (u32 i = 0; i < LX_PROC_MAX; i++) {
        lx_vm_t *vm = s_tab[i] ? s_tab[i]->vm : 0;
        for (u32 k = 0; vm && k < vm->mm.n; k++)
            if (vm->mm.r[k].file == n && (vm->mm.r[k].flags & 1u) && (vm->mm.r[k].flags & LX_REGION_MAYWRITE)) return true;
    }
    return false;
}

/* End of a run: nothing may outlive the caller's buffers. */
bool lx_run_left(u32 session, lx_proc_t **shows) {
    bool any = false;
    *shows = 0;
    u64 f; IRQ_OFF(f);
    for (u32 i = 0; i < LX_PROC_MAX; i++) {
        lx_proc_t *p = s_tab[i];
        if (!p || p->session != session || !p->apart || p->state == LX_PS_ZOMBIE) continue;
        any = true;
        if (p->shows && !*shows) { p->refs++; *shows = p; }
    }
    IRQ_ON(f);
    return any;
}
static void run_end(u32 session, bool all) {
    u32 start = timer_ms();
    for (;;) {
        bool alive = false, busy = false;                   /* busy: at the disk, however slow that is */
        for (int i = 1; i < task_slots(); i++) {
            u64 f; IRQ_OFF(f);                              /* another task may reap this one */
            lx_thread_t *t = (lx_thread_t *)task_slot_lx(i);
            if (t && t->proc->session == session && (all || !t->proc->apart) && i != task_current_idx() && !task_slot_dead(i)) {
                if (timer_ms() - start > 1000) end_hard(i); else lx_thread_kill(i);   /* hard: last resort */
                alive = true; busy |= task_held(task_get((u32)i + 1));
            }
            IRQ_ON(f);
        }
        lx_reap_dead();
        if (!alive || (!busy && timer_ms() - start > 2000)) break;
        if (timer_ms() - start < 20) task_yield(); else task_sleep_until(timer_ms() + 2);
    }
    lx_reap_dead();
    u64 f; IRQ_OFF(f);
    lx_proc_t *drop[LX_PROC_MAX];                       /* on the stack: two runs may end at once */
    u32 n = 0;
    for (u32 i = 0; i < LX_PROC_MAX; i++) if (s_tab[i] && s_tab[i]->session == session && (all || !s_tab[i]->apart)) { drop[n++] = s_tab[i]; s_tab[i] = 0; }
    IRQ_ON(f);
    for (u32 i = 0; i < n; i++) lx_proc_put(drop[i]);
    if (!lx_procs_left()) lx_sock_purge();
}
void lx_run_end(u32 session) { run_end(session, true); }
void lx_run_shed(u32 session) { run_end(session, false); }

/* ── fork / clone ─────────────────────────────────────────────────────────── */
static lx_proc_t *proc_copy(lx_proc_t *p) {
    lx_proc_t *c = lx_proc_new();
    if (!c) return 0;
    kmemcpy(c->exe, p->exe, sizeof c->exe);
    kmemcpy(c->cwd, p->cwd, sizeof c->cwd);
    c->cwd_dev = p->cwd_dev; c->cwd_ino = p->cwd_ino;
    c->umask = p->umask;
    kmemcpy(c->cmdline, p->cmdline, sizeof c->cmdline); c->cmdlen = p->cmdlen;
    if (lx_fd_copy(c, p)) { lx_proc_put(c); return 0; }
    kmemcpy(c->sighand->act, p->sighand->act, sizeof c->sighand->act);
    c->con = p->con; if (c->con) c->con->refs++;
    c->ppid = p->pid; c->pgid = p->pgid; c->sid = p->sid; c->nthreads = 1; c->session = p->session; c->apart = p->apart;
    return c;
}

int lx_clone(registers_t *r, u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls) {
    lx_thread_t *th = lx_thread_current();
    lx_proc_t *p = th->proc;
    if (newsp >= LX_USER_MAX) return -LX_EINVAL;
    if (!task_slots_spare(16)) lx_reap_dead();                  /* threads that ended hold their places until somebody looks */
    /* Linux's arch_prctl rule: the switch-time wrmsr would #GP in ring 0 on a non-canonical base. */
    if ((flags & CLONE_SETTLS) && tls >= LX_USER_MAX) return -LX_EPERM;
    if (flags & CLONE_THREAD) {                                 /* a thread: everything shared */
        const u64 need = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD;
        if ((flags & need) != need || !newsp) return -LX_EINVAL;
        lx_thread_t *ct = (lx_thread_t *)kmalloc(sizeof *ct);
        if (!ct) return -LX_ENOMEM;
        kmemset(ct, 0, sizeof *ct);
        ct->proc = p; ct->sigmask = th->sigmask;
        registers_t frame = *r;
        frame.rax = 0; frame.rsp = newsp;
        u64 fs = (flags & CLONE_SETTLS) ? tls : task_fs_base();
        cred_t *pc = cred_of_current();
        u64 f; IRQ_OFF(f);
        p->refs++; p->nthreads++;
        int tid = task_create_frame(task_current()->name, p->vm->dir, task_current_session(), &frame, fs, ct);
        if (tid < 0) { p->refs--; p->nthreads--; IRQ_ON(f); kfree(ct); return -LX_EAGAIN; }
        u32 ttid = (u32)tid + 1;
        if (pc) cred_init_task(tid, pc->uid, pc->gid);
        if (flags & CLONE_CHILD_CLEARTID) ct->clear_child_tid = ctid;
        if (flags & CLONE_PARENT_SETTID) copy_to_user((void *)(uintptr_t)ptid, &ttid, 4);      /* may wait for a page: the thread is whole */
        if (flags & CLONE_CHILD_SETTID) copy_to_user((void *)(uintptr_t)ctid, &ttid, 4);
        IRQ_ON(f);
        return (int)ttid;
    }
    if ((flags & CLONE_VM) && !(flags & CLONE_VFORK)) return -LX_EINVAL;

    lx_vm_t *vm = lx_vm_fork(p->vm);
    if (!vm) return -LX_ENOMEM;
    lx_proc_t *cp = proc_copy(p);
    lx_thread_t *ct = (lx_thread_t *)kmalloc(sizeof *ct);
    if (!cp || !ct) { if (ct) kfree(ct); lx_proc_put(cp); lx_vm_put(vm); return -LX_ENOMEM; }
    cp->vm = vm;
    kmemset(ct, 0, sizeof *ct);
    ct->proc = cp; ct->sigmask = th->sigmask;
    ct->alt_sp = th->alt_sp; ct->alt_size = th->alt_size; ct->alt_flags = th->alt_flags;

    registers_t frame = *r;
    frame.rax = 0;
    if (newsp) frame.rsp = newsp;
    u64 fs = (flags & CLONE_SETTLS) ? tls : task_fs_base();
    cred_t *pc = cred_of_current();

    u32 pid = 0;
    if (flags & CLONE_CHILD_SETTID) lx_vm_copy_out(vm, ctid, &pid, 4);          /* its page comes in now: below nothing may wait */
    lx_vm_get(vm); cp->refs++;                                  /* the child may be gone before we are done here */
    u64 f; IRQ_OFF(f);                                          /* not runnable until set up */
    int tid = task_create_frame(task_current()->name, vm->dir, task_current_session(), &frame, fs, ct);
    if (tid < 0) { IRQ_ON(f); kfree(ct); lx_vm_put(vm); lx_proc_put(cp); lx_proc_put(cp); return -LX_EAGAIN; }
    pid = (u32)tid + 1;
    cp->pid = pid;
    lx_proc_register(cp);
    if (pc) cred_init_task(tid, pc->uid, pc->gid);
    if (flags & CLONE_CHILD_CLEARTID) ct->clear_child_tid = ctid;
    if (flags & CLONE_CHILD_SETTID) lx_vm_copy_out(vm, ctid, &pid, 4);
    IRQ_ON(f);
    lx_vm_put(vm);
    if (flags & CLONE_PARENT_SETTID) copy_to_user((void *)(uintptr_t)ptid, &pid, 4);
    if (flags & CLONE_VFORK) {                                   /* fork semantics; wait for exec or exit */
        while (!cp->vfork_done) { lx_reap_dead(); task_block_timed(timer_ms() + 2); task_yield(); }
    }
    lx_proc_put(cp);
    return (int)pid;
}

i64 lx_sys_clone(u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls, u64 f) {
    (void)f;
    return lx_clone(lx_thread_current()->frame, flags, newsp, ptid, ctid, tls);
}
i64 lx_sys_fork(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return lx_clone(lx_thread_current()->frame, LX_SIGCHLD, 0, 0, 0, 0);
}
i64 lx_sys_vfork(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return lx_clone(lx_thread_current()->frame, CLONE_VFORK | LX_SIGCHLD, 0, 0, 0, 0);
}

/* ── wait ─────────────────────────────────────────────────────────────────── */
/* pid > 0: that child; -1: any; 0: of the caller's group; < -1: of that group. */
static i64 wait_common(i64 pid, u32 options, u32 *status, u32 *who) {      /* WNOWAIT: it can be waited for again */
    lx_proc_t *self = lx_proc_current();
    for (;;) {
        lx_reap_dead();
        bool any = false; lx_proc_t *z = 0;
        u64 f; IRQ_OFF(f);
        for (u32 i = 0; i < LX_PROC_MAX && !z; i++) {
            lx_proc_t *q = s_tab[i];
            if (!q || q->ppid != self->pid || (pid > 0 && q->pid != (u32)pid) || (!pid && q->pgid != self->pgid) || (pid < -1 && q->pgid != (u32)-pid)) continue;
            any = true;
            if (q->state != LX_PS_ZOMBIE) continue;
            if (options & WNOWAIT) { *status = q->status; *who = q->pid; IRQ_ON(f); return (i64)*who; }
            z = q; s_tab[i] = 0;
        }
        IRQ_ON(f);
        if (z) { *status = z->status; *who = z->pid; lx_proc_put(z); return (i64)*who; }
        if (!any) return -LX_ECHILD;
        if (options & WNOHANG) return 0;
        if (lx_signal_pending_interrupts()) return -LX_ERESTARTSYS;
        task_block_timed(timer_ms() + 2);
        task_yield();
    }
}

i64 lx_sys_wait4(u64 pid, u64 ustatus, u64 options, u64 rusage, u64 e, u64 f) {
    (void)e; (void)f;
    if (options & WNOWAIT) return -LX_EINVAL;
    u32 st = 0, who = 0;
    i64 rc = wait_common((i64)(i32)pid, (u32)options, &st, &who);
    if (rc <= 0) return rc;
    if (ustatus && copy_to_user((void *)(uintptr_t)ustatus, &st, 4)) return -LX_EFAULT;
    if (rusage) { u8 z[144] = {0}; if (copy_to_user((void *)(uintptr_t)rusage, z, sizeof z)) return -LX_EFAULT; }
    return rc;
}

/* waitid(idtype, id, infop, options): P_ALL 0, P_PID 1, P_PGID 2; WEXITED required. */
i64 lx_sys_waitid(u64 idtype, u64 id, u64 infop, u64 options, u64 rusage, u64 f) {
    (void)rusage; (void)f;
    if (!(options & 4) || idtype > 2) return -LX_EINVAL;
    i64 pid = idtype == 1 ? (i64)(u32)id : idtype == 2 ? -(i64)(u32)id : -1;
    u32 st = 0, who = 0;
    i64 rc = wait_common(pid, (u32)options, &st, &who);
    if (rc < 0) return rc;
    if (infop) {
        u8 si[128] = {0};
        if (rc > 0) {
            *(i32 *)(si + 0) = LX_SIGCHLD;
            *(i32 *)(si + 8) = (st & 0x7f) ? CLD_KILLED : CLD_EXITED;
            *(u32 *)(si + 16) = who;
            *(i32 *)(si + 24) = (st & 0x7f) ? (i32)(st & 0x7f) : (i32)((st >> 8) & 0xff);
        }
        if (copy_to_user((void *)(uintptr_t)infop, si, sizeof si)) return -LX_EFAULT;
    }
    return 0;
}

/* ── execve ───────────────────────────────────────────────────────────────── */
#define EXEC_MAX (2u << 20)       /* strings and pointers together, as on Linux (a quarter of the stack) */

typedef struct { char *p; u32 used, cap; } exec_buf_t;
static int buf_room(exec_buf_t *b, u32 more) {
    if (b->used + more <= b->cap) return 0;
    u32 cap = b->cap ? b->cap : 4096;
    while (cap < b->used + more) cap *= 2;
    char *p = (char *)kmalloc(cap);
    if (!p) return -LX_ENOMEM;
    if (b->p) { kmemcpy(p, b->p, b->used); kfree(b->p); }
    b->p = p; b->cap = cap;
    return 0;
}

/* Copy a user string vector into pool; at gets, for each string, where in pool it is (which still moves). */
static int copy_vec(u64 uvec, exec_buf_t *pool, exec_buf_t *at, u32 *total) {
    for (u32 n = 0; uvec; n++) {
        u64 up, off = pool->used; int rc;
        if (copy_from_user(&up, (const void *)(uintptr_t)(uvec + n * 8ull), 8)) return -LX_EFAULT;
        if (!up) break;
        if ((*total += 8) > EXEC_MAX) return -LX_E2BIG_;
        if ((rc = buf_room(at, 8))) return rc;
        *(u64 *)(at->p + at->used) = off; at->used += 8;
        for (char c = 1; c; up++) {
            if (++*total > EXEC_MAX) return -LX_E2BIG_;
            if ((rc = buf_room(pool, 1))) return rc;
            if (copy_from_user(&c, (const void *)(uintptr_t)up, 1)) return -LX_EFAULT;
            pool->p[pool->used++] = c;
        }
    }
    return 0;
}
/* Now that pool stays: pointers in place of offsets, a 0 at the end, room for `more` behind it. */
static const char **vec_done(exec_buf_t *at, const exec_buf_t *pool, u32 more) {
    if (buf_room(at, (more + 1) * 8)) return 0;
    u64 *v = (u64 *)at->p; u32 n = at->used / 8;
    for (u32 i = 0; i < n; i++) v[i] += (u64)(uintptr_t)pool->p;
    v[n] = 0;
    return (const char **)at->p;
}

i64 lx_sys_execve(u64 upath, u64 uargv, u64 uenvp, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_thread_t *th = lx_thread_current();
    lx_proc_t *p = th->proc;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *node;
    int rc = lx_exec_lookup(upath, abs, &node);
    if (rc) { kfree(abs); return rc; }
    exec_buf_t pool = { 0 }, avb = { 0 }, evb = { 0 }; const char **av = 0, **ev = 0; u32 total = 0;
    rc = copy_vec(uargv, &pool, &avb, &total);
    if (!rc) rc = copy_vec(uenvp, &pool, &evb, &total);
    if (!rc && (!(av = vec_done(&avb, &pool, LX_SCRIPT_MORE)) || !(ev = vec_done(&evb, &pool, 0)))) rc = -LX_ENOMEM;
    lx_vm_t *vm = 0; u64 entry = 0, rsp = 0;
    cred_t *c = cred_of_current(); char *keep = 0;
    if (!rc) rc = lx_script(c, &node, abs, av, &keep);
    if (!rc) rc = lx_image_build(node, abs, av, ev, c ? c->uid : user_current_uid(), &vm, &entry, &rsp);
    char cmd[sizeof p->cmdline]; u16 cmdn = 0;           /* argv for /proc/<pid>/cmdline, kept past the pool */
    for (u32 i = 0; !rc && av[i]; i++) {
        u32 l = (u32)kstrlen(av[i]) + 1;
        if (cmdn + l > sizeof cmd) break;
        kmemcpy(cmd + cmdn, av[i], l); cmdn = (u16)(cmdn + l);
    }
    if (pool.p) kfree(pool.p);
    if (keep) kfree(keep);
    if (avb.p) kfree(avb.p);
    if (evb.p) kfree(evb.p);
    lx_node_put(node);
    if (rc) { kfree(abs); return (rc <= LX_E_NOTELF && rc >= LX_E_BAD) ? -LX_ENOEXEC : rc; }

    kill_siblings(true);                          /* the point of no return */
    { u8 clean[FPU_AREA] __attribute__((aligned(64))); fpu_fresh(clean); fpu_load(clean); }
    lx_vm_t *old = p->vm;
    p->vm = vm;
    task_set_cr3((u64)vm->dir);
    lx_vm_put(old);
    kstrncpy(p->exe, abs, sizeof p->exe - 1);
    kfree(abs);
    kmemcpy(p->cmdline, cmd, cmdn); p->cmdlen = cmdn;
    for (int s = 1; s <= LX_NSIG; s++)            /* handled signals go back to default */
        if (p->sighand->act[s].handler > 1) { kmemset(&p->sighand->act[s], 0, sizeof p->sighand->act[s]); }
    lx_fd_close_on_exec(p);
    th->alt_sp = th->alt_size = 0; th->alt_flags = 0;
    th->clear_child_tid = 0;
    task_set_fs_base(0); task_set_gs_base(0);
    p->vfork_done = true;

    registers_t *r = th->frame;
    u64 cs = r->cs, ss = r->ss, in = r->int_no;
    kmemset(r, 0, sizeof *r);
    r->int_no = in; r->rip = entry; r->rsp = rsp; r->rflags = 0x202; r->cs = cs; r->ss = ss;
    return 0;
}

/* ── ids ──────────────────────────────────────────────────────────────────── */
i64 lx_sys_gettid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return task_current()->id;
}
/* getpgrp(), setsid(), getpgid(pid), getsid(pid), setpgid(). */
i64 lx_sys_own_pgid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return lx_proc_current()->pgid;
}
i64 lx_sys_setsid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    lx_proc_t *p = lx_proc_current();
    p->apart = true;
    if (p->pgid == p->pid && p->ppid) return -LX_EPERM;       /* it leads a group */
    p->pgid = p->sid = p->pid;
    return p->pid;
}
static i64 one_of(u64 a, bool sid) {
    u64 fl; IRQ_OFF(fl);
    lx_proc_t *q = (i32)a ? find_pid((u32)a) : lx_proc_current();
    i64 rc = q ? (i64)(sid ? q->sid : q->pgid) : -LX_ESRCH;
    IRQ_ON(fl);
    return rc;
}
i64 lx_sys_getsid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { (void)b; (void)c; (void)d; (void)e; (void)f; return one_of(a, true); }
i64 lx_sys_pgid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    return one_of(a, false);
}
i64 lx_sys_setpgid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_proc_t *me = lx_proc_current(); i64 rc = 0;
    if ((i32)b < 0) return -LX_EINVAL;
    u64 fl; IRQ_OFF(fl);
    lx_proc_t *q = (i32)a ? find_pid((u32)a) : me;
    u32 g = b ? (u32)b : q ? q->pid : 0;
    if (!q || (q != me && q->ppid != me->pid)) rc = -LX_ESRCH;
    else if (q->sid != me->sid || q->sid == q->pid) rc = -LX_EPERM;        /* another session; or it leads one */
    else {
        bool ok = g == q->pid;
        for (u32 i = 0; i < LX_PROC_MAX && !ok; i++) ok = s_tab[i] && s_tab[i]->pgid == g && s_tab[i]->sid == q->sid;
        if (ok) q->pgid = g; else rc = -LX_EPERM;
    }
    IRQ_ON(fl);
    return rc;
}

#ifdef CAREOS_QA_WL
/* QA: what every Linux thread is doing: process, thread, name, call and its arguments ("-": running, or ready to). */
void lx_threads_dump(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        char l[200];
        u64 f = lx_irq_save();
        lx_thread_t *t = task_slot_dead(i) ? 0 : (lx_thread_t *)task_slot_lx(i);
        if (!t || !t->proc) { lx_irq_restore(f); continue; }
        registers_t *r = t->frame;
        ksprintf(l, "[thr] %u/%d %s: ", t->proc->pid, i, t->comm[0] ? t->comm : "main");
        serial_write(l);
        if (r) ksprintf(l, "%s(%u) %lx %lx %lx %lx sp %lx\n", lx_sys_name(t->sys_nr), (u32)t->sys_nr, r->rdi, r->rsi, r->rdx, r->r10, r->rsp);
        else ksprintf(l, "-\n");
        serial_write(l);
        lx_irq_restore(f);
    }
}
#endif
