#ifndef CARE_IPC_H
#define CARE_IPC_H
/* CareOS SDK: inter-process communication (syscall 21, multiplexed).
 * Pipes and local sockets are ordinary file descriptors: use care_read,
 * care_write and care_close on them. Timeouts are in milliseconds:
 * 0 = poll (never block), CARE_FOREVER = block until ready.
 * All functions return a negative errno-style value on failure. */
#include "care.h"

#define CARE_FOREVER 0xFFFFFFFFu

static inline long care_call5(long n, long a, long b, long c, long d, long e) {
    __asm__ volatile ("int $0x80" : "+a"(n) : "b"(a), "c"(b), "d"(c), "S"(d), "D"(e) : "memory", "cc");
    return n;
}
static inline long care_ipc(long op, long a, long b, long c, long d) {
    return care_call5(21, op, a, b, c, d);
}

/* errno values (returned negated) */
/* The common ones (EPERM ENOENT EBADF ENOMEM EFAULT EINVAL EMFILE) are macros in
 * careos_abi.h; only the IPC-specific ones are defined here. */
enum { CARE_EINTR = 4, CARE_ECHILD = 10, CARE_EAGAIN = 11, CARE_EEXIST = 17,
       CARE_EPIPE = 32, CARE_EMSGSIZE = 90, CARE_EADDRINUSE = 98,
       CARE_ENOTCONN = 107, CARE_ETIMEDOUT = 110, CARE_ECONNREFUSED = 111 };

/* signals */
enum { CARE_SIGINT = 2, CARE_SIGKILL = 9, CARE_SIGUSR1 = 10, CARE_SIGUSR2 = 12, CARE_SIGTERM = 15 };

typedef struct { unsigned long type; unsigned len; unsigned pad; unsigned char data[240]; } care_msg_t;
typedef struct { char topic[32]; unsigned len, sender, seq; unsigned char data[96]; } care_event_t;

/* pipes: fds[0] read end, fds[1] write end. read returns 0 at EOF (all writers closed);
 * write returns -CARE_EPIPE once all readers are closed. */
static inline int care_pipe(int fds[2]) { return (int)care_ipc(1, (long)fds, 0, 0, 0); }
static inline int care_set_nonblock(int fd, int on) { return (int)care_ipc(2, fd, on, 0, 0); }

/* message queues (named, 16 deep, 240-byte payloads, typed receive) */
static inline int care_mq_open(const char *name, int create) { return (int)care_ipc(10, (long)name, create, 0, 0); }
static inline int care_mq_send(int q, const care_msg_t *m, unsigned timeout) { return (int)care_ipc(11, q, (long)m, timeout, 0); }
/* wanted_type 0 = oldest message of any type */
static inline int care_mq_recv(int q, care_msg_t *m, int wanted_type, unsigned timeout) { return (int)care_ipc(12, q, (long)m, wanted_type, timeout); }
static inline int care_mq_close(int q) { return (int)care_ipc(13, q, 0, 0, 0); }
static inline int care_mq_unlink(const char *name) { return (int)care_ipc(14, (long)name, 0, 0, 0); }

/* local stream sockets (named by a string, not a path) */
static inline int care_socket(void) { return (int)care_ipc(20, 0, 0, 0, 0); }
static inline int care_bind(int fd, const char *name) { return (int)care_ipc(21, fd, (long)name, 0, 0); }
static inline int care_listen(int fd) { return (int)care_ipc(22, fd, 0, 0, 0); }
static inline int care_accept(int fd, unsigned timeout) { return (int)care_ipc(23, fd, timeout, 0, 0); }
static inline int care_connect(const char *name, unsigned timeout) { return (int)care_ipc(24, (long)name, timeout, 0, 0); }
static inline int care_socketpair(int fds[2]) { return (int)care_ipc(25, (long)fds, 0, 0, 0); }

/* shared memory: every process sees a segment at the same fixed address */
static inline int care_shm_open(const char *name, unsigned pages) { return (int)care_ipc(30, (long)name, pages, 0, 0); }
static inline void *care_shm_attach(int id) { long r = care_ipc(31, id, 0, 0, 0); return r > 0 ? (void *)r : (void *)0; }
static inline int care_shm_detach(int id) { return (int)care_ipc(32, id, 0, 0, 0); }
static inline int care_shm_unlink(const char *name) { return (int)care_ipc(33, (long)name, 0, 0, 0); }

/* event bus: topics are dotted names; a subscription pattern may end in '*' */
static inline int care_bus_subscribe(const char *pattern) { return (int)care_ipc(40, (long)pattern, 0, 0, 0); }
static inline int care_bus_unsubscribe(int sub) { return (int)care_ipc(41, sub, 0, 0, 0); }
/* returns the number of subscribers the event was delivered to */
static inline int care_bus_publish(const char *topic, const void *data, unsigned len) { return (int)care_ipc(42, (long)topic, (long)data, len, 0); }
static inline int care_bus_recv(int sub, care_event_t *ev, unsigned timeout) { return (int)care_ipc(43, sub, (long)ev, timeout, 0); }

/* signals and processes */
static inline int care_kill(int pid, int sig) { return (int)care_ipc(50, pid, sig, 0, 0); }
static inline unsigned care_sigpending(unsigned clear_mask) { return (unsigned)care_ipc(51, clear_mask, 0, 0, 0); }
static inline int care_sigwait(unsigned mask, unsigned timeout) { return (int)care_ipc(52, mask, timeout, 0, 0); }
/* start a program, optionally with stdin/stdout wired to pipe/socket fds (-1 = default) */
static inline int care_spawn(const char *path, int stdin_fd, int stdout_fd) { return (int)care_ipc(60, (long)path, stdin_fd, stdout_fd, 0); }
static inline int care_wait(int pid, unsigned timeout) { return (int)care_ipc(61, pid, timeout, 0, 0); }
/* objects in use: 0 pipes, 1 queues, 2 sockets, 3 shm segments, 4 bus subscriptions */
static inline unsigned care_ipc_stat(int which) { return (unsigned)care_ipc(70, which, 0, 0, 0); }

#ifdef CARE_POSIX_NAMES            /* thin libc-style aliases */
#define pipe(f)          care_pipe(f)
#define kill(p, s)       care_kill((p), (s))
#define socketpair(f)    care_socketpair(f)
#define waitpid(p)       care_wait((p), CARE_FOREVER)
#endif
#endif
