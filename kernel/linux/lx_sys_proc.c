/* CareOS kernel/linux/lx_sys_proc.c -- process, identity and stdio syscalls. */
#include "lx.h"
#include "lx_sock.h"
#include "native.h"
#include "cred.h"

i64 lx_sys_exit(u64 code, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    lx_thread_exit((u32)code);
}
i64 lx_sys_exit_group(u64 code, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    lx_crash_left(lx_proc_current()->pid, (u32)(code & 0xFF));
    lx_group_exit((u32)(code & 0xFF) << 8);
    lx_thread_exit((u32)code);
}
i64 lx_sys_set_robust_list(u64 head, u64 len, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if (len != 24) return -LX_EINVAL;
    lx_thread_current()->robust_head = head;
    return 0;
}
i64 lx_sys_sched_getaffinity(u64 pid, u64 len, u64 umask, u64 d, u64 e, u64 f) {
    (void)pid; (void)d; (void)e; (void)f;
    if (len < 8 || (len & 7)) return -LX_EINVAL;
    u32 n = smp_user_cpus();                         /* kernel/smp.c: programs run on the others, or on the only one */
    u64 m = n ? (1ULL << n) - 1 : 1;
    return copy_to_user((void *)(uintptr_t)umask, &m, 8) ? -LX_EFAULT : 8;
}
/* Java stops where there is no such call. */
i64 lx_sys_getcpu(u64 ucpu, u64 unode, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
#ifdef CAREOS_SMP
    u32 cpu = sched_last_cpu(), node = 0;
#else
    u32 cpu = 0, node = 0;
#endif
    if (ucpu && copy_to_user((void *)(uintptr_t)ucpu, &cpu, 4)) return -LX_EFAULT;
    return unode && copy_to_user((void *)(uintptr_t)unode, &node, 4) ? -LX_EFAULT : 0;
}
i64 lx_sys_sched_yield(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    task_yield();
    return 0;
}

i64 lx_sys_write(u64 fd, u64 buf, u64 n, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind == LX_FD_FILE || x->kind == LX_FD_DIR) return lx_file_write(fd, buf, n);
    if (x->obj) return lx_obj_write(x, buf, n);
    if (x->std == 0) return -LX_EBADF;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    return lx_console_write(lx_proc_current()->con, buf, n);
}

/* ── Identity, time, limits, signals bookkeeping (phase 1: no delivery) ───── */
int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);
#define UNUSED6 (void)a; (void)b; (void)c; (void)d; (void)e; (void)f
#define PUT_USER(uptr, kval) (copy_to_user((void *)(uintptr_t)(uptr), &(kval), sizeof(kval)) ? -LX_EFAULT : 0)

/* The ids the program runs with: its task credentials (set by linux_run). */
static u32 cur_uid(void) { cred_t *c = cred_of_current(); return c ? c->uid : user_current_uid(); }
static u32 cur_gid(void) {
    cred_t *c = cred_of_current();
    if (c) return c->gid;
    const user_t *u = user_get_by_uid(cur_uid()); return u ? u->gid : cur_uid();
}

