/* CareOS kernel/linux/lx.h -- the Linux compatibility layer ("personality").
 * Linux programs enter the kernel with `syscall`; CareOS programs keep
 * `int 0x80`. See docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md */
#ifndef CAREOS_LX_H
#define CAREOS_LX_H

#ifdef HOST_TEST
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t i32; typedef int64_t i64;
#define lx_memcpy memcpy
#define lx_memset memset
#else
#include "kernel.h"
#ifndef HOST_TEST
#include "ipc.h"
#endif
#define lx_memcpy kmemcpy
#define lx_memset kmemset
#endif


/* Address-space layout for Linux processes. PML4[0] (0..512 GiB) is the
 * kernel identity map, so nothing Linux may live below LX_USER_MIN. */
#define LX_PIE_BASE   0x0000555555554000ULL
#define LX_STACK_TOP  0x00007ffffffff000ULL
#define LX_STACK_SIZE (8ULL << 20)
#define LX_USER_MIN   0x0000008000000000ULL
#define LX_USER_MAX   0x0000800000000000ULL
/* Programs built for one address, below 4 GB: see lowmap.h. */
#define LX_LOW_SIZE   0x100000000ULL
#define LX_LOW_FIRST  0x10000ULL
#define LX_IMAGE_MAX  (1ULL << 30)          /* total PT_LOAD memsz a program may ask for */

#define LX_PROT_R 1u
#define LX_PROT_W 2u
#define LX_PROT_X 4u

#define LX_E_NOTELF  -1
#define LX_E_CAREOS  -2
#define LX_E_INTERP  -3
#define LX_E_LOWADDR -4
#define LX_E_BAD     -5

/* Linux errno values (returned negated). */
#define LX_EPERM    1
#define LX_ENOENT   2
#define LX_ESRCH    3
#define LX_EINTR    4
#define LX_EIO      5
#define LX_EBADF    9
#define LX_ECHILD  10
#define LX_EAGAIN  11
#define LX_ENOEXEC 8
#define LX_ENOMEM  12
#define LX_EACCES  13
#define LX_EFAULT  14
#define LX_EEXIST  17
#define LX_ENOTDIR 20
#define LX_EISDIR  21
#define LX_EINVAL  22
#define LX_EMFILE  24
#define LX_ENOTTY  25
#define LX_ESPIPE  29
#define LX_EROFS   30
#define LX_EMLINK  31
#define LX_ERANGE  34
#define LX_ENOSYS  38
#define LX_ENODEV  19
#define LX_ENAMETOOLONG 36
#define LX_E2BIG_   7   /* E2BIG */
#define LX_EFBIG   27
#define LX_EBUSY   16
#define LX_EXDEV   18
#define LX_ENOSPC  28
#define LX_ENOTEMPTY 39
#define LX_ESTALE 116
#define LX_ELOOP   40
#define LX_ENODATA 61
#define LX_EOPNOTSUPP 95
#define LX_EAFNOSUPPORT 97
#define LX_ENOTSOCK 88

#define LX_MAX_SEG 16

typedef struct { u64 vaddr, memsz, filesz, offset; u32 prot; } lx_seg_t;
typedef struct {
    u64 base, entry, phdr_vaddr, brk_start;
    u16 phnum, phentsize;
    bool low;                         /* built for an address below 4 GB (lowmap.h) */
    u32 nseg;
    lx_seg_t seg[LX_MAX_SEG];
    char interp[128];                 /* PT_INTERP: the dynamic loader's path, "" if static */
} lx_plan_t;

/* data/size: the file's first bytes (program headers and PT_INTERP must lie in
 * them); segments are checked against file_size. */
typedef struct { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; } __attribute__((packed)) lx_phdr_t;
int  lx_elf_plan(const u8 *data, u64 size, u64 file_size, lx_plan_t *out);              /* ET_DYN at LX_PIE_BASE */
int  lx_elf_plan_base(const u8 *data, u64 size, u64 file_size, u64 base, lx_plan_t *out); /* ET_DYN at base */
bool lx_is_linux_elf(const u8 *data, u64 size);

/* Initial process stack (argc, argv, envp, auxv, strings, AT_RANDOM bytes). */
typedef struct { u64 type, val; } lx_auxv_t;
#define LX_AT_NULL    0
#define LX_AT_RANDOM 25
#define LX_AT_EXECFN 31
u64 lx_stack_need(const char *const *argv, const char *const *envp, u32 naux, const char *execfn);
int lx_stack_build(u8 *img, u64 img_size, u64 top_uva,
                   const char *const *argv, const char *const *envp,
                   const lx_auxv_t *aux, u32 naux, const u8 random16[16],
                   const char *execfn, u64 *out_rsp);


