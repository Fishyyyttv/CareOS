/* net/dhcp.h -- the DHCP client (RFC 2131), pure and host-tested: what to send,
 * what an answer means and when to ask again. It never waits and touches no
 * hardware: net.c hands it the time, the link and the packets that came in, and
 * sends what it returns. Addresses are host order (192.168.1.2 = 0xC0A80102). */
#ifndef CAREOS_DHCP_H
#define CAREOS_DHCP_H
#include "pure.h"

#define DHCP_SERVER_PORT 67u
#define DHCP_CLIENT_PORT 68u
#define DHCP_MSG_MAX     320u               /* what the client sends, at most */
#define DHCP_FRAME_MAX   (DHCP_MSG_MAX + 42u)
#define DHCP_BROADCAST   0xFFFFFFFFu
#define DHCP_SILENT_MS   8000u              /* nobody has answered for this long: use the fallback meanwhile */

enum { DHCP_DISCOVER = 1, DHCP_OFFER = 2, DHCP_REQUEST = 3, DHCP_ACK = 5, DHCP_NAK = 6 };
enum { DHCP_NO_LINK = 0, DHCP_SELECTING, DHCP_REQUESTING, DHCP_BOUND, DHCP_RENEWING, DHCP_REBINDING };

typedef struct {
    u32 ip, mask, router, dns;              /* router, dns: 0 when the server names none */
    u32 server;                             /* who gave it */
    u32 lease_s, t1_s, t2_s;                /* length; ask the server again; ask anybody */
} dhcp_lease_t;

typedef struct {
    u8   type;                              /* DHCP_OFFER, DHCP_ACK or DHCP_NAK */
    dhcp_lease_t lease;                     /* a NAK fills in only the server */
} dhcp_reply_t;

typedef struct {
    u8   state;                             /* DHCP_NO_LINK ... */
    u8   mac[6];
    bool have;                              /* lease is ours to use */
    bool by_hand;                           /* renewing because somebody asked, not because it is time */
    u32  xid;
    u32  tries;                             /* messages sent in this state */
    u32  next_ms;                           /* the next one */
    u32  since_ms;                          /* without an address since */
    u32  sent_ms;                           /* the last REQUEST: a lease counts from there */
    u32  bound_ms;                          /* the lease began */
    u32  want;                              /* address held before, asked for again */
    dhcp_lease_t offer, lease;
} dhcp_t;

/* ---- The client ---- */
void dhcp_init(dhcp_t *c, const u8 mac[6], u32 seed);
/* Call often (every 100 ms or so). Returns the length of the message to send
 * (UDP payload in out, from port 68 to port 67 at *dst), 0 for nothing. */
u32  dhcp_poll(dhcp_t *c, u32 now, bool link, u8 out[DHCP_MSG_MAX], u32 *dst);
/* A UDP payload that came to port 68. Anything that is not an answer to this client is ignored. */
void dhcp_input(dhcp_t *c, u32 now, const u8 *msg, u32 len);
/* Somebody wants a fresh answer now. The lease stays in use meanwhile. */
void dhcp_renew(dhcp_t *c, u32 now);
/* The link is there, but nobody answers. */
bool dhcp_silent(const dhcp_t *c, u32 now);
u32  dhcp_left_s(const dhcp_t *c, u32 now);                     /* seconds left of the lease */

/* ---- Packets ---- */
/* type: DISCOVER or REQUEST. ciaddr: own address when it is in use (renewing).
 * want / server: options 50 / 54, left out when 0. Returns the length. */
u32  dhcp_build(u8 out[DHCP_MSG_MAX], u8 type, u32 xid, const u8 mac[6], u32 ciaddr, u32 want, u32 server);
bool dhcp_parse(const u8 *msg, u32 len, u32 xid, const u8 mac[6], dhcp_reply_t *r);
/* A whole Ethernet frame to everybody: there is no address to send from yet,
 * and no way to look up the server's. src: 0 or the own address. */
u32  dhcp_frame(u8 out[DHCP_FRAME_MAX], const u8 mac[6], u32 src, const u8 *msg, u32 len);
#endif
