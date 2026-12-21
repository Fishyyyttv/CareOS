/* CareOS kernel/linux/lx_entry.c -- how Linux programs enter the kernel.
 *
 * Linux programs use the `syscall` instruction. The stub below turns it into
 * exactly the frame `int 0x80` would have pushed (vector 0x81) and joins the
 * shared isr_common_stub path, which returns with iretq. That reuses the
 * scheduler, crash isolation and registers_t, and needs no GDT reshuffle
 * (sysret would need user data just below user code; ours is the other way).
 * User tasks only run on the BSP, so one scratch slot for the user rsp is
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
        char b[24];
        serial_write("[linux] unimplemented syscall "); kutoa((u32)nr, b, 10); serial_write(b);
        serial_write(" ("); serial_write(lx_sys_name(nr)); serial_write(") from ");
        serial_write(task_current()->name); serial_write("\n");
    }
    return -LX_ENOSYS;
}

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
    lx_sys_fn fn = nr < LX_NSYS ? lx_table[nr] : 0;
    r->rax = fn ? (u64)fn(r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9) : (u64)lx_enosys(nr);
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
    [234] = lx_sys_tgkill,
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
    [204] = lx_sys_sched_getaffinity,
    [24]  = lx_sys_sched_yield,
    [435] = lx_sys_nosys_quiet,      /* clone3: glibc falls back to clone */
    [57]  = lx_sys_fork,
    [58]  = lx_sys_vfork,
    [59]  = lx_sys_execve,
    [61]  = lx_sys_wait4,
    [247] = lx_sys_waitid,
    [109] = lx_sys_setpgid,
    [111] = lx_sys_pgid,
    [112] = lx_sys_pgid,
    [121] = lx_sys_pgid,
    [124] = lx_sys_pgid,
    [9]   = lx_sys_mmap,
    [10]  = lx_sys_mprotect,
    [11]  = lx_sys_munmap,
    [12]  = lx_sys_brk,
    [28]  = lx_sys_madvise,
    [0]   = lx_sys_read,
    [2]   = lx_sys_open,
    [3]   = lx_sys_close,
    [4]   = lx_sys_stat,
    [5]   = lx_sys_fstat,
    [6]   = lx_sys_lstat,
    [81]  = lx_sys_fchdir,
    [18]  = lx_sys_pwrite64,
    [74]  = lx_sys_fsync,
    [75]  = lx_sys_fsync,      /* fdatasync */
    [76]  = lx_sys_truncate,
    [77]  = lx_sys_ftruncate,
    [82]  = lx_sys_rename,
    [83]  = lx_sys_mkdir,
    [84]  = lx_sys_rmdir,
    [87]  = lx_sys_unlink,
    [88]  = lx_sys_symlink,
    [90]  = lx_sys_chmod,
    [91]  = lx_sys_fchmod,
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
    [72]  = lx_sys_fcntl,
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
    [40]  = lx_sys_nosys_quiet, /* sendfile: callers fall back to read+write */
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