/* Per-process memory regions (lx_mm.c, pure; host-tested). */
#define LX_MM_MAX   65530         /* regions per address space, as Linux allows */
#define LX_MAP_FAIL (~0ULL)
#define LX_REGION_MAYWRITE 0x40000000u  /* region flag: a MAP_SHARED file mapping whose fd was opened O_RDWR */
/* file/foff: a file-backed mapping (an lx_node_t in the kernel) and the file
 * offset of `start`; NULL for anonymous memory. Each region pointing at a file
 * holds a reference to it through file_ref (+1 / -1; may be NULL). */
typedef struct { u64 start, end; u32 prot, flags; void *file; u64 foff; } lx_region_t;
typedef struct { lx_region_t *r; u32 n, cap; u64 mmap_top, brk_start, brk_cur;       /* r moves when it grows: no pointer into it is kept over a change */
                 void (*file_ref)(void *file, int delta); } lx_mm_t;
void lx_mm_reset(lx_mm_t *mm);   /* empty table, mmap_top below the stack (keeps file_ref) */
int  lx_mm_copy(lx_mm_t *dst, const lx_mm_t *src);   /* fork: dst becomes src, file references taken; 0 or -ENOMEM */
u32  lx_mm_first(const lx_mm_t *mm, u64 va);         /* the first region that ends behind va, n if none */
void lx_mm_release(lx_mm_t *mm);                     /* every region goes (no pages are touched) */
u64  lx_mm_pick(lx_mm_t *mm, u64 hint, u64 len, bool fixed);
const lx_region_t *lx_mm_at(const lx_mm_t *mm, u64 va);              /* the region va lies in, or NULL */
/* One CPU runs user tasks, so interrupts off is the lock for an address space:
 * region-table changes, page faults (lx_vm.c resolve) and the fork walk. */
#include "smp.h"
static inline u64 lx_irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void lx_irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

int  lx_mm_insert(lx_mm_t *mm, u64 start, u64 end, u32 prot, u32 flags);
int  lx_mm_insert_file(lx_mm_t *mm, u64 start, u64 end, u32 prot, u32 flags, void *file, u64 foff);
int  lx_mm_remove(lx_mm_t *mm, u64 start, u64 end, void (*unmap)(void *ctx, u64 start, u64 end), void *ctx);
int  lx_mm_protect(lx_mm_t *mm, u64 start, u64 end, u32 prot);

#ifndef HOST_TEST
/* ── Kernel side ──────────────────────────────────────────────────────────── */
#include "lx_vfs.h"
#include "lowmap.h"

/* File descriptors (lx_sys_file.c). */
#define LX_FD_LIMIT 1024              /* RLIMIT_NOFILE */
#define LX_FD_CHUNK 64
#define LX_FD_FREE  0
#define LX_FD_CLAIMED 0xFF   /* fd_alloc took it; its opener fills it (lookups see a free slot) */
#define LX_FD_STDIO 1
#define LX_FD_FILE  2
#define LX_FD_DIR   3
#define LX_FD_PIPE_R 4
#define LX_FD_PIPE_W 5
#define LX_FD_EVENT  6
#define LX_FD_EPOLL  7
#define LX_FD_SOCK   8
#define LX_FD_PTM    9               /* a pseudo-terminal: the end that shows it */
#define LX_FD_PTS    10              /* and the programs' end */
/* obj: the pipe / eventfd / epoll set (lx_pipe.c, lx_poll.c); each fd entry holds a reference. */
/* obj for LX_FD_FILE / LX_FD_DIR: an lx_file_t (lx_vfs.h), shared by dup and fork. */
typedef struct { u8 kind, std; u32 flags; void *obj; } lx_fd_t;

/* Readiness (lx_poll.c). A task waits on an object by joining its queue. */
#define LX_POLLIN   0x001
#define LX_POLLPRI  0x002
#define LX_POLLOUT  0x004
#define LX_POLLERR  0x008
#define LX_POLLHUP  0x010
#define LX_POLLNVAL 0x020
/* in / out count the changes that may have made the object readable / writable;
 * edge-triggered epoll compares them. id tells one object from the next that
 * gets its memory (or its fd number). */
