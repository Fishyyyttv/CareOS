/* CareOS kernel/linux/lx_entry.c -- how Linux programs enter the kernel.
 *
 * Linux programs use the `syscall` instruction. The stub below turns it into
 * exactly the frame `int 0x80` would have pushed (vector 0x81) and joins the
 * shared isr_common_stub path, which returns with iretq. That reuses the
 * scheduler, crash isolation and registers_t, and needs no GDT reshuffle
 * (sysret would need user data just below user code; ours is the other way).
 * This is the way in on the BSP; the other processors have one of their own
 * each (kernel/smp.c). So one scratch slot for the user rsp is
 * enough; FMASK clears IF so nothing can interrupt the two instructions that
 * use it. */
#include "lx.h"
#include "pageref.h"
#include "native.h"

#define MSR_EFER   0xC0000080u
#define MSR_STAR   0xC0000081u
#define MSR_LSTAR  0xC0000082u
#define MSR_FMASK  0xC0000084u

u64 lx_user_rsp_scratch;
void lx_syscall_stub(void);
__asm__(
    ".global lx_syscall_stub\n"
    "lx_syscall_stub:\n"
    "  mov %rsp, lx_user_rsp_scratch(%rip)\n"
    "  mov lx_kstack_top(%rip), %rsp\n"
    "  pushq $0x23\n"                        /* SS */
    "  pushq lx_user_rsp_scratch(%rip)\n"    /* RSP */
    "  pushq %r11\n"                         /* RFLAGS (saved by syscall) */
    "  pushq $0x1B\n"                        /* CS */
    "  pushq %rcx\n"                         /* RIP (saved by syscall) */
    "  pushq $0\n"                           /* err_code */
    "  pushq $0x81\n"                        /* int_no */
    "  jmp isr_common_stub\n"
);