i64 lx_sys_getpid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return lx_proc_current()->pid; }
i64 lx_sys_getppid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { UNUSED6; u32 pp = lx_proc_current()->ppid; return pp ? pp : 1; }
i64 lx_sys_getuid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return cur_uid(); }
i64 lx_sys_getgid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return cur_gid(); }
static i64 three(u32 id, u64 r, u64 e, u64 s) {
    u64 to[3] = { r, e, s };
    for (int i = 0; i < 3; i++) if (copy_to_user((void *)(uintptr_t)to[i], &id, 4)) return -LX_EFAULT;
    return 0;
}
i64 lx_sys_getresuid(u64 r, u64 e, u64 s, u64 d, u64 x, u64 f) { (void)d; (void)x; (void)f; return three((u32)cur_uid(), r, e, s); }
i64 lx_sys_getresgid(u64 r, u64 e, u64 s, u64 d, u64 x, u64 f) { (void)d; (void)x; (void)f; return three((u32)cur_gid(), r, e, s); }
/* Everything runs under the one policy; the real-time ones exist by name. */
static i64 prio(u64 policy, i64 rt) { return policy == 1 || policy == 2 ? rt : policy == 0 || policy == 3 || policy == 5 ? 0 : -LX_EINVAL; }
i64 lx_sys_sched_prio_max(u64 p, u64 b, u64 c, u64 d, u64 e, u64 f) { u64 a = 0; UNUSED6; return prio(p, 99); }
i64 lx_sys_sched_prio_min(u64 p, u64 b, u64 c, u64 d, u64 e, u64 f) { u64 a = 0; UNUSED6; return prio(p, 1); }
i64 lx_sys_zero(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)    { UNUSED6; return 0; }
i64 lx_sys_nosys_quiet(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { UNUSED6; return -LX_ENOSYS; }

i64 lx_sys_arch_prctl(u64 code, u64 addr, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    switch (code) {
    case 0x1002: if (addr >= LX_USER_MAX) return -LX_EPERM; task_set_fs_base(addr); return 0;   /* ARCH_SET_FS */
    case 0x1003: { u64 v = task_fs_base(); return PUT_USER(addr, v); }                         /* ARCH_GET_FS */
    case 0x1001: if (addr >= LX_USER_MAX) return -LX_EPERM; task_set_gs_base(addr); return 0;   /* ARCH_SET_GS */
    case 0x1004: { u64 v = task_gs_base(); return PUT_USER(addr, v); }                         /* ARCH_GET_GS */
    default: return -LX_EINVAL;
    }
}

i64 lx_sys_set_tid_address(u64 ptr, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    lx_thread_current()->clear_child_tid = ptr;
    return task_current()->id;
}

static void rlimit_of(u64 res, u64 out[2]) {
    out[0] = out[1] = ~0ULL;                                   /* RLIM_INFINITY */
    if (res == 3) { out[0] = LX_STACK_SIZE; }                  /* RLIMIT_STACK */
    if (res == 7) { out[0] = out[1] = LX_FD_LIMIT; }           /* RLIMIT_NOFILE */
}
i64 lx_sys_prlimit64(u64 pid, u64 res, u64 newp, u64 oldp, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6; (void)newp;
    if (pid && pid != task_current()->id) return -LX_ESRCH;
    if (res > 15) return -LX_EINVAL;
    if (oldp) { u64 v[2]; rlimit_of(res, v); if (copy_to_user((void *)(uintptr_t)oldp, v, sizeof v)) return -LX_EFAULT; }
    return 0;
}
i64 lx_sys_getrlimit(u64 res, u64 oldp, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d;
    return lx_sys_prlimit64(0, res, 0, oldp, e, f);
}

i64 lx_sys_getrandom(u64 buf, u64 len, u64 flags, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6; (void)flags;
    u8 tmp[256];
    if (len > 0x2000000) len = 0x2000000;
    for (u64 done = 0; done < len;) {
        u32 n = len - done > sizeof tmp ? (u32)sizeof tmp : (u32)(len - done);
        net_random(tmp, n);
        if (copy_to_user((void *)(uintptr_t)(buf + done), tmp, n)) return done ? (i64)done : -LX_EFAULT;
        done += n;
    }
    return (i64)len;
}

i64 lx_sys_uname(u64 buf, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    static char u[6][65];
    kmemset(u, 0, sizeof u);
    kstrncpy(u[0], "Linux", 64);
    kstrncpy(u[1], "careos", 64);
    kstrncpy(u[2], LX_OSRELEASE, 64);
    kstrncpy(u[3], "#1 CareOS Linux personality", 64);
    kstrncpy(u[4], "x86_64", 64);
    kstrncpy(u[5], "(none)", 64);
    return copy_to_user((void *)(uintptr_t)buf, u, sizeof u) ? -LX_EFAULT : 0;
}

/* Wall clock: RTC seconds at first use + the millisecond timer since then. */
static u64 s_epoch_ms_at_boot;
#define realtime_ms lx_realtime_ms
u64 lx_realtime_ms(void) {
    if (!s_epoch_ms_at_boot) {
        u64 now = net_unix_time();
        if (now) s_epoch_ms_at_boot = now * 1000 - timer_ms();
    }
    return s_epoch_ms_at_boot + timer_ms();
}
static u64 realtime_us(void) { u64 ms = realtime_ms(); (void)ms; return s_epoch_ms_at_boot * 1000 + timer_us(); }
i64 lx_sys_clock_gettime(u64 clk, u64 tsp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    if ((i32)clk > 9) return -LX_EINVAL;
    /* REALTIME, _COARSE, ALARM; else MONOTONIC, RAW, _COARSE, BOOTTIME; processor time is wall time, close enough */
    u64 us = clk == 0 || clk == 5 || clk == 8 ? realtime_us() : timer_us();
    i64 ts[2] = { (i64)(us / 1000000), (i64)((us % 1000000) * 1000) };
    return copy_to_user((void *)(uintptr_t)tsp, ts, sizeof ts) ? -LX_EFAULT : 0;
}
/* Capabilities: root has them all and cannot give them up here, everybody else has none. */
static i64 cap_head(u64 hp, u32 *words) {
    u32 h[2], v3 = 0x20080522u;
    if (copy_from_user(h, (const void *)(uintptr_t)hp, sizeof h)) return -LX_EFAULT;
    *words = h[0] == 0x19980330u ? 1 : h[0] == v3 || h[0] == 0x20071026u ? 2 : 0;
    if (*words) return 0;
    return copy_to_user((void *)(uintptr_t)hp, &v3, 4) ? -LX_EFAULT : -LX_EINVAL;
}
static u32 cap_word(u32 i) { cred_t *c = cred_of_current(); return (c ? c->euid : user_current_uid()) ? 0u : i ? 0x1FFu : ~0u; }
i64 lx_sys_capget(u64 hp, u64 dp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u32 n; i64 rc = cap_head(hp, &n);
    if (!dp) return rc == -LX_EINVAL ? 0 : rc;          /* asks which version there is */
    if (rc) return rc;
    u32 v[6] = { 0 };
    for (u32 i = 0; i < n; i++) v[3 * i] = v[3 * i + 1] = cap_word(i);
    return copy_to_user((void *)(uintptr_t)dp, v, n * 12) ? -LX_EFAULT : 0;
}
i64 lx_sys_capset(u64 hp, u64 dp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u32 n, v[6]; i64 rc = cap_head(hp, &n);
    if (rc) return rc;
    if (copy_from_user(v, (const void *)(uintptr_t)dp, n * 12)) return -LX_EFAULT;
    for (u32 i = 0; i < n; i++) if (v[3 * i] != cap_word(i) || v[3 * i + 1] != cap_word(i) || (v[3 * i + 2] & ~cap_word(i))) return -LX_EPERM;
    return 0;
}
i64 lx_sys_clock_getres(u64 clk, u64 tsp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    if (clk > 9) return -LX_EINVAL;
    i64 ts[2] = { 0, 1000 };
    return tsp && copy_to_user((void *)(uintptr_t)tsp, ts, sizeof ts) ? -LX_EFAULT : 0;
}
i64 lx_sys_sched_getparam(u64 pid, u64 up, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6; (void)pid;
    i32 zero = 0;
    return copy_to_user((void *)(uintptr_t)up, &zero, sizeof zero) ? -LX_EFAULT : 0;
}
/* Times are not kept per process: they read 0; the largest size is today's. */
i64 lx_sys_getrusage(u64 who, u64 uru, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    if (who > 1 && (i32)who != -1) return -LX_EINVAL;
    i64 ru[18]; kmemset(ru, 0, sizeof ru);
    u64 lx_vm_rss_pages(lx_vm_t *vm);
    ru[4] = (i64)lx_vm_rss_pages(lx_vm_current()) * 4;
    return copy_to_user((void *)(uintptr_t)uru, ru, sizeof ru) ? -LX_EFAULT : 0;
}
i64 lx_sys_gettimeofday(u64 tvp, u64 tzp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6; (void)tzp;
    if (!tvp) return 0;
    u64 us = realtime_us();
    i64 tv[2] = { (i64)(us / 1000000), (i64)(us % 1000000) };
    return copy_to_user((void *)(uintptr_t)tvp, tv, sizeof tv) ? -LX_EFAULT : 0;
}
i64 lx_sys_time(u64 tp, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    i64 s = (i64)(realtime_ms() / 1000);
    if (tp && copy_to_user((void *)(uintptr_t)tp, &s, sizeof s)) return -LX_EFAULT;
    return s;
}

/* Signal state is accepted and reported empty; delivery comes in phase 2. */
/* ── stdio ─────────────────────────────────────────────────────────────────── */
i64 lx_sys_read(u64 fd, u64 buf, u64 n, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return lx_file_read(fd, buf, n);
}
i64 lx_sys_writev(u64 fd, u64 iov, u64 cnt, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if (cnt > 1024) return -LX_EINVAL;
    lx_fd_t *x = lx_fd_get(fd);
    if (x && x->kind == LX_FD_SOCK) return lx_sock_rwv(fd, iov, cnt, true);      /* one message */
    i64 total = 0;
    for (u64 i = 0; i < cnt; i++) {
        u64 v[2];
        if (copy_from_user(v, (const void *)(uintptr_t)(iov + i * 16), sizeof v)) return total ? total : -LX_EFAULT;
        if (!v[1]) continue;
        i64 r = lx_sys_write(fd, v[0], v[1], 0, 0, 0);
        if (r < 0) return total ? total : r;
        total += r;
        if ((u64)r < v[1]) break;
    }
    return total;
}
i64 lx_sys_readv(u64 fd, u64 iov, u64 cnt, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if (cnt > 1024) return -LX_EINVAL;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind == LX_FD_SOCK) return lx_sock_rwv(fd, iov, cnt, false);
    i64 total = 0;
    for (u64 i = 0; i < cnt; i++) {
        u64 v[2];
        if (copy_from_user(v, (const void *)(uintptr_t)(iov + i * 16), sizeof v)) return total ? total : -LX_EFAULT;
        if (!v[1]) continue;
        i64 r = lx_sys_read(fd, v[0], v[1], 0, 0, 0);
        if (r < 0) return total ? total : r;
        total += r;
        if ((u64)r < v[1]) break;
    }
    return total;
}
i64 lx_sys_ioctl(u64 fd, u64 req, u64 arg, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (req == 0x541B && (x->kind == LX_FD_PIPE_R || x->kind == LX_FD_PIPE_W)) {        /* FIONREAD */
        i32 n = (i32)lx_pipe_unread(x);
        return copy_to_user((void *)(uintptr_t)arg, &n, 4) ? -LX_EFAULT : 0;
    }
    if (req == 0x541B && x->kind == LX_FD_EVENT && x->obj && ((lx_event_t *)x->obj)->inotify) {
        i32 n = (i32)lx_inotify_unread(((lx_event_t *)x->obj)->inotify);
        return copy_to_user((void *)(uintptr_t)arg, &n, 4) ? -LX_EFAULT : 0;
    }
    if (x->kind == LX_FD_SOCK && (req == 0x541B || req == 0x5421)) {                    /* FIONREAD, FIONBIO */
        lx_sock_t *s = (lx_sock_t *)x->obj;
        i32 v = req == 0x541B ? (i32)s->ops->unread(s) : 0;
        if (req == 0x541B) return copy_to_user((void *)(uintptr_t)arg, &v, 4) ? -LX_EFAULT : 0;
        if (copy_from_user(&v, (const void *)(uintptr_t)arg, 4)) return -LX_EFAULT;
        s->nonblock = v != 0; return 0;
    }
    if (x->kind == LX_FD_PTM || x->kind == LX_FD_PTS) {
        lx_pty_t *p = (lx_pty_t *)x->obj; bool m = x->kind == LX_FD_PTM;
        i64 r = lx_pty_ioctl(p, m, (u32)req, arg); if (r != -LX_ENOTTY) return r;
    }
    if (x->kind == LX_FD_SOCK) { i64 r = lx_netif_ioctl(req, arg); if (r != -LX_ENOTTY) return r; }
    if (req == 0x5421) {                                                                 /* FIONBIO */
        i32 on; if (copy_from_user(&on, (const void *)(uintptr_t)arg, 4)) return -LX_EFAULT;
        x->flags = on ? (x->flags | 0x800) : (x->flags & ~0x800u); return 0;
    }
    if (x->kind != LX_FD_STDIO) return -LX_ENOTTY;
    if (req == 0x5413) { u16 ws[4] = {24, 80, 0, 0}; return copy_to_user((void *)(uintptr_t)arg, ws, sizeof ws) ? -LX_EFAULT : 0; }
    return -LX_ENOTTY;                                    /* TCGETS etc.: not a terminal */
}
/* ── sleeps ───────────────────────────────────────────────────────────────── */
#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)
/* Sleep ms; a signal that would run a handler ends it early with -EINTR and
 * the time left in *urem (when given). */