typedef struct { taskset_t tasks; u32 in, out; u64 id; } lx_waitq_t;
void lx_waitq_init(lx_waitq_t *q);
void lx_waitq_add(lx_waitq_t *q);       /* interrupts off for these three */
void lx_waitq_del(lx_waitq_t *q);
void lx_waitq_wake(lx_waitq_t *q);      /* both ways: ends, errors, shutdowns */
void lx_waitq_wake_in(lx_waitq_t *q);   /* something came */
void lx_waitq_wake_out(lx_waitq_t *q);  /* room was made */
lx_waitq_t *lx_obj_waitq(lx_fd_t *x);   /* NULL: always ready */
void lx_block_slice(u32 deadline);      /* sleep <= 20 ms or to deadline; interrupts off */
u32  lx_fd_poll(lx_fd_t *x, bool subscribe);
i64  lx_fd_install(u8 kind, void *obj, u32 flags);      /* new fd holding obj, or -errno */

/* Pipes and eventfds (lx_pipe.c); epoll sets (lx_poll.c). */
typedef struct lx_pipe lx_pipe_t;
typedef struct lx_pty lx_pty_t;         /* lx_pty.c */
void lx_pty_hold(lx_pty_t *p, bool master);
void lx_pty_release(lx_pty_t *p, bool master);
void lx_pty_pin(lx_pty_t *p, bool on);  /* a call is under way */
i64  lx_pty_read(lx_pty_t *p, bool master, u32 flags, u64 ubuf, u64 n);
i64  lx_pty_write(lx_pty_t *p, bool master, u32 flags, u64 ubuf, u64 n);
u32  lx_pty_poll(lx_pty_t *p, bool master, bool sub);
lx_waitq_t *lx_pty_waitq(lx_pty_t *p, bool master);
i64  lx_pty_ioctl(lx_pty_t *p, bool master, u32 req, u64 arg);
i64  lx_pty_open(u32 rdev, u32 flags);  /* 1: no such device of ours */
bool lx_pty_there(u32 n, u32 *uid);
u32  lx_pty_number(const lx_pty_t *p);
void lx_pty_session_over(u32 sid);
/* An eventfd, or a timerfd (timer): then `count` is expiries nobody read yet. */
typedef struct lx_event { u32 refs; bool semaphore; u64 count; lx_waitq_t wq;
                          bool timer, wall, armed; u32 due, every; struct lx_event *tnext; struct lx_inotify *inotify; } lx_event_t;
i64  lx_inotify_take(struct lx_inotify *in, u64 ubuf, u64 n);      /* lx_notify.c: `count` is events nobody read yet */
u32  lx_inotify_unread(struct lx_inotify *in);
void lx_inotify_free(struct lx_inotify *in);
void lx_timer_tick(lx_event_t *e);      /* lx_timer.c; interrupts off for these four */
void lx_timer_forget(lx_event_t *e);
void lx_timer_arm(lx_event_t *e, u32 due);
u32  lx_timer_soonest(u32 until);
lx_pipe_t  *lx_pipe_new(void);
void        lx_pipe_hold(lx_pipe_t *p, bool write_end);
void        lx_pipe_release(lx_pipe_t *p, bool write_end);
lx_event_t *lx_event_new(u64 init, bool semaphore);
void lx_epoll_ref(void *ep, int delta);
void lx_obj_hold(lx_fd_t *x);           /* the entry was copied (dup, fork) */
void lx_obj_release(lx_fd_t *x);        /* the entry goes away (close, exec, exit) */
i64  lx_obj_read(lx_fd_t *x, u64 ubuf, u64 n);
i64  lx_obj_write(lx_fd_t *x, u64 ubuf, u64 n);
u32  lx_obj_poll(lx_fd_t *x, bool subscribe);
void lx_obj_unsubscribe(lx_fd_t *x);
u32  lx_pipe_unread(lx_fd_t *x);
i64  lx_pipe_kio(lx_pipe_t *p, u8 *b, u32 n, bool write);   /* one try with a kernel buffer; read: 0 = over */

/* Memory a guest may take: never so much that fewer than LX_RESERVE_FRAMES
 * stay free for the rest of CareOS (GUI surfaces, network, heap growth). */
#define LX_RESERVE_FRAMES 65536u            /* 256 MiB */
bool lx_oom(void);                     /* none left: end the biggest program (lx_proc.c); true: try again */
#define LX_SIGKILL 9
bool lx_reclaim(u64 frames);           /* give up what the disk also has; is there room now? */
static inline bool lx_can_commit(u64 bytes) {
    u64 free = pmm_free_count(), want = (bytes + 0xFFFULL) >> 12;
    return (free > LX_RESERVE_FRAMES && want <= free - LX_RESERVE_FRAMES) || lx_reclaim(want);
}

/* Address spaces (lx_vm.c): regions + page directory, shared by threads and
 * refcounted. Pages are filled on first touch; every user frame is owned
 * through pageref.h (count = number of address spaces mapping it). */
