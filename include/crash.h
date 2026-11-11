#ifndef CAREOS_CRASH_H
#define CAREOS_CRASH_H
/* =============================================================================
 * CareOS - crash.h
 * User-process crash isolation, exit-reason records, cleanup hooks and the
 * kernel panic screen (see kernel/crash.c).
 * ============================================================================= */
#include "kernel.h"

/* POSIX-style signal numbers used as the recorded "exit reason". */
#define CRASH_SIGILL   4
#define CRASH_SIGTRAP  5
#define CRASH_SIGBUS   7
#define CRASH_SIGFPE   8
#define CRASH_SIGSEGV 11
#define CRASH_SIGCHLD 17

/* How a task ended. exit_signal == 0 means a normal exit(status). */
typedef struct {
    u32  tid;            /* task id (tasks[] index + 1) */
    char name[32];
    int  exit_code;      /* 128 + signal for a fault, else the exit status */
    int  exit_signal;    /* 0, SIGSEGV, SIGFPE, SIGILL, SIGBUS, SIGKILL ... */
    u32  vector;         /* CPU exception vector (0xFFFF = none) */
    u64  fault_addr;     /* CR2 for page faults */
    u64  fault_rip;
    u64  err_code;
    u32  parent_id;      /* task that launched it (0 = none) */
    u32  time_ms;
    bool kernel_mode;    /* fault happened inside the kernel (syscall path) */
} crash_info_t;

const char *crash_signal_name(int sig);
int  crash_signal_for_vector(u32 vector);

/* Called from isr_handler. Both are noreturn: the task is torn down. */
__attribute__((noreturn)) void crash_user_fault(registers_t *r);
/* Returns only if the fault is not recoverable (caller then panics). */
void crash_kernel_fault_try_recover(registers_t *r);

/* Full panic: serial + framebuffer panic screen with register dump. r may be NULL. */
__attribute__((noreturn)) void crash_panic(u32 code, const char *msg,
                                           const registers_t *r, u64 caller);

/* Cleanup hooks run (once per task) when a dead user task is reaped. Use them
 * to drop windows, IPC endpoints, notifications etc. owned by the task id. */
typedef void (*crash_cleanup_fn)(u32 tid);
int  crash_cleanup_register(crash_cleanup_fn fn);   /* 0 ok, -1 table full */
void crash_run_cleanup(u32 tid);

/* Ring buffer of the most recent abnormal terminations. */
u32  crash_log_total(void);                         /* total ever recorded */
bool crash_log_get(u32 back, crash_info_t *out);    /* 0 = newest */
void crash_log_record(const crash_info_t *ci);

/* Scheduler-side accessors (kernel/scheduler.c). */
int  task_exit_info(int tid, crash_info_t *out);    /* 0 ok, -1 bad tid */
void task_set_exit_reason(int sig, u32 vector, u64 addr, u64 rip, u64 err, bool kmode);
bool task_consume_sigchld(void);                    /* current task */

/* syscall.c: number of fds a task still has open (for reclaim accounting). */
int  syscall_fd_count(int tid);

#endif