static inline u64 rdmsr(u32 m) { u32 lo, hi; __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((u64)hi << 32) | lo; }
static inline void wrmsr(u32 m, u64 v) { __asm__ volatile ("wrmsr" : : "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

/* ── Unimplemented-call log: once per number per boot ─────────────────────── */
static u8 s_logged[(LX_NSYS + 7) / 8 + 64];

static const struct { u16 nr; const char *name; } s_names[] = {
    {0,"read"},{1,"write"},{2,"open"},{3,"close"},{4,"stat"},{5,"fstat"},{6,"lstat"},{7,"poll"},
    {8,"lseek"},{9,"mmap"},{10,"mprotect"},{11,"munmap"},{12,"brk"},{13,"rt_sigaction"},
    {14,"rt_sigprocmask"},{16,"ioctl"},{17,"pread64"},{20,"writev"},{21,"access"},{22,"pipe"},
    {28,"madvise"},{32,"dup"},{33,"dup2"},{39,"getpid"},{41,"socket"},{56,"clone"},{57,"fork"},
    {59,"execve"},{60,"exit"},{61,"wait4"},{62,"kill"},{63,"uname"},{72,"fcntl"},{79,"getcwd"},
    {80,"chdir"},{89,"readlink"},{96,"gettimeofday"},{99,"sysinfo"},{15,"rt_sigreturn"},{127,"rt_sigpending"},{128,"rt_sigtimedwait"},{130,"rt_sigsuspend"},{200,"tkill"},{234,"tgkill"},{58,"vfork"},{22,"pipe"},{293,"pipe2"},{271,"ppoll"},{23,"select"},{270,"pselect6"},{213,"epoll_create"},{291,"epoll_create1"},{233,"epoll_ctl"},{232,"epoll_wait"},{281,"epoll_pwait"},{284,"eventfd"},{290,"eventfd2"},{35,"nanosleep"},{230,"clock_nanosleep"},{34,"pause"},{157,"prctl"},{204,"sched_getaffinity"},{24,"sched_yield"},{435,"clone3"},{247,"waitid"},{109,"setpgid"},{111,"getpgrp"},{112,"setsid"},{121,"getpgid"},{124,"getsid"},{97,"getrlimit"},{102,"getuid"},
    {104,"getgid"},{107,"geteuid"},{108,"getegid"},{110,"getppid"},{131,"sigaltstack"},
    {158,"arch_prctl"},{186,"gettid"},{202,"futex"},{217,"getdents64"},{218,"set_tid_address"},
    {228,"clock_gettime"},{231,"exit_group"},{257,"openat"},{262,"newfstatat"},
    {267,"readlinkat"},{269,"faccessat"},{273,"set_robust_list"},{302,"prlimit64"},
    {318,"getrandom"},{334,"rseq"},{253,"inotify_init"},{294,"inotify_init1"},{254,"inotify_add_watch"},{282,"signalfd"},{289,"signalfd4"},{203,"sched_setaffinity"},{144,"sched_setscheduler"},{27,"mincore"},{86,"link"},{326,"copy_file_range"},{98,"getrusage"},{229,"clock_getres"},{324,"membarrier"},{26,"msync"},{73,"flock"},{93,"fchown"},
};
const char *lx_sys_name(u64 nr) {
    for (u32 i = 0; i < sizeof s_names / sizeof s_names[0]; i++) if (s_names[i].nr == nr) return s_names[i].name;
    return "?";
}

u32 lx_unimpl_count;                    /* every unimplemented call, for the selftest */
static i64 lx_enosys(u64 nr) {
    lx_unimpl_count++;
    u64 slot = nr < LX_NSYS ? nr : LX_NSYS + (nr & 0x1FF);
    if (slot / 8 < sizeof s_logged && !(s_logged[slot / 8] & (1u << (slot % 8)))) {
        s_logged[slot / 8] |= (u8)(1u << (slot % 8));
        char b[120];
        u32 n = (u32)ksprintf(b, "[linux] unimplemented syscall %u (%s) from %s\n", (u32)nr, lx_sys_name(nr), task_current()->name);
        serial_write(b); lx_crash_output(b, n);
    }
    return -LX_ENOSYS;
}

#ifdef CAREOS_QA_WL
/* QA: calls that fail, each kind of failure once per process (but not the everyday ones). */
static void qa_failed(lx_thread_t *t, registers_t *r, u64 nr) {
    static u32 seen[1024], n; int e = -(int)(i64)r->rax;
    if (e == LX_ENOENT || e == LX_EAGAIN || e == LX_EINTR || e == 110 || e == 115 || e > 500) return;
    u32 k = t->proc->pid << 20 | (u32)(nr & 0x1FF) << 11 | (u32)(e & 0x7FF);
    for (u32 i = 0; i < n; i++) if (seen[i] == k) return;
    if (n == 1024) return;
    seen[n++] = k;
    char l[160]; ksprintf(l, "[fail] %u %s: %s(%u) %lx %lx %lx %lx = -%d\n", t->proc->pid, t->comm[0] ? t->comm : "main", lx_sys_name(nr), (u32)nr, r->rdi, r->rsi, r->rdx, r->r10, e);
    serial_write(l);
}
#endif

/* Which arguments are 32 bits wide: i signed, u unsigned ('.': all 64). What
 * a program leaves in the other half of such a register means nothing. */
static const char lx_args[LX_NSYS][7] = {
    [0] = "i", [1] = "i", [2] = ".iu", [3] = "i", [5] = "i", [7] = ".ui", [8] = "i.u", [9] = "...uu", [13] = "i", [14] = "i", [16] = "iu", [17] = "i", [18] = "i", [19] = "i", [20] = "i",
    [21] = ".i", [23] = "i", [26] = "..i", [28] = "..i", [32] = "i", [33] = "ii", [36] = "i", [37] = "u", [38] = "i", [41] = "iii", [42] = "i.i", [43] = "i", [44] = "i..u.i", [45] = "i..u", [46] = "i.u", [47] = "i.u",
    [48] = "ii", [49] = "i.i", [50] = "ii", [51] = "i", [52] = "i", [53] = "iii", [54] = "iii.i", [55] = "iii", [60] = "i", [61] = "i.i", [62] = "ii", [72] = "iu", [73] = "iu", [74] = "i", [75] = "i",
    [77] = "i", [81] = "i", [83] = ".u", [90] = ".u", [91] = "iu", [95] = "i", [97] = "u", [98] = "i", [105] = "u", [106] = "u", [109] = "ii", [115] = "i", [116] = "i", [121] = "i", [124] = "i", [138] = "i",
    [140] = "ii", [141] = "iii", [145] = "i", [146] = "i", [147] = "i", [157] = "i", [158] = "i", [187] = "i", [193] = "i", [196] = "i", [200] = "ii", [202] = ".iu..u", [204] = "iu", [213] = "i", [217] = "i.u",
    [221] = "i..i", [228] = "i", [229] = "i", [230] = "ii", [231] = "i", [232] = "i.ii", [233] = "iii", [234] = "iii", [247] = "ii.i", [257] = "i.iu", [258] = "i.u", [262] = "i..i", [263] = "i.i", [264] = "i.i",
    [265] = "i.i.i", [266] = ".i", [267] = "i..i", [268] = "i.u", [269] = "i.i", [270] = "i", [271] = ".u", [280] = "i..i", [281] = "i.ii", [283] = "ii", [284] = "u", [285] = "ii", [286] = "ii", [287] = "i",
    [288] = "i..i", [290] = "ui", [291] = "i", [292] = "iii", [293] = ".i", [299] = "i.uu", [302] = "iu", [306] = "i", [307] = "i.uu", [316] = "i.i.u", [318] = "..u", [319] = ".u", [332] = "i.uu", [436] = "uuu", [439] = "i.ii",
};
static u64 arg(u64 nr, u32 i, u64 v) { char c = lx_args[nr][i]; return c == 'i' ? (u64)(i64)(i32)v : c == 'u' ? (u32)v : v; }

#ifdef CAREOS_QA_WL
extern u64 sched_qa[12];
static u32 s_calls[LX_NSYS];
void lx_qa_calls(void) {                             /* the ten commonest since the last look */
    char l[320]; l[0] = 0;
    for (u32 k = 0; k < 10; k++) { u32 b = 0; for (u32 i = 0; i < LX_NSYS; i++) if (s_calls[i] > s_calls[b]) b = i; char o[48]; ksprintf(o, " %s %u", lx_sys_name(b), s_calls[b]); kstrcat(l, o); s_calls[b] = 0; }
    kmemset(s_calls, 0, sizeof s_calls);
    serial_write("[calls]"); serial_write(l); serial_write("\n");
}
#endif
static void lx_syscall_handler(registers_t *r) {
    if (task_personality() != TASK_PERS_LINUX) {
        serial_write("[linux] wrong syscall entry from "); serial_write(task_current()->name);
        serial_write(", killed\n");
        task_exit_with_status(128 + 9);
    }
    __asm__ volatile ("sti" ::: "memory");        /* same as an int 0x80 trap gate */
    u64 nr = r->rax;
    lx_thread_t *t = lx_thread_current();
    t->frame = r; t->sys_nr = nr;
#ifdef CAREOS_QA_WL
    sched_qa[4]++; if (nr < LX_NSYS) s_calls[nr]++;
#endif
    lx_sys_fn fn = nr < LX_NSYS ? lx_table[nr] : 0;
    r->rax = fn ? (u64)fn(arg(nr, 0, r->rdi), arg(nr, 1, r->rsi), arg(nr, 2, r->rdx), arg(nr, 3, r->r10), arg(nr, 4, r->r8), arg(nr, 5, r->r9)) : (u64)lx_enosys(nr);
#ifdef CAREOS_QA_WL
    if ((i64)r->rax < 0 && (i64)r->rax > -4096) qa_failed(t, r, nr);
#endif
    if (t->doomed) lx_doomed_exit();               /* its call has let go of everything it held */
    lx_signal_deliver(r);
    if ((i64)r->rax == -LX_ERESTARTSYS) { r->rax = nr; r->rip -= 2; }   /* nothing handled it: again */
    t->frame = 0;
}

void lx_init(void) {
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1u);        /* SCE: enable syscall/sysret */
    wrmsr(MSR_STAR, (u64)0x08 << 32);              /* kernel CS on entry; return is iretq */
    wrmsr(MSR_LSTAR, (u64)(uintptr_t)lx_syscall_stub);
    wrmsr(MSR_FMASK, 0x47700);                     /* clear IF TF DF AC NT on entry */
    register_interrupt_handler(0x81, lx_syscall_handler);
    if (!page_ref_init()) serial_write("[linux] no memory for frame reference counts\n");
    else lx_vdso_init();
}

/* ── The table ────────────────────────────────────────────────────────────── */
const lx_sys_fn lx_table[LX_NSYS] = {
    [1]   = lx_sys_write,
    [99]  = lx_sys_sysinfo,
    [15]  = lx_sys_rt_sigreturn,
    [62]  = lx_sys_kill,
    [127] = lx_sys_rt_sigpending,
    [130] = lx_sys_rt_sigsuspend,
    [200] = lx_sys_tkill,
    [234] = lx_sys_tgkill,       [297] = lx_sys_rt_tgsigqueueinfo, [129] = lx_sys_rt_sigqueueinfo,
    [56]  = lx_sys_clone,
    [22]  = lx_sys_pipe,
    [293] = lx_sys_pipe2,
    [271] = lx_sys_ppoll,
    [23]  = lx_sys_select,
    [270] = lx_sys_pselect6,
    [213] = lx_sys_epoll_create,
    [291] = lx_sys_epoll_create1,
    [233] = lx_sys_epoll_ctl,
    [232] = lx_sys_epoll_wait,
    [281] = lx_sys_epoll_pwait,
    [284] = lx_sys_eventfd,
    [290] = lx_sys_eventfd2,
    [35]  = lx_sys_nanosleep,
    [230] = lx_sys_clock_nanosleep,
    [34]  = lx_sys_pause,
    [157] = lx_sys_prctl,
    [202] = lx_sys_futex,
    [204] = lx_sys_sched_getaffinity, [309] = lx_sys_getcpu,
    [24]  = lx_sys_sched_yield,
    [435] = lx_sys_nosys_quiet,      /* clone3: glibc falls back to clone */
    [57]  = lx_sys_fork,
    [58]  = lx_sys_vfork,
    [59]  = lx_sys_execve,
    [61]  = lx_sys_wait4,
    [247] = lx_sys_waitid,
    [109] = lx_sys_setpgid,
    [111] = lx_sys_own_pgid,
    [112] = lx_sys_setsid,
    [121] = lx_sys_pgid,
    [124] = lx_sys_getsid,
    [9]   = lx_sys_mmap,
    [10]  = lx_sys_mprotect,
    [11]  = lx_sys_munmap,
    [12]  = lx_sys_brk,
    [28]  = lx_sys_madvise,
    [149] = lx_sys_mlock, [150] = lx_sys_mlock, [325] = lx_sys_mlock, [151] = lx_sys_mlockall, [152] = lx_sys_munlockall,
    [0]   = lx_sys_read,
    [125] = lx_sys_capget,        [126] = lx_sys_capset,
    [2]   = lx_sys_open,          [85]  = lx_sys_creat,
    [3]   = lx_sys_close,
    [4]   = lx_sys_stat,
    [5]   = lx_sys_fstat,
    [6]   = lx_sys_lstat,
    [81]  = lx_sys_fchdir,
    [18]  = lx_sys_pwrite64,
    [74]  = lx_sys_fsync,
    [75]  = lx_sys_fsync,      /* fdatasync */
    [306] = lx_sys_fsync,      /* syncfs */
    [162] = lx_sys_sync,          [26]  = lx_sys_msync,
    [76]  = lx_sys_truncate,
    [77]  = lx_sys_ftruncate,
    [82]  = lx_sys_rename,
    [83]  = lx_sys_mkdir,
    [84]  = lx_sys_rmdir,
    [87]  = lx_sys_unlink,
    [88]  = lx_sys_symlink,
    [90]  = lx_sys_chmod,
    [91]  = lx_sys_fchmod,
    [92]  = lx_sys_chown,        [93]  = lx_sys_fchown,        [94]  = lx_sys_lchown,       [260] = lx_sys_fchownat,
    [295] = lx_sys_preadv,       [296] = lx_sys_pwritev,       [327] = lx_sys_preadv,       [328] = lx_sys_pwritev,
    [95]  = lx_sys_umask,
    [258] = lx_sys_mkdirat,
    [263] = lx_sys_unlinkat,
    [264] = lx_sys_renameat,
    [266] = lx_sys_symlinkat,
    [268] = lx_sys_fchmodat,
    [280] = lx_sys_utimensat,
    [316] = lx_sys_renameat2,
    [41]  = lx_sys_socket,        [42]  = lx_sys_connect,       [43]  = lx_sys_accept,
    [44]  = lx_sys_sendto,        [45]  = lx_sys_recvfrom,      [46]  = lx_sys_sendmsg,
    [47]  = lx_sys_recvmsg,       [48]  = lx_sys_shutdown,      [49]  = lx_sys_bind,
    [50]  = lx_sys_listen,        [51]  = lx_sys_getsockname,   [52]  = lx_sys_getpeername,
    [53]  = lx_sys_socketpair,    [54]  = lx_sys_setsockopt,    [55]  = lx_sys_getsockopt,
    [288] = lx_sys_accept4,       [299] = lx_sys_recvmmsg,      [307] = lx_sys_sendmmsg,
    [19]  = lx_sys_readv,
    [86]  = lx_sys_link,          [265] = lx_sys_linkat,        [187] = lx_sys_readahead,
    [98]  = lx_sys_getrusage,     [229] = lx_sys_clock_getres,  [118] = lx_sys_getresuid,     [120] = lx_sys_getresgid,
    [143] = lx_sys_sched_getparam, [251] = lx_sys_zero, [252] = lx_sys_zero,   /* ioprio: none */
    [145] = lx_sys_zero, /* sched_getscheduler: SCHED_OTHER */
    [146] = lx_sys_sched_prio_max, [147] = lx_sys_sched_prio_min,
    [36]  = lx_sys_getitimer,     [37]  = lx_sys_alarm,         [38]  = lx_sys_setitimer,
    [283] = lx_sys_timerfd_create, [286] = lx_sys_timerfd_settime, [287] = lx_sys_timerfd_gettime,
    [285] = lx_sys_fallocate,     [319] = lx_sys_memfd_create,
    [115] = lx_sys_getgroups,     [116] = lx_sys_setgroups,
    [137] = lx_sys_statfs,        [138] = lx_sys_fstatfs,
    [140] = lx_sys_getpriority,   [141] = lx_sys_setpriority,
    [191] = lx_sys_getxattr,      [192] = lx_sys_lgetxattr,     [193] = lx_sys_fgetxattr,
    [194] = lx_sys_listxattr,     [195] = lx_sys_llistxattr,    [196] = lx_sys_flistxattr,
    [221] = lx_sys_fadvise64,
    [25]  = lx_sys_mremap,
    [332] = lx_sys_statx,
    [436] = lx_sys_close_range,
    [8]   = lx_sys_lseek,
    [17]  = lx_sys_pread64,
    [21]  = lx_sys_access,
    [32]  = lx_sys_dup,
    [33]  = lx_sys_dup2,
    [72]  = lx_sys_fcntl,         [73]  = lx_sys_flock,
    [79]  = lx_sys_getcwd,
    [80]  = lx_sys_chdir,
    [89]  = lx_sys_readlink,
    [217] = lx_sys_getdents64,
    [257] = lx_sys_openat,
    [262] = lx_sys_newfstatat,
    [267] = lx_sys_readlinkat,
    [269] = lx_sys_faccessat,
    [292] = lx_sys_dup3,
    [7]   = lx_sys_poll,
    [13]  = lx_sys_rt_sigaction,
    [14]  = lx_sys_rt_sigprocmask,
    [16]  = lx_sys_ioctl,
    [20]  = lx_sys_writev,
    [40]  = lx_sys_sendfile,      [326] = lx_sys_copy_file_range,
    [253] = lx_sys_inotify_init,  [294] = lx_sys_inotify_init1, [254] = lx_sys_inotify_add_watch, [255] = lx_sys_inotify_rm_watch,
    [203] = lx_sys_zero,          /* sched_setaffinity: CareOS spreads the work itself */
    [39]  = lx_sys_getpid,
    [63]  = lx_sys_uname,
    [96]  = lx_sys_gettimeofday,
    [97]  = lx_sys_getrlimit,
    [102] = lx_sys_getuid,
    [105] = lx_sys_setuid,
    [106] = lx_sys_setgid,
    [104] = lx_sys_getgid,
    [107] = lx_sys_getuid,     /* geteuid */
    [108] = lx_sys_getgid,     /* getegid */
    [110] = lx_sys_getppid,
    [131] = lx_sys_sigaltstack,
    [158] = lx_sys_arch_prctl,
    [186] = lx_sys_gettid,
    [201] = lx_sys_time,
    [218] = lx_sys_set_tid_address,
    [228] = lx_sys_clock_gettime,
    [273] = lx_sys_set_robust_list,
    [302] = lx_sys_prlimit64,
    [318] = lx_sys_getrandom,
    [334] = lx_sys_nosys_quiet, /* rseq: glibc copes without it */
    [439] = lx_sys_faccessat,  /* faccessat2 */
    [60]  = lx_sys_exit,
    [231] = lx_sys_exit_group,
};