#define PTE_LX_COW 0x200u             /* software bit: read-only until a write copies it */
typedef struct lx_vm { lx_mm_t mm; pde_t *dir; u32 refs; } lx_vm_t;
lx_vm_t *lx_vm_new(void);
lx_vm_t *lx_vm_get(lx_vm_t *vm);
void     lx_vm_put(lx_vm_t *vm);
u8      *lx_vm_map_new(lx_vm_t *vm, u64 va, bool rw);   /* zeroed owned frame (or the one there); kernel address */
void     lx_vm_unmap(lx_vm_t *vm, u64 start, u64 end);  /* drop the frames there */
void     lx_vm_set_prot(lx_vm_t *vm, u64 va, u64 end, u32 prot); /* present pages follow the region's protection */
bool     lx_fault(registers_t *r, u64 addr, u64 err);   /* page fault in a Linux task: true = resolved */
int      lx_fault_in(u64 addr, u64 len, bool write);    /* before the kernel touches user memory */
lx_vm_t *lx_vm_current(void);
bool     lx_vm_low(lx_vm_t *vm);                      /* it will hold a program with low addresses (lowmap.h); false: no memory */
#define lx_addr(vm, a) low_in((u64)(vm)->dir, (a))     /* as the kernel sees what the program calls a */
#define lx_addr_out(vm, a) low_out((u64)(vm)->dir, (a))
const lx_region_t *lx_vm_region(lx_vm_t *vm, u64 va);  /* what is mapped there, or NULL; interrupts off */
u64     *paging_pte(pde_t *dir, u64 virt);
void     paging_free_user(pde_t *dir, void (*leaf)(u64 pte));

/* Signals (lx_signal.c). Numbers and structures are Linux x86-64's. */
#define LX_NSIG 64
typedef struct { u64 handler, flags, restorer, mask; } lx_sigaction_t;   /* struct kernel_sigaction */
typedef struct lx_sighand { u32 refs; lx_sigaction_t act[LX_NSIG + 1]; } lx_sighand_t;
typedef struct { i32 code; u32 pid, uid; u64 addr; } lx_kinfo_t;          /* what siginfo will carry */

/* Where a run's stdio goes: the caller's input string and output buffer,
 * shared by every process of the run (fork keeps it, exec keeps it). */
typedef struct lx_console { u32 refs; bool log; u32 logged; const char *in; u32 in_len, in_off; char *out; u32 cap, len;
                             bool live, eof; char line[1024]; u32 nline; } lx_console_t;     /* live: a terminal takes the output as it comes and types the input */
