/* CareOS kernel/linux/lx_sock.h -- sockets as Linux programs see them.
 *
 * lx_sock.c owns the system calls: descriptors, user memory, blocking, options
 * and control messages. A family (lx_sock_unix.c, lx_sock_inet.c) supplies the
 * operations below; each is one try with kernel buffers, runs with interrupts
 * off, and says -EAGAIN when it would have to wait. */
#ifndef CAREOS_LX_SOCK_H
#define CAREOS_LX_SOCK_H
#include "lx.h"

#define LX_AF_UNIX 1
#define LX_AF_INET 2
#define LX_AF_NETLINK 16
#define LX_SOCK_STREAM    1
#define LX_SOCK_DGRAM     2
#define LX_SOCK_SEQPACKET 5

#define LX_EPIPE           32
#define LX_EDESTADDRREQ    89
#define LX_EMSGSIZE        90
#define LX_EPROTOTYPE      91
#define LX_ENOPROTOOPT     92
#define LX_EPROTONOSUPPORT 93
#define LX_ESOCKTNOSUPPORT 94
#define LX_EADDRINUSE      98
#define LX_EADDRNOTAVAIL   99
#define LX_ECONNRESET     104
#define LX_ENOBUFS        105
#define LX_EISCONN        106
#define LX_ENOTCONN       107
#define LX_ETIMEDOUT      110
#define LX_ECONNREFUSED   111
#define LX_EALREADY       114
#define LX_EINPROGRESS    115
#define LX_POLLRDHUP 0x2000

#define LX_SA_MAX 128                         /* struct sockaddr_storage */
#define LX_SOCK_CHUNK 32768u                  /* a stream call moves its data in pieces of this */
#define LX_SOCK_BUF   212992u                 /* Linux's default buffer size */

typedef struct lx_sock lx_sock_t;
typedef struct { u32 pid, uid, gid; } lx_ucred_t;
typedef struct lx_skmsg lx_skmsg_t;

/* One send: the family takes the held descriptors when it takes the data (sets nfds to 0). */
typedef struct {
    const u8 *buf; u32 n;
    lx_sock_t *dst;                           /* a resolved destination (AF_UNIX), held by the caller */
    const u8 *to; u32 tolen;                  /* the destination address as given, or NULL */
    lx_fd_t *fds; u32 nfds;
    lx_ucred_t cred;
} lx_skout_t;
/* One receive. fds: a kmalloc'd array the caller now owns. */
typedef struct {
    u8 *buf; u32 n; bool peek;
    u8 from[LX_SA_MAX]; u32 fromlen;
    lx_fd_t *fds; u32 nfds;
    lx_ucred_t cred;
    bool trunc, stop;                         /* stop: a stream read must not go on past this */
} lx_skin_t;

typedef struct {
    int  (*bind)(lx_sock_t *s, const u8 *a, u32 len);                   /* bind and connect run unlocked, */
    int  (*connect)(lx_sock_t *s, const u8 *a, u32 len, bool nonblock); /* and connect waits by itself */
    int  (*listen)(lx_sock_t *s, u32 backlog);
    int  (*accept)(lx_sock_t *s, lx_sock_t **out);                      /* *out: the caller's reference */
    int  (*resolve)(lx_sock_t *s, const u8 *a, u32 len, lx_sock_t **out);   /* unlocked; may be NULL */
    i64  (*send)(lx_sock_t *s, lx_skout_t *o);
    i64  (*recv)(lx_sock_t *s, lx_skin_t *in);
    int  (*shutdown)(lx_sock_t *s, bool rd, bool wr);
    u32  (*poll)(lx_sock_t *s);                                         /* LX_POLL* */
    int  (*name)(lx_sock_t *s, bool peer, u8 out[LX_SA_MAX]);           /* its length */
    u32  (*unread)(lx_sock_t *s);
    int  (*error)(lx_sock_t *s);                                        /* SO_ERROR: taken */
    int  (*option)(lx_sock_t *s, int level, int name, void *v, u32 *len, bool set);   /* the family's own; may be NULL */
    void (*kick)(lx_sock_t *s);                                         /* unlocked, after a send or receive; may be NULL */
    void (*end)(lx_sock_t *s);                                          /* the last descriptor closed (unlocked) */
} lx_sock_ops_t;

