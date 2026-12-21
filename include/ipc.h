/* =============================================================================
 * CareOS - include/ipc.h
 * Inter-process communication: pipes, message queues, local sockets, shared
 * memory, publish/subscribe event bus, signals, spawn/wait.
 *
 * Everything runs on the single CPU with interrupts disabled around state
 * changes (the same lock the rest of the kernel uses). Blocking is done with
 * wait queues on top of the scheduler's TASK_BLOCKED state, with optional
 * timeouts. All objects live in static pools: nothing here allocates from the
 * heap, so cleanup is safe from interrupt context (SIGKILL path).
 * ============================================================================= */
#ifndef CAREOS_IPC_H
#define CAREOS_IPC_H
#include "kernel.h"

/* errno-style codes (returned negated) */
#define IPC_EPERM        1
#define IPC_ENOENT       2
#define IPC_EINTR        4
#define IPC_EBADF        9
#define IPC_ECHILD      10
#define IPC_EAGAIN      11
#define IPC_ENOMEM      12
#define IPC_EFAULT      14
#define IPC_EEXIST      17
#define IPC_EINVAL      22
#define IPC_EMFILE      24
#define IPC_EPIPE       32
#define IPC_EMSGSIZE    90
#define IPC_EADDRINUSE  98
#define IPC_ENOTCONN   107
#define IPC_ETIMEDOUT  110
#define IPC_ECONNREFUSED 111
#define IPC_ENOTSUP     95

/* timeout argument: 0 = never block (poll), IPC_FOREVER = block indefinitely */
#define IPC_FOREVER 0xFFFFFFFFu

/* Multiplexed syscall: SYS_IPC (nr 21), op in rbx, args in rcx,rdx,rsi,rdi. */
enum {
    IPC_PIPE = 1,        /* (int fds[2]) */
    IPC_FD_NONBLOCK = 2, /* (fd, on) */
    IPC_MQ_OPEN = 10,    /* (name, create) -> qid */
    IPC_MQ_SEND = 11,    /* (qid, ipc_msg_t*, timeout_ms) */
    IPC_MQ_RECV = 12,    /* (qid, ipc_msg_t*, wanted_type, timeout_ms) */
    IPC_MQ_CLOSE = 13,   /* (qid) */
    IPC_MQ_UNLINK = 14,  /* (name) */
    IPC_SOCKET = 20,     /* () -> fd */
    IPC_BIND = 21,       /* (fd, name) */
    IPC_LISTEN = 22,     /* (fd) */
    IPC_ACCEPT = 23,     /* (fd, timeout_ms) -> fd */
    IPC_CONNECT = 24,    /* (name, timeout_ms) -> fd */
    IPC_SOCKETPAIR = 25, /* (int fds[2]) */
    IPC_SHM_OPEN = 30,   /* (name, pages) -> id; pages==0 opens existing */
    IPC_SHM_ATTACH = 31, /* (id) -> user address */
    IPC_SHM_DETACH = 32, /* (id) */
    IPC_SHM_UNLINK = 33, /* (name) */
    IPC_BUS_SUB = 40,    /* (pattern) -> sub id */
    IPC_BUS_UNSUB = 41,  /* (sub) */
    IPC_BUS_PUB = 42,    /* (topic, data, len) -> deliveries */
    IPC_BUS_RECV = 43,   /* (sub, ipc_event_t*, timeout_ms) */
    IPC_KILL = 50,       /* (pid, sig) */
    IPC_SIGPENDING = 51, /* (clear_mask) -> pending mask (before clearing) */
    IPC_SIGWAIT = 52,    /* (mask, timeout_ms) -> signal number */
    IPC_SPAWN = 60,      /* (path, stdin_fd, stdout_fd) -> pid */
    IPC_WAIT = 61,       /* (pid, timeout_ms) -> exit status */
    IPC_STAT = 70        /* (which) -> objects in use: 0 pipes 1 mq 2 sock 3 shm 4 bus subs */
};

/* Fd kinds stored in the per-process fd table (0 = ordinary file/stdio). */
enum { IPC_K_NONE = 0, IPC_K_PIPE_R = 1, IPC_K_PIPE_W = 2, IPC_K_SOCK = 3 };

#define IPC_NAME_MAX   32
#define IPC_MSG_DATA  240
#define IPC_EVENT_DATA 96

typedef struct { u64 type; u32 len; u32 pad; u8 data[IPC_MSG_DATA]; } ipc_msg_t;   /* 256 B */
typedef struct {
    char topic[IPC_NAME_MAX];
    u32  len, sender, seq;
    u8   data[IPC_EVENT_DATA];
} ipc_event_t;