lx_console_t *lx_console_new(const char *in, u32 cap);      /* copies in; keeps up to cap - 1 bytes of output */
void lx_console_put(lx_console_t *c);
i64  lx_console_write(lx_console_t *c, u64 ubuf, u64 n);
i64  lx_console_read(lx_console_t *c, u64 ubuf, u64 n);
extern u32 lx_unimpl_count;
i64 lx_sys_statx(u64, u64, u64, u64, u64, u64);
i64 lx_sys_mremap(u64, u64, u64, u64, u64, u64);
i64 lx_sys_statfs(u64, u64, u64, u64, u64, u64);
i64 lx_sys_fstatfs(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_lgetxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_fgetxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_listxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_llistxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_flistxattr(u64, u64, u64, u64, u64, u64);
i64 lx_sys_fadvise64(u64, u64, u64, u64, u64, u64);
i64 lx_sys_close_range(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getsockname(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getgroups(u64, u64, u64, u64, u64, u64);
i64 lx_sys_setgroups(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getpriority(u64, u64, u64, u64, u64, u64);
i64 lx_sys_setpriority(u64, u64, u64, u64, u64, u64);
/* Sockets (lx_sock.c). */
i64 lx_sys_socket(u64, u64, u64, u64, u64, u64);
i64 lx_sys_connect(u64, u64, u64, u64, u64, u64);
i64 lx_sys_accept(u64, u64, u64, u64, u64, u64);
i64 lx_sys_accept4(u64, u64, u64, u64, u64, u64);
i64 lx_sys_sendto(u64, u64, u64, u64, u64, u64);
i64 lx_sys_recvfrom(u64, u64, u64, u64, u64, u64);
i64 lx_sys_sendmsg(u64, u64, u64, u64, u64, u64);
i64 lx_sys_recvmsg(u64, u64, u64, u64, u64, u64);
i64 lx_sys_sendmmsg(u64, u64, u64, u64, u64, u64);
i64 lx_sys_recvmmsg(u64, u64, u64, u64, u64, u64);
i64 lx_sys_shutdown(u64, u64, u64, u64, u64, u64);
i64 lx_sys_bind(u64, u64, u64, u64, u64, u64);
i64 lx_sys_listen(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getpeername(u64, u64, u64, u64, u64, u64);
i64 lx_sys_socketpair(u64, u64, u64, u64, u64, u64);
i64 lx_sys_setsockopt(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getsockopt(u64, u64, u64, u64, u64, u64);
i64 lx_sys_readv(u64, u64, u64, u64, u64, u64);
i64 lx_sys_timerfd_create(u64, u64, u64, u64, u64, u64);
i64 lx_sys_timerfd_settime(u64, u64, u64, u64, u64, u64);
i64 lx_sys_timerfd_gettime(u64, u64, u64, u64, u64, u64);
i64 lx_sys_alarm(u64, u64, u64, u64, u64, u64);
i64 lx_sys_setitimer(u64, u64, u64, u64, u64, u64);
i64 lx_sys_getitimer(u64, u64, u64, u64, u64, u64);
i64 lx_sys_memfd_create(u64, u64, u64, u64, u64, u64);
i64 lx_sys_fallocate(u64, u64, u64, u64, u64, u64);
i64 lx_sys_flock(u64, u64, u64, u64, u64, u64);
i64 lx_sys_link(u64, u64, u64, u64, u64, u64);
i64 lx_sys_linkat(u64, u64, u64, u64, u64, u64);
i64 lx_sys_readahead(u64, u64, u64, u64, u64, u64);
i64  lx_console_kwrite(lx_console_t *c, const void *kbuf, u64 n);
i64  lx_console_kread(lx_console_t *c, void *kbuf, u64 n);

#define LX_PS_ALIVE  0
#define LX_PS_ZOMBIE 1
#define LX_REGION_BRK 0x80000000u     /* region flag: the heap (no Linux MAP_* bit) */

/* A Linux process: what its threads share. */
typedef struct lx_proc {
    u32 refs;                         /* threads, the process table, waiters */
    u32 pid, ppid;                    /* pid = task id of its first thread */
    u32 pgid, sid;                    /* its process group and its session */
    u8  state;                        /* LX_PS_* */
    bool root;                        /* started by linux_run: it collects the status */
    u32 session;                      /* the run it belongs to (lx_run.c), as its parent's */
    bool apart;                       /* it, or whoever it comes from, went its own way (setsid): may outlive the program that began the run */
    bool shows;                       /* it came to the desktop's display */
    bool alarm_on; u32 alarm_due, alarm_every;   /* alarm, setitimer */
    bool vfork_done;                  /* exec or exit happened (vfork parent waits) */
    u32 nthreads;
    u32 status;                       /* wait status word once a zombie */
    bool group_set; u32 group_word;   /* exit_group / fatal signal: the whole process's status */
    lx_console_t *con;
    char exe[LX_PATH_MAX];            /* canonical guest path of the program */
    lx_vm_t *vm;                      /* regions, brk, page directory */
    lx_sighand_t *sighand;
    u64 pending;                      /* process-directed signals */
    lx_kinfo_t info[LX_NSIG + 1];
    lx_fd_t *fdc[LX_FD_LIMIT / LX_FD_CHUNK];   /* fd n is fdc[n/64][n%64]; chunks never move */
    char cwd[LX_PATH_MAX];            /* canonical guest path */
    u64 cwd_dev, cwd_ino;             /* the directory it named at chdir (0: not checked) */
    u32 umask;
    char cmdline[256]; u16 cmdlen;    /* argv, NUL-separated (truncated): /proc/<pid>/cmdline */
} lx_proc_t;

/* A CareOS task running Linux code (task_lx() points here). */
typedef struct lx_thread {
    lx_proc_t *proc;
    u64 sigmask, pending;             /* blocked; thread-directed pending */
    u64 saved_mask; bool restore_mask;/* rt_sigsuspend: mask to put back after the handler */
    u64 alt_sp, alt_size; u32 alt_flags;
    lx_kinfo_t info[LX_NSIG + 1];
    registers_t *frame;               /* the syscall in progress (rt_sigreturn rewrites it) */
    u32 faults;                       /* page faults in progress: they may hold the disk */
    u64 sys_nr;                       /* its number, for SA_RESTART */
    u32 exit_word; bool exit_set;     /* wait status this thread ends the process with */
    u64 clear_child_tid;              /* CLONE_CHILD_CLEARTID / set_tid_address */
    u64 robust_head;                  /* set_robust_list */
    char comm[16];                    /* prctl(PR_SET_NAME) */
    volatile u8 doomed;               /* killed inside a syscall: unwinds, then ends at syscall exit */
} lx_thread_t;

/* Processes (lx_proc.c). */
u32  lx_vm_own(lx_vm_t *vm);          /* pages its end would give back */
int  lx_clone(registers_t *r, u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls);
void lx_reap_dead(void);              /* collect dead Linux tasks; turn processes into zombies */
void lx_proc_register(lx_proc_t *p);  /* into the process table */
void lx_run_end(u32 session);         /* kill and reap every process of a run */
void lx_run_shed(u32 session);        /* the same, but for those that went their own way */
bool lx_run_left(u32 session, lx_proc_t **shows);     /* is one of those alive? *shows: held, one that is on the display, or 0 */
bool lx_procs_left(void);             /* any Linux process or thread at all */
u32  lx_alarms_tick(u32 until);       /* linuxd: send what is due; the next expiry or `until` */
u32  lx_alarm_tick(lx_proc_t *p, u32 until);
bool lx_node_shared_rw(lx_node_t *n); /* some process has it mapped shared and writable */
lx_vm_t *lx_vm_fork(lx_vm_t *parent); /* copy-on-write copy */
int  lx_vm_copy_out(lx_vm_t *vm, u64 uaddr, const void *src, u32 len);   /* into another address space */
int  lx_image_build(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp,
                    u32 uid, lx_vm_t **vm_out, u64 *entry, u64 *rsp);
int  lx_exec_lookup(u64 upath, char *abs, lx_node_t **out);   /* execve: walk + x check; *out held */
void lx_fd_close_on_exec(lx_proc_t *p);
int  lx_fd_copy(lx_proc_t *dst, const lx_proc_t *src);   /* fork: 0 or -ENOMEM */
void lx_fd_free(lx_proc_t *p);
void lx_thread_kill(int slot);        /* end a Linux thread: now in user mode, at syscall exit otherwise */
__attribute__((noreturn)) void lx_doomed_exit(void);
void lx_crash_note(registers_t *r, int sig, u64 addr);     /* lx_crash.c: interrupts off */
void lx_crash_died(u32 pid, int sig);
void lx_crash_oom(const lx_proc_t *v, u32 mb);             /* likewise */
void lx_crash_left(u32 pid, u32 code);                     /* it ends by itself */
void lx_crash_output(const char *t, u32 n);
void lx_crash_write(const char *home, u32 uid, u32 gid);
void lx_group_exit(u32 word);         /* end every other thread of this process; the caller exits next */
__attribute__((noreturn)) void lx_thread_exit(u32 code);
lx_proc_t *lx_proc_find(u32 pid);
u32  lx_signal_group(u32 pgid, int sig);            /* from the kernel, to every process of the group: how many (sig 0: only count) */
bool lx_group_there(u32 pgid);
lx_proc_t *lx_proc_get(u32 pid);                   /* held (lx_proc_put), or NULL */
u32  lx_proc_pids(u32 *out, u32 max);              /* live processes, ascending */
void lx_proc_set_cmdline(lx_proc_t *p, const char *const *argv);
u64  lx_vm_rss_pages(lx_vm_t *vm);                  /* present user pages */

/* Futexes (lx_futex.c). */
int  lx_futex_wake(lx_vm_t *vm, u64 uaddr, u32 n);
void lx_futex_forget(int task_idx);
u64  lx_realtime_ms(void);

lx_thread_t *lx_thread_current(void);
lx_proc_t   *lx_proc_current(void);
lx_proc_t   *lx_proc_new(void);       /* refs 1, fresh sighand, no vm */
void         lx_proc_put(lx_proc_t *p);

void lx_signal_send_thread(lx_thread_t *t, int sig, const lx_kinfo_t *info);
int  lx_signal_send_proc(lx_proc_t *p, int sig, const lx_kinfo_t *info);
void lx_signal_deliver(registers_t *r);                 /* on the way back to ring 3 */
bool lx_signal_fault(registers_t *r, int sig, i32 code, u64 addr);  /* false: default action (kill) */
bool lx_signal_pending_interrupts(void);                 /* for -EINTR in blocking calls */
#define LX_ERESTARTSYS 512                               /* internal: restart if SA_RESTART */

#define LX_NSYS 440
typedef i64 (*lx_sys_fn)(u64, u64, u64, u64, u64, u64);
extern const lx_sys_fn lx_table[LX_NSYS];
const char *lx_sys_name(u64 nr);

void lx_init(void);
/* Loads with interrupts on; ready(tid, ctx) runs with them off, before the task can run. */
#define LX_SCRIPT_DEEP 4
#define LX_SCRIPT_MORE (LX_SCRIPT_DEEP * 2)
int  lx_script(const cred_t *c, struct lx_node **f, char *path, const char **av, char **keep);
int  lx_exec_vfs(lx_node_t *f, const char *path, const char *const *argv, const char *const *envp, int session,
                 lx_console_t *con, void (*ready)(int tid, void *ctx), void *ctx);
int  linux_run(const char *path, int argc, char **argv, const char *input, char *out, u32 cap);
/* Start a program that goes on by itself: 0 and *session, or what linux_run
 * returns when it cannot start. env: more NAME=value, NULL-terminated, or NULL. */
int  linux_start(const char *name, int argc, char **argv, const char *const *env, u32 *session);
bool linux_session_alive(u32 session);
void linux_session_kill(u32 session);         /* returns at once; linuxd does it */
void linux_kill_all(void);                    /* the user logs out: returns when all are gone */
u32  linux_session_of(u32 pid);               /* 0: no such process */
/* A program in the terminal: its output as it comes, what is typed goes to it. */
typedef struct { u32 session; struct lx_console *con; struct lx_proc *root; } lx_job_t;
int  linux_job_start(lx_job_t *j, fs_node_t *cwd, int argc, char **argv, bool admin);      /* 0 or a Linux error */
u32  linux_job_read(lx_job_t *j, char *buf, u32 cap);
bool linux_job_type(lx_job_t *j, const char *s, u32 n, bool eof);                          /* false: it has not read the last yet */
bool linux_job_over(const lx_job_t *j, int *code);
bool linux_job_window(const lx_job_t *j);                                                  /* it opened one: goes on by itself */
void linux_job_drop(lx_job_t *j, bool stop);                                               /* the terminal is done with it */
bool linux_job_waiting(const lx_job_t *j);                                                 /* output is there still */
bool linux_program_there(const char *name);
bool lxk_disk(void);                                                                      /* the Linux disk is there */
void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap);
void linux_selftest(void);
const char *lx_exec_error(int code);

/* Syscall groups (lx_sys_*.c). */
i64 lx_sys_exit(u64 code, u64, u64, u64, u64, u64);
i64 lx_sys_write(u64 fd, u64 buf, u64 n, u64, u64, u64);
i64 lx_sys_brk(u64, u64, u64, u64, u64, u64);
i64 lx_sys_mmap(u64, u64, u64, u64, u64, u64);
i64 lx_sys_munmap(u64, u64, u64, u64, u64, u64);
i64 lx_sys_mprotect(u64, u64, u64, u64, u64, u64);
i64 lx_sys_madvise(u64, u64, u64, u64, u64, u64);
#define LX_SYS(name) i64 name(u64, u64, u64, u64, u64, u64)
LX_SYS(lx_sys_mlock); LX_SYS(lx_sys_mlockall); LX_SYS(lx_sys_munlockall);
LX_SYS(lx_sys_getpid); LX_SYS(lx_sys_getppid); LX_SYS(lx_sys_getuid); LX_SYS(lx_sys_getgid);
LX_SYS(lx_sys_zero); LX_SYS(lx_sys_nosys_quiet); LX_SYS(lx_sys_arch_prctl); LX_SYS(lx_sys_set_tid_address);
LX_SYS(lx_sys_prlimit64); LX_SYS(lx_sys_getrlimit); LX_SYS(lx_sys_getrandom); LX_SYS(lx_sys_inotify_init); LX_SYS(lx_sys_inotify_init1); LX_SYS(lx_sys_inotify_add_watch); LX_SYS(lx_sys_inotify_rm_watch); LX_SYS(lx_sys_sendfile); LX_SYS(lx_sys_copy_file_range); LX_SYS(lx_sys_uname);
LX_SYS(lx_sys_getresuid); LX_SYS(lx_sys_getresgid); LX_SYS(lx_sys_clock_getres); LX_SYS(lx_sys_getrusage);
LX_SYS(lx_sys_sched_getparam); LX_SYS(lx_sys_sched_prio_max); LX_SYS(lx_sys_sched_prio_min);
void lx_vdso_init(void); u64 lx_vdso_map(lx_vm_t *vm); const char *lx_vdso_name(lx_vm_t *vm, u64 va);
LX_SYS(lx_sys_clock_gettime); LX_SYS(lx_sys_gettimeofday); LX_SYS(lx_sys_time);
LX_SYS(lx_sys_rt_sigaction); LX_SYS(lx_sys_rt_sigprocmask); LX_SYS(lx_sys_sigaltstack);
LX_SYS(lx_sys_read); LX_SYS(lx_sys_writev); LX_SYS(lx_sys_ioctl); LX_SYS(lx_sys_poll);
LX_SYS(lx_sys_ppoll); LX_SYS(lx_sys_select); LX_SYS(lx_sys_pselect6); LX_SYS(lx_sys_pipe); LX_SYS(lx_sys_pipe2);
LX_SYS(lx_sys_epoll_create); LX_SYS(lx_sys_epoll_create1); LX_SYS(lx_sys_epoll_ctl); LX_SYS(lx_sys_epoll_wait);
LX_SYS(lx_sys_epoll_pwait); LX_SYS(lx_sys_eventfd); LX_SYS(lx_sys_eventfd2); LX_SYS(lx_sys_nanosleep);
LX_SYS(lx_sys_clock_nanosleep); LX_SYS(lx_sys_pause); LX_SYS(lx_sys_prctl);
LX_SYS(lx_sys_open); LX_SYS(lx_sys_openat); LX_SYS(lx_sys_close); LX_SYS(lx_sys_dup); LX_SYS(lx_sys_dup2);
LX_SYS(lx_sys_dup3); LX_SYS(lx_sys_fcntl); LX_SYS(lx_sys_pread64); LX_SYS(lx_sys_lseek); LX_SYS(lx_sys_fstat);
LX_SYS(lx_sys_newfstatat); LX_SYS(lx_sys_stat); LX_SYS(lx_sys_lstat); LX_SYS(lx_sys_fchdir);
LX_SYS(lx_sys_pwrite64); LX_SYS(lx_sys_preadv); LX_SYS(lx_sys_getcpu); LX_SYS(lx_sys_pwritev); LX_SYS(lx_sys_chown); LX_SYS(lx_sys_lchown); LX_SYS(lx_sys_fchown); LX_SYS(lx_sys_fchownat); LX_SYS(lx_sys_fsync); LX_SYS(lx_sys_sync); LX_SYS(lx_sys_msync); LX_SYS(lx_sys_truncate); LX_SYS(lx_sys_ftruncate);
LX_SYS(lx_sys_rename); LX_SYS(lx_sys_renameat); LX_SYS(lx_sys_renameat2); LX_SYS(lx_sys_mkdir); LX_SYS(lx_sys_mkdirat);
LX_SYS(lx_sys_rmdir); LX_SYS(lx_sys_unlink); LX_SYS(lx_sys_unlinkat); LX_SYS(lx_sys_symlink); LX_SYS(lx_sys_symlinkat);
LX_SYS(lx_sys_chmod); LX_SYS(lx_sys_fchmod); LX_SYS(lx_sys_fchmodat); LX_SYS(lx_sys_utimensat); LX_SYS(lx_sys_umask);
i64  lx_file_write(u64 fd, u64 buf, u64 n);   /* write(2) to a regular file */ LX_SYS(lx_sys_getdents64); LX_SYS(lx_sys_getcwd);
LX_SYS(lx_sys_chdir); LX_SYS(lx_sys_faccessat); LX_SYS(lx_sys_access); LX_SYS(lx_sys_readlinkat); LX_SYS(lx_sys_readlink);
LX_SYS(lx_sys_setuid); LX_SYS(lx_sys_setgid); LX_SYS(lx_sys_sysinfo);
LX_SYS(lx_sys_rt_sigreturn); LX_SYS(lx_sys_rt_sigpending); LX_SYS(lx_sys_rt_sigsuspend); LX_SYS(lx_sys_kill);
LX_SYS(lx_sys_tkill); LX_SYS(lx_sys_tgkill); LX_SYS(lx_sys_rt_tgsigqueueinfo); LX_SYS(lx_sys_rt_sigqueueinfo);
LX_SYS(lx_sys_clone); LX_SYS(lx_sys_fork); LX_SYS(lx_sys_vfork); LX_SYS(lx_sys_execve); LX_SYS(lx_sys_wait4);
LX_SYS(lx_sys_waitid); LX_SYS(lx_sys_gettid); LX_SYS(lx_sys_pgid); LX_SYS(lx_sys_setpgid); LX_SYS(lx_sys_own_pgid); LX_SYS(lx_sys_getsid); LX_SYS(lx_sys_setsid); LX_SYS(lx_sys_creat); LX_SYS(lx_sys_capget); LX_SYS(lx_sys_capset);
LX_SYS(lx_sys_futex); LX_SYS(lx_sys_exit_group); LX_SYS(lx_sys_set_robust_list); LX_SYS(lx_sys_sched_getaffinity);
LX_SYS(lx_sys_sched_yield);
lx_fd_t *lx_fd_get(u64 fd);
void lx_fd_init(lx_proc_t *p);
i64  lx_file_read(u64 fd, u64 buf, u64 n);

/* From kernel/syscall.c */
i32 syscall_user_write(u32 fd, const char *ubuf, u32 n);
i32 syscall_user_read(u32 fd, char *ubuf, u32 n);
void syscall_prepare(int tid, const char *input, char *out, u32 cap, const char *home);
#endif

#endif