static i64 sleep_ms(u64 ms, u64 urem) {
    if (ms > 0x7FFFFFFFu) ms = 0x7FFFFFFFu;
    u32 dl = timer_ms_up() + (u32)ms;
    if (!dl) dl = 1;
    for (;;) {
        u64 fl; IRQ_OFF(fl);
        u32 now = timer_ms_fine();
        if ((i32)(now - dl) >= 0) { IRQ_ON(fl); return 0; }
        if (lx_signal_pending_interrupts()) {
            IRQ_ON(fl);
            if (urem) { u32 left = dl - now; i64 r[2] = { left / 1000, (i64)(left % 1000) * 1000000 }; if (copy_to_user((void *)(uintptr_t)urem, r, sizeof r)) return -LX_EFAULT; }
            return -LX_EINTR;
        }
        lx_block_slice(dl);
        IRQ_ON(fl);
    }
}
static i64 ts_ms(u64 uts, u64 *ms) {
    i64 ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)uts, sizeof ts)) return -LX_EFAULT;
    if (ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000) return -LX_EINVAL;
    *ms = (u64)ts[0] * 1000 + ((u64)ts[1] + 999999) / 1000000;
    return 0;
}
i64 lx_sys_nanosleep(u64 ureq, u64 urem, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u64 ms; i64 rc = ts_ms(ureq, &ms);
    return rc ? rc : sleep_ms(ms, urem);
}
i64 lx_sys_clock_nanosleep(u64 clk, u64 flags, u64 ureq, u64 urem, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    if (clk != 0 && clk != 1 && clk != 7) return -LX_EINVAL;        /* REALTIME, MONOTONIC, BOOTTIME */
    u64 ms; i64 rc = ts_ms(ureq, &ms);
    if (rc) return rc;
    if (flags & 1) {                                                 /* TIMER_ABSTIME */
        u64 now = clk == 0 ? lx_realtime_ms() : timer_ms();
        return sleep_ms(ms > now ? ms - now : 0, 0);
    }
    return sleep_ms(ms, urem);
}
/* prctl: the thread name, the parent-death signal and dumpable are
 * remembered or accepted; other options are not supported. */
