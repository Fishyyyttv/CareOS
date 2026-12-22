/* net/inet.h -- TCP and UDP endpoints for Linux programs, pure and host-tested.
 *
 * Nothing here waits, sends or reads a clock: segments go in through
 * inet_input(), come out of inet_output() when they are due, and the caller
 * says what time it is (ms). net/inet_glue.c connects it to the NIC. All calls
 * run under one lock (interrupts off in the kernel). wake(ctx, what) says that
 * there may be something to read (INET_IN) or room again (INET_OUT). Addresses and ports are
 * host order; errors are negative Linux errno values.
 *
 * CareOS's own programs use the older sockets in net.c. The two share the
 * address and split the ports: 49152 and up are net.c's. */
#ifndef CAREOS_INET_H
#define CAREOS_INET_H
#include "pure.h"

typedef struct inet_ep inet_ep_t;
#define INET_TCP 6
#define INET_UDP 17

/* readiness: the bits poll(2) uses */
#define INET_IN    1u
#define INET_OUT   4u
#define INET_ERR   8u
#define INET_HUP   16u
#define INET_RDHUP 0x2000u

#define INET_E_AGAIN        11
#define INET_E_NOMEM        12
#define INET_E_INVAL        22
#define INET_E_PIPE         32
#define INET_E_DESTADDRREQ  89
#define INET_E_MSGSIZE      90
#define INET_E_ADDRINUSE    98
#define INET_E_ADDRNOTAVAIL 99
#define INET_E_NETUNREACH  101
#define INET_E_CONNRESET   104
#define INET_E_NOBUFS      105
#define INET_E_ISCONN      106
#define INET_E_NOTCONN     107
#define INET_E_TIMEDOUT    110
#define INET_E_CONNREFUSED 111
#define INET_E_ALREADY     114
#define INET_E_INPROGRESS  115

#define INET_RCVBUF 131072u             /* per TCP connection */
#define INET_SNDBUF 65536u
#define INET_SEG_MAX 1480u              /* one IP payload on Ethernet */
#define INET_PORT_LIMIT 49152u          /* ports below are this engine's */
#define INET_UDP_MAX 65507u

void       inet_seed(u64 secret);                         /* once, for sequence numbers and ports */
void       inet_config(u32 nic_ip);                       /* 0: no network, loopback only */
inet_ep_t *inet_new(int proto, void (*wake)(void *, u32), void *ctx);
void       inet_close(inet_ep_t *e);                      /* the owner lets go; TCP finishes on its own */
int        inet_bind(inet_ep_t *e, u32 ip, u16 port, bool reuse);
int        inet_listen(inet_ep_t *e, u32 backlog);
inet_ep_t *inet_accept(inet_ep_t *l, void (*wake)(void *, u32), void *ctx);   /* NULL: nobody waits */
int        inet_connect(inet_ep_t *e, u32 ip, u16 port, u32 now);        /* TCP: -EINPROGRESS */
i64        inet_send(inet_ep_t *e, const void *buf, u32 n);              /* TCP: bytes queued */
i64        inet_recv(inet_ep_t *e, void *buf, u32 n, bool peek);         /* TCP: 0 = the end */
i64        inet_sendto(inet_ep_t *e, u32 ip, u16 port, const void *buf, u32 n);    /* UDP; ip 0 = the connected one */
i64        inet_recvfrom(inet_ep_t *e, void *buf, u32 n, u32 *ip, u16 *port, bool peek);  /* UDP: the datagram's whole length */
void       inet_disconnect(inet_ep_t *e);                 /* UDP: no peer any more */
/* Multicast: what arrives for a group any endpoint is in goes to every endpoint
 * bound to its port. What is sent to a group comes back here too, unless told not to. */
int        inet_join(inet_ep_t *e, u32 group);
int        inet_leave(inet_ep_t *e, u32 group);
void       inet_multicast_loop(inet_ep_t *e, bool on);
static inline bool inet_is_multicast(u32 ip) { return ip >> 28 == 14; }
int        inet_shutdown(inet_ep_t *e, bool rd, bool wr);
u32        inet_ready(const inet_ep_t *e);
int        inet_take_error(inet_ep_t *e);                 /* positive errno, cleared */
void       inet_names(const inet_ep_t *e, u32 *lip, u16 *lport, u32 *rip, u16 *rport);
bool       inet_connected(const inet_ep_t *e);
bool       inet_connecting(const inet_ep_t *e);
bool       inet_listening(const inet_ep_t *e);
u32        inet_unread(const inet_ep_t *e);               /* bytes; UDP: the first datagram */

/* The wire side. false: not for this engine. */
bool       inet_input(u32 now, u32 src, u32 dst, u8 proto, const u8 *seg, u32 len);
#define INET_LOOP 0
#define INET_WIRE 1
/* The next segment due on loopback or on the wire; its length, 0 when nothing is. */
u32        inet_output(u32 now, int where, u8 out[INET_SEG_MAX], u32 *src, u32 *dst, u8 *proto);
u32        inet_count(int where);                         /* TCP connections alive and UDP endpoints */
bool       inet_is_local(u32 ip);
#endif