struct lx_sock {
    lx_sock_t *next;                          /* every socket there is */
    const lx_sock_ops_t *ops;
    u32 refs;                                 /* memory: descriptors, calls in progress, a peer's pointer */
    u32 users;                                /* descriptors, those travelling in messages included */
    u8 family, type; int proto;
    bool nonblock, dead;                      /* dead: no descriptor is left */
    bool kernel;                              /* the kernel's own end (lx_kio.c): lx_sock_purge leaves it alone */
    lx_waitq_t wq;
    u32 rcvtimeo, sndtimeo;                   /* ms, 0 = none */
    i32 opt[48];                              /* SOL_SOCKET options that are only remembered */
    lx_ucred_t peercred, cred;
    /* AF_UNIX */
    lx_sock_t *peer;                          /* held */
    lx_node_t *node;                          /* held: the name in the file system */
    bool bound;                               /* the name is its own (an accepted socket only shows its server's) */
    u8 addr[2 + 108]; u32 addrlen;            /* as getsockname tells it; 0 = unnamed */
    bool rd_shut, wr_shut, listening;
    int err;
    lx_skmsg_t *mh, *mt; u32 rused, rbytes;   /* what arrived: messages, their charge, their data */
    lx_sock_t *ah, *at, *anext; u32 nacc, backlog;   /* connections nobody accepted yet */
    /* AF_INET */
    void *ep;                                 /* inet_ep_t; AF_NETLINK: its own */
    bool connecting;                          /* connect() has not told the outcome yet */
    i32 tcpopt[32], ipopt[40];                /* remembered */
};

lx_sock_t *lx_sock_new(u8 family, u8 type, int proto, const lx_sock_ops_t *ops);   /* the caller's reference */
void lx_sock_put(lx_sock_t *s);               /* drop a reference */
void lx_sock_drop(lx_sock_t *s);              /* the maker's: ends it too when no descriptor was made */
int  lx_sock_block(lx_sock_t *s, u32 deadline);   /* locked: wait a moment; 0 = try again, else -errno */
u32  lx_sock_deadline(u32 timeo);
lx_sock_t *lx_sock_first(void);               /* locked: the list */
lx_ucred_t lx_sock_mycred(void);
void lx_fds_release(lx_fd_t *fds, u32 n);     /* descriptors that travelled and go nowhere */

/* the fd layer (lx_pipe.c, lx_sys_file.c, lx_sys_proc.c) */
void lx_sock_hold(lx_sock_t *s);              /* a descriptor more */
void lx_sock_release(lx_sock_t *s);           /* and less */
u32  lx_sock_poll(lx_sock_t *s, bool subscribe);
i64  lx_sock_rwv(u64 fd, u64 iov, u64 cnt, bool write);     /* readv / writev */
i64  lx_sock_rw(lx_sock_t *s, u64 ubuf, u64 n, bool write); /* read / write; the caller holds s */
void lx_sock_purge(void);                     /* no Linux process is left: end what only messages hold */

extern const lx_sock_ops_t lx_unix_ops, lx_inet_ops, lx_netlink_ops;
int  lx_netlink_init(lx_sock_t *s);
i64  lx_netif_ioctl(u64 req, u64 arg);        /* lx_netif.c */
u32  lx_netif_find(u32 index, u32 ip);
u32  lx_netif_ip(u32 index);
int  lx_inet_init(lx_sock_t *s);              /* its endpoint */
int  lx_unix_pair(lx_sock_t *a, lx_sock_t *b);
int  lx_sock_node(const char *path, bool make, lx_node_t **out);   /* lx_sys_file.c: a socket's name; *out held */
#endif