i64 lx_sys_prctl(u64 opt, u64 arg, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    lx_thread_t *t = lx_thread_current();
    switch (opt) {
    case 15: {                                                   /* PR_SET_NAME */
        char n[16];
        if (copy_from_user(n, (const void *)(uintptr_t)arg, sizeof n)) return -LX_EFAULT;
        n[15] = 0; kstrncpy(t->comm, n, sizeof t->comm - 1);
        return 0;
    }
    case 16: {                                                   /* PR_GET_NAME */
        char n[16] = {0};
        kstrncpy(n, t->comm[0] ? t->comm : task_current()->name, 15);
        return copy_to_user((void *)(uintptr_t)arg, n, sizeof n) ? -LX_EFAULT : 0;
    }
    case 1:  return arg <= LX_NSIG ? 0 : -LX_EINVAL;            /* PR_SET_PDEATHSIG */
    case 3:  return 1;                                           /* PR_GET_DUMPABLE */
    case 4:  return arg <= 1 ? 0 : -LX_EINVAL;                   /* PR_SET_DUMPABLE */
    }
    return -LX_EINVAL;
}

i64 lx_sys_pause(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {
    UNUSED6;
    for (;;) {
        u64 fl; IRQ_OFF(fl);
        if (lx_signal_pending_interrupts()) { IRQ_ON(fl); return -LX_EINTR; }
        lx_block_slice(0);
        IRQ_ON(fl);
    }
}

/* setuid/setgid: dropping to the ids the process already has is allowed;
 * changing identity is not (no privilege model for guests in phase 1). */
i64 lx_sys_setuid(u64 id, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    return (u32)id == cur_uid() ? 0 : -LX_EPERM;
}
i64 lx_sys_setgid(u64 id, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    return (u32)id == cur_gid() ? 0 : -LX_EPERM;
}

/* sysinfo(99): memory in bytes (mem_unit 1); free counts every free frame. */
i64 lx_sys_sysinfo(u64 uinfo, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    u64 si[14] = {0};                                    /* struct sysinfo is 112 bytes */
    si[0] = timer_ms() / 1000;                           /* uptime */
    si[4] = (u64)pmm_ram_mib() << 20;                    /* totalram */
    si[5] = (u64)pmm_free_count() * PAGE_SIZE;           /* freeram */
    ((u16 *)&si[10])[0] = (u16)task_count_active();       /* procs */
    ((u32 *)&si[13])[0] = 1;                             /* mem_unit */
    return copy_to_user((void *)(uintptr_t)uinfo, si, sizeof si) ? -LX_EFAULT : 0;
}

/* No supplementary groups: getgroups reports none; only root may "set" them (kept as none). */
i64 lx_sys_getgroups(u64 n, u64 list, u64 c, u64 d, u64 e, u64 f) {
    (void)list; (void)c; (void)d; (void)e; (void)f;
    return (i32)n < 0 ? -LX_EINVAL : 0;
}
i64 lx_sys_setgroups(u64 n, u64 list, u64 c, u64 d, u64 e, u64 f) {
    (void)list; (void)c; (void)d; (void)e; (void)f;
    cred_t *cr = cred_of_current();
    if (cr && cr->euid != 0) return -LX_EPERM;
    return n > 65536 ? -LX_EINVAL : 0;
}
/* Every process runs at nice 0; getpriority's raw value is 20 - nice. Lowering
 * priority is accepted and ignored; raising it needs root, as on Linux. */
i64 lx_sys_getpriority(u64 which, u64 who, u64 c, u64 d, u64 e, u64 f) {
    (void)who; (void)c; (void)d; (void)e; (void)f;
    return which > 2 ? -LX_EINVAL : 20;
}
i64 lx_sys_setpriority(u64 which, u64 who, u64 prio, u64 d, u64 e, u64 f) {
    (void)who; (void)d; (void)e; (void)f;
    if (which > 2) return -LX_EINVAL;
    cred_t *cr = cred_of_current();
    if ((i32)prio < 0 && cr && cr->euid != 0) return -LX_EACCES;
    return 0;
}
