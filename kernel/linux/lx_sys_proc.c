/* CareOS kernel/linux/lx_sys_proc.c -- process, identity and stdio syscalls. */
#include "lx.h"
#include "native.h"
#include "cred.h"

i64 lx_sys_exit(u64 code, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    task_exit_with_status((int)(code & 0xFF));
}

i64 lx_sys_write(u64 fd, u64 buf, u64 n, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind != LX_FD_STDIO) return x->kind == LX_FD_DIR ? -LX_EISDIR : -LX_EBADF;   /* read-only files */
    if (x->std == 0) return -LX_EBADF;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    i32 r = syscall_user_write(x->std, (const char *)(uintptr_t)buf, (u32)n);
    if (r == -14) return -LX_EFAULT;
    return r;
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

i64 lx_sys_getpid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return task_current()->id; }
i64 lx_sys_getppid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { UNUSED6; return 1; }
i64 lx_sys_getuid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return cur_uid(); }
i64 lx_sys_getgid(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)  { UNUSED6; return cur_gid(); }
i64 lx_sys_zero(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)    { UNUSED6; return 0; }
i64 lx_sys_nosys_quiet(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { UNUSED6; return -LX_ENOSYS; }

i64 lx_sys_arch_prctl(u64 code, u64 addr, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    switch (code) {
    case 0x1002: if (addr >= LX_USER_MAX) return -LX_EPERM; task_set_fs_base(addr); return 0;   /* ARCH_SET_FS */
    case 0x1003: { u64 v = task_fs_base(); return PUT_USER(addr, v); }                         /* ARCH_GET_FS */
    default: return -LX_EINVAL;
    }
}

i64 lx_sys_set_tid_address(u64 ptr, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6; (void)ptr;      /* clear_child_tid matters once threads exist (phase 2) */
    return task_current()->id;
}

static void rlimit_of(u64 res, u64 out[2]) {
    out[0] = out[1] = ~0ULL;                                   /* RLIM_INFINITY */
    if (res == 3) { out[0] = LX_STACK_SIZE; }                  /* RLIMIT_STACK */
    if (res == 7) { out[0] = out[1] = 64; }                    /* RLIMIT_NOFILE (lx fd table) */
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
    kstrncpy(u[2], "6.1.0-careos", 64);
    kstrncpy(u[3], "#1 CareOS Linux personality", 64);
    kstrncpy(u[4], "x86_64", 64);
    kstrncpy(u[5], "(none)", 64);
    return copy_to_user((void *)(uintptr_t)buf, u, sizeof u) ? -LX_EFAULT : 0;
}

/* Wall clock: RTC seconds at first use + the millisecond timer since then. */
static u64 s_epoch_ms_at_boot;
static u64 realtime_ms(void) {
    if (!s_epoch_ms_at_boot) {
        u64 now = net_unix_time();
        if (now) s_epoch_ms_at_boot = now * 1000 - timer_ms();
    }
    return s_epoch_ms_at_boot + timer_ms();
}
i64 lx_sys_clock_gettime(u64 clk, u64 tsp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u64 ms;
    switch (clk) {
    case 0: case 5: case 8: ms = realtime_ms(); break;                 /* REALTIME, _COARSE, ALARM */
    case 1: case 4: case 6: case 7: case 9: ms = timer_ms(); break;    /* MONOTONIC, RAW, _COARSE, BOOTTIME */
    case 2: case 3: ms = timer_ms(); break;                            /* CPU time: wall time, close enough */
    default: return -LX_EINVAL;
    }
    i64 ts[2] = { (i64)(ms / 1000), (i64)((ms % 1000) * 1000000) };
    return copy_to_user((void *)(uintptr_t)tsp, ts, sizeof ts) ? -LX_EFAULT : 0;
}
i64 lx_sys_gettimeofday(u64 tvp, u64 tzp, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6; (void)tzp;
    if (!tvp) return 0;
    u64 ms = realtime_ms();
    i64 tv[2] = { (i64)(ms / 1000), (i64)((ms % 1000) * 1000) };
    return copy_to_user((void *)(uintptr_t)tvp, tv, sizeof tv) ? -LX_EFAULT : 0;
}
i64 lx_sys_time(u64 tp, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    i64 s = (i64)(realtime_ms() / 1000);
    if (tp && copy_to_user((void *)(uintptr_t)tp, &s, sizeof s)) return -LX_EFAULT;
    return s;
}

/* Signal state is accepted and reported empty; delivery comes in phase 2. */
i64 lx_sys_rt_sigaction(u64 sig, u64 act, u64 oact, u64 sz, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6; (void)act;
    if (sig == 0 || sig > 64 || sz != 8) return -LX_EINVAL;
    if (oact) { u8 z[32] = {0}; if (copy_to_user((void *)(uintptr_t)oact, z, sizeof z)) return -LX_EFAULT; }
    return 0;
}
i64 lx_sys_rt_sigprocmask(u64 how, u64 set, u64 oset, u64 sz, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6; (void)how; (void)set;
    if (sz != 8) return -LX_EINVAL;
    if (oset) { u64 z = 0; if (copy_to_user((void *)(uintptr_t)oset, &z, sizeof z)) return -LX_EFAULT; }
    return 0;
}
i64 lx_sys_sigaltstack(u64 ss, u64 oss, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6; (void)ss;
    if (oss) { u64 z[3] = {0, 2 /* SS_DISABLE */, 0}; if (copy_to_user((void *)(uintptr_t)oss, z, sizeof z)) return -LX_EFAULT; }
    return 0;
}

/* ── stdio ─────────────────────────────────────────────────────────────────── */
i64 lx_sys_read(u64 fd, u64 buf, u64 n, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return lx_file_read(fd, buf, n);
}
i64 lx_sys_writev(u64 fd, u64 iov, u64 cnt, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if (cnt > 1024) return -LX_EINVAL;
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
i64 lx_sys_ioctl(u64 fd, u64 req, u64 arg, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind != LX_FD_STDIO) return -LX_ENOTTY;
    if (req == 0x5413) { u16 ws[4] = {24, 80, 0, 0}; return copy_to_user((void *)(uintptr_t)arg, ws, sizeof ws) ? -LX_EFAULT : 0; }
    return -LX_ENOTTY;                                    /* TCGETS etc.: not a terminal */
}
i64 lx_sys_poll(u64 fds, u64 nfds, u64 timeout, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6; (void)timeout;
    if (nfds > 64) return -LX_EINVAL;
    for (u64 i = 0; i < nfds; i++) {
        struct { i32 fd; i16 events, revents; } p;
        if (copy_from_user(&p, (const void *)(uintptr_t)(fds + i * 8), sizeof p)) return -LX_EFAULT;
        p.revents = p.fd >= 0 ? p.events : 0;              /* stdio and files are always ready */
        if (copy_to_user((void *)(uintptr_t)(fds + i * 8), &p, sizeof p)) return -LX_EFAULT;
    }
    return (i64)nfds;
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