#define IPC_BUS_OP_PUBLISH   1
#define IPC_BUS_OP_SUBSCRIBE 2
/* Permission hook: return 0 to allow, or a positive errno (usually IPC_EPERM). */
typedef int (*ipc_bus_policy_t)(int task_idx, bool kernel_caller, const char *topic, int op);
void ipc_bus_set_policy(ipc_bus_policy_t fn);   /* NULL restores the default policy */

/* -- wait queues ---------------------------------------------------------- */
/* A set of task slots (one bit per slot). */
typedef struct { u64 m[MAX_TASKS / 64]; } taskset_t;
static inline void ts_add(taskset_t *s, u32 i) { s->m[i >> 6] |= 1ULL << (i & 63); }
static inline void ts_del(taskset_t *s, u32 i) { s->m[i >> 6] &= ~(1ULL << (i & 63)); }
static inline bool ts_has(const taskset_t *s, u32 i) { return (s->m[i >> 6] >> (i & 63)) & 1; }
static inline bool ts_empty(const taskset_t *s) {
    for (u32 w = 0; w < MAX_TASKS / 64; w++) if (s->m[w]) return false;
    return true;
}
typedef struct { taskset_t waiting; } wq_t;     /* the task slots parked on it */
void wq_wake_all(wq_t *q);

/* -- kernel-level API (used by the syscall layer and by kernel tasks) ----- */
int  ipc_pipe_new(void);                                   /* obj, 1 reader + 1 writer */
int  ipc_pipe_read(int p, void *buf, u32 n, u32 timeout);  /* >0 bytes, 0 EOF, <0 err */
int  ipc_pipe_write(int p, const void *buf, u32 n, u32 timeout);
void ipc_pipe_end_close(int p, bool write_end);

int  ipc_mq_open(const char *name, bool create);
int  ipc_mq_send(int q, const ipc_msg_t *m, u32 timeout);
int  ipc_mq_recv(int q, ipc_msg_t *m, i64 wanted_type, u32 timeout);
int  ipc_mq_close(int q);
int  ipc_mq_unlink(const char *name);

int  ipc_sock_new(void);
int  ipc_sock_bind(int s, const char *name);
int  ipc_sock_listen(int s);
int  ipc_sock_accept(int s, u32 timeout);
int  ipc_sock_connect(const char *name, u32 timeout);
int  ipc_sock_pair(int *a, int *b);
int  ipc_sock_read(int s, void *buf, u32 n, u32 timeout);
int  ipc_sock_write(int s, const void *buf, u32 n, u32 timeout);
void ipc_sock_unref(int s);

int   ipc_shm_open(const char *name, u32 pages);
void *ipc_shm_kptr(int id);                 /* kernel-side pointer to the first page */
u64   ipc_shm_attach(int id);               /* current (user) task: map; returns address */
int   ipc_shm_detach(int id);
int   ipc_shm_unlink(const char *name);

int  ipc_bus_subscribe(const char *pattern);
int  ipc_bus_unsubscribe(int sub);
int  ipc_bus_publish(const char *topic, const void *data, u32 len);  /* caller = current task */
int  ipc_bus_recv(int sub, ipc_event_t *ev, u32 timeout);

int  ipc_kill(int pid, int sig);
u32  ipc_sigpending(u32 clear_mask);
int  ipc_sigwait(u32 mask, u32 timeout);
int  ipc_spawn(const char *path, int in_fd, int out_fd);
int  ipc_wait(int pid, u32 timeout);
u32  ipc_stat(int which);

/* fd glue (called from syscall.c) */
int  ipc_fd_read(u8 kind, int obj, bool nb, void *buf, u32 n);
int  ipc_fd_write(u8 kind, int obj, bool nb, const void *buf, u32 n);
void ipc_fd_release(u8 kind, int obj);
void ipc_fd_ref(u8 kind, int obj);

i64  ipc_syscall(u64 op, u64 a, u64 b, u64 c, u64 d);

/* Provided by syscall.c */
int  syscall_fd_install(u8 kind, int obj);
bool syscall_fd_lookup(u32 fd, u8 *kind, int *obj, bool *nonblock);
void syscall_fd_set_nonblock(u32 fd, bool nb);
void syscall_task_exit_cleanup(int idx);
int  syscall_spawn_prepare(int child_idx, int parent_idx, int in_fd, int out_fd);
bool syscall_home_of(int idx, char *out, u32 cap);
int  copy_str_from_user_k(char *dst, const char *user_src, u32 max);

/* Boot-time self test (cmdline "ipc-selftest"); see tests/ipc_smoke.c */
void ipc_note_cmdline(const char *cmd);
bool ipc_test_requested(void);
void ipc_selftest(void);

#endif
