/* net/inet.c -- TCP and UDP endpoints for Linux programs (see inet.h).
 *
 * TCP per RFC 9293 with window scaling, out-of-order reassembly, NewReno
 * (RFC 6582) and RFC 6298 timers. Sending is pull-based: calls and incoming
 * segments only change state, and inet_output() works out what is due. */
#include "inet.h"

#ifdef HOST_TEST
extern long inet_test_allocs;
u32 inet_test_iss;
static void *mem_new(u32 n) { inet_test_allocs++; return malloc(n); }
static void mem_free(void *p) { if (p) { inet_test_allocs--; free(p); } }
#else
static void *mem_new(u32 n) { return kmalloc(n); }
static void mem_free(void *p) { if (p) kfree(p); }
#endif

#define F_FIN 1u
#define F_SYN 2u
#define F_RST 4u
#define F_PSH 8u
#define F_ACK 16u

#define MSS_WIRE    1460u
#define MSS_DEFAULT 536u
#define WSCALE      2u
#define RTO_FIRST   1000u
#define RTO_MIN     200u
#define RTO_MAX     60000u
#define SYN_TRIES   5u
#define DATA_TRIES  10u
#define MSL2        10000u              /* TIME_WAIT */
#define FIN2_WAIT   30000u              /* closed here, the other end never closes */
#define CWND_MAX    (1u << 20)
#define NOOO        32u
#define UDP_QMAX    64u
#define UDP_OUTMAX  256u
#define NRST        16u

enum { S_CLOSED = 0, S_LISTEN, S_SYN_SENT, S_SYN_RCVD, S_EST, S_FW1, S_FW2, S_CLOSE_WAIT, S_CLOSING, S_LAST_ACK, S_TIME_WAIT };
enum { T_NONE = 0, T_RTX, T_PERSIST, T_WAIT };

#define NGRP 20u                        /* groups an endpoint may be in, as Linux */
typedef struct dgram { struct dgram *next; u32 ip, len; u16 port; u32 src, dst; u16 sport; u8 b[]; } dgram_t;

struct inet_ep {
    inet_ep_t *next;
    u8 proto, state;
    bool orphan;                        /* its owner closed it */
    bool bound, reuse, used;            /* used: it was connected or connecting once */
    bool rd_shut, fin_q;                /* fin_q: no more data after what is queued */
    u32 lip, rip; u16 lport, rport;
    void (*wake)(void *, u32); void *ctx;
    int err;
    /* sending: tb holds [una, una+tl) */
    u32 iss, una, nxt, max, wnd, wl1, wl2, mss;
    u8  sscale; bool scaled, syn_due, probe, rtx1;
    u8 *tb; u32 th, tl;
    u32 cwnd, ssthresh, dup, recover; bool fastrec;
    u32 srtt, rttvar, rto; bool timing; u32 rtt_seq, rtt_at;
    u8 tmode; u32 timer, tries;
    /* receiving: rb holds rl readable bytes, then whatever came early */
    u32 irs, rcv, edge;                 /* edge: right end of the window last advertised */
    u8 *rb; u32 rh, rl;
    struct { u32 a, b; } ooo[NOOO]; u32 nooo;
    bool fin_seen, fin_in; u32 fin_seq; /* seen: its place is known; in: everything before it arrived */
    u32 acks;                           /* pure ACKs due */
    /* listening */
    inet_ep_t *parent; bool ready; u32 backlog, nkids, serial;
    /* UDP */
    bool peer, addressed; dgram_t *qh, *qt; u32 qn; u32 grp[NGRP]; u8 ngrp; bool noloop;    /* addressed: bind chose lip, not connect */
};

static inet_ep_t *s_all, *s_cursor;
static u32 s_nic, s_serial;
static u64 s_secret = 0x9E3779B97F4A7C15ULL;
static dgram_t *s_out, *s_outt; static u32 s_nout; static bool s_outfull;
static struct { u32 src, dst, seq, ack; u16 sp, dp; bool with_ack; } s_rst[NRST]; static u32 s_nrst;

static i32 cmp(u32 a, u32 b) { return (i32)(a - b); }
static u32 umin(u32 a, u32 b) { return a < b ? a : b; }
static u32 umax(u32 a, u32 b) { return a > b ? a : b; }
static u16 be16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void wr16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void wr32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 mix(u32 v) {                 /* splitmix64 over a secret state */
    s_secret += 0x9E3779B97F4A7C15ULL + v;
    u64 z = s_secret;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL; z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (u32)(z ^ (z >> 31));
}
static void wake_for(inet_ep_t *e, u32 what) { if (e->wake) e->wake(e->ctx, what); }
static void wake(inet_ep_t *e) { wake_for(e, INET_IN | INET_OUT); }

/* The checksum field's bytes in memory order; 0 over a segment that carries a right one. */
static u16 csum(u32 src, u32 dst, u8 proto, const u8 *b, u32 n) {
    u64 s = 0;
    u8 ph[12]; wr32(ph, src); wr32(ph + 4, dst); ph[8] = 0; ph[9] = proto; wr16(ph + 10, n);
    u32 w;
    for (u32 i = 0; i < 12; i += 4) { kmemcpy(&w, ph + i, 4); s += w; }
    while (n >= 4) { kmemcpy(&w, b, 4); s += w; b += 4; n -= 4; }
    if (n) { u8 t[4] = {0, 0, 0, 0}; for (u32 i = 0; i < n; i++) t[i] = b[i]; kmemcpy(&w, t, 4); s += w; }
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)~s;
}

/* ── endpoints ────────────────────────────────────────────────────────────── */
void inet_seed(u64 secret) { s_secret ^= secret; (void)mix((u32)(secret >> 32)); }
void inet_config(u32 nic_ip) { s_nic = nic_ip >> 24 == 127 ? 0 : nic_ip; }
bool inet_is_local(u32 ip) { return ip >> 24 == 127 || ip == 0 || (s_nic && ip == s_nic); }
static int where_of(const inet_ep_t *e) { return inet_is_local(e->rip) || e->lip >> 24 == 127 ? INET_LOOP : INET_WIRE; }

inet_ep_t *inet_new(int proto, void (*wk)(void *, u32), void *ctx) {
    inet_ep_t *e = (inet_ep_t *)mem_new(sizeof *e);
    if (!e) return NULL;
    kmemset(e, 0, sizeof *e);
    e->proto = (u8)proto; e->wake = wk; e->ctx = ctx;
    e->next = s_all; s_all = e;
    return e;
}
static void ep_free(inet_ep_t *e) {
    if (s_cursor == e) s_cursor = e->next;
    for (inet_ep_t **p = &s_all; *p; p = &(*p)->next) if (*p == e) { *p = e->next; break; }
    if (e->parent) e->parent->nkids--;
    mem_free(e->tb); mem_free(e->rb);
    while (e->qh) { dgram_t *d = e->qh; e->qh = d->next; mem_free(d); }
    mem_free(e);
}
/* The connection is over. The owner's endpoint stays, for what it can still read. */
static void ep_end(inet_ep_t *e, int err) {
    e->state = S_CLOSED; e->tmode = T_NONE; e->err = err;
    e->acks = 0; e->syn_due = e->probe = e->rtx1 = false;
    mem_free(e->tb); e->tb = NULL; e->tl = 0;
    if (e->orphan || e->parent) { ep_free(e); return; }
    wake(e);
}
static void time_wait(inet_ep_t *e, u32 now) {
    e->state = S_TIME_WAIT; e->tmode = T_WAIT; e->timer = now + MSL2;
    mem_free(e->tb); e->tb = NULL; e->tl = 0;
    if (e->orphan) { mem_free(e->rb); e->rb = NULL; e->rl = 0; }
}

static bool port_taken(const inet_ep_t *self, u8 proto, u32 ip, u16 port, bool reuse) {
    for (inet_ep_t *e = s_all; e; e = e->next) {
        if (e == self || e->proto != proto || e->lport != port || !e->bound) continue;
        if (ip && e->lip && ip != e->lip) continue;
        if (reuse && e->reuse && e->state != S_LISTEN) continue;
        return true;
    }
    return false;
}
static int pick_port(inet_ep_t *e, u32 ip) {
    u32 span = INET_PORT_LIMIT - 32768u, at = mix(ip) % span;
    for (u32 i = 0; i < span; i++) {
        u16 p = (u16)(32768u + (at + i) % span);
        if (!port_taken(e, e->proto, ip, p, false)) { e->lport = p; e->bound = true; return 0; }
    }
    return -INET_E_ADDRNOTAVAIL;
}
int inet_bind(inet_ep_t *e, u32 ip, u16 port, bool reuse) {
    if (e->bound || e->state != S_CLOSED) return -INET_E_INVAL;
    if (ip && !inet_is_local(ip) && !(e->proto == INET_UDP && inet_is_multicast(ip))) return -INET_E_ADDRNOTAVAIL;
    if (port >= INET_PORT_LIMIT) return -INET_E_ADDRINUSE;
    e->reuse = reuse;
    if (!port) { int rc = pick_port(e, ip); if (rc) return rc; }
    else { if (port_taken(e, e->proto, ip, port, reuse)) return -INET_E_ADDRINUSE; e->lport = port; }
    e->lip = ip; e->bound = true; e->addressed = ip != 0;
    return 0;
}
int inet_listen(inet_ep_t *e, u32 backlog) {
    if (e->proto != INET_TCP || (e->state != S_CLOSED && e->state != S_LISTEN) || (e->used && e->state == S_CLOSED)) return -INET_E_INVAL;
    if (!e->bound) { int rc = pick_port(e, 0); if (rc) return rc; }
    e->backlog = umin(umax(backlog, 1), 128);
    e->state = S_LISTEN;
    return 0;
}
inet_ep_t *inet_accept(inet_ep_t *l, void (*wk)(void *, u32), void *ctx) {
    inet_ep_t *best = NULL;
    for (inet_ep_t *e = s_all; e; e = e->next)
        if (e->parent == l && e->ready && (!best || cmp(e->serial, best->serial) < 0)) best = e;
    if (!best) return NULL;
    best->parent = NULL; best->ready = false; l->nkids--;
    best->wake = wk; best->ctx = ctx;
    return best;
}

static u32 source_for(u32 dst) { return dst >> 24 == 127 ? 0x7F000001u : s_nic; }
static bool tcp_start(inet_ep_t *e) {
    e->rb = (u8 *)mem_new(INET_RCVBUF); e->tb = (u8 *)mem_new(INET_SNDBUF);
    if (!e->rb || !e->tb) { mem_free(e->rb); mem_free(e->tb); e->rb = e->tb = NULL; return false; }
    e->iss = mix(e->rip ^ ((u32)e->lport << 16 | e->rport));
#ifdef HOST_TEST
    if (inet_test_iss) e->iss = inet_test_iss;
#endif
    e->una = e->nxt = e->max = e->iss;
    e->mss = MSS_DEFAULT; e->ssthresh = CWND_MAX; e->rto = RTO_FIRST;
    e->syn_due = e->used = true;
    return true;
}
int inet_connect(inet_ep_t *e, u32 ip, u16 port, u32 now) {
    (void)now;
    if (!ip) ip = 0x7F000001u;                           /* as Linux: "any" is this machine */
    if (!inet_is_local(ip) && !s_nic) return -INET_E_NETUNREACH;
    if (e->proto == INET_TCP) {
        if (e->state == S_SYN_SENT) return -INET_E_ALREADY;
        if (e->state == S_LISTEN) return -INET_E_INVAL;
        if (e->state != S_CLOSED || e->used) return -INET_E_ISCONN;
        if (ip == 0xFFFFFFFFu || ip >> 28 == 14) return -INET_E_NETUNREACH;
    }
    if (!port) return -INET_E_ADDRNOTAVAIL;
    u32 src = e->lip ? e->lip : source_for(ip);
    if (!e->bound) { int rc = pick_port(e, src); if (rc) return rc; }
    e->lip = src; e->rip = ip; e->rport = port;
    if (e->proto == INET_UDP) { e->peer = true; return 0; }
    if (!tcp_start(e)) return -INET_E_NOBUFS;
    e->state = S_SYN_SENT;
    return -INET_E_INPROGRESS;
}

/* ── the byte streams ─────────────────────────────────────────────────────── */
static void ring_in(u8 *ring, u32 cap, u32 at, const u8 *src, u32 n) {
    at %= cap;
    u32 k = umin(n, cap - at);
    kmemcpy(ring + at, src, k);
    if (n > k) kmemcpy(ring, src + k, n - k);
}
static void ring_out(const u8 *ring, u32 cap, u32 at, u8 *dst, u32 n) {
    at %= cap;
    u32 k = umin(n, cap - at);
    kmemcpy(dst, ring + at, k);
    if (n > k) kmemcpy(dst + k, ring, n - k);
}
static int take(inet_ep_t *e) { int r = e->err; e->err = 0; return r; }
int inet_take_error(inet_ep_t *e) { return take(e); }

i64 inet_send(inet_ep_t *e, const void *buf, u32 n) {
    if (e->proto != INET_TCP) return inet_sendto(e, 0, 0, buf, n);
    if (e->err) return -(i64)take(e);
    if (e->state == S_SYN_SENT || e->state == S_SYN_RCVD) return -INET_E_AGAIN;
    if (e->state != S_EST && e->state != S_CLOSE_WAIT) return e->used ? -INET_E_PIPE : -INET_E_NOTCONN;
    u32 k = umin(n, INET_SNDBUF - e->tl);
    if (!k) return n ? -INET_E_AGAIN : 0;
    ring_in(e->tb, INET_SNDBUF, e->th + e->tl, (const u8 *)buf, k);
    e->tl += k;
    return k;
}
i64 inet_recv(inet_ep_t *e, void *buf, u32 n, bool peek) {
    if (e->proto != INET_TCP) return inet_recvfrom(e, buf, n, NULL, NULL, peek);
    if (e->state == S_LISTEN || (e->state == S_CLOSED && !e->used)) return -INET_E_NOTCONN;
    if (e->rl) {
        u32 k = umin(n, e->rl);
        ring_out(e->rb, INET_RCVBUF, e->rh, (u8 *)buf, k);
        if (peek) return k;
        e->rh = (e->rh + k) % INET_RCVBUF; e->rl -= k;
        /* Tell a sender that may be stopped by the window about the room, in steps worth a segment. */
        u32 edge = e->rcv + (INET_RCVBUF - e->rl), gain = edge - e->edge;
        if (!e->fin_in && e->state != S_CLOSED && (gain >= INET_RCVBUF / 4 || (cmp(e->edge, e->rcv) < (i32)(2 * MSS_WIRE) && gain >= 2 * MSS_WIRE))) e->acks = umax(e->acks, 1);
        return k;
    }
    if (e->fin_in) return 0;                             /* the end was reached; what broke later is for the sender */
    if (e->err) return -(i64)take(e);
    if (e->rd_shut || e->state == S_CLOSED || e->state == S_TIME_WAIT) return 0;
    return -INET_E_AGAIN;
}
u32 inet_unread(const inet_ep_t *e) { return e->proto == INET_TCP ? e->rl : e->qh ? e->qh->len : 0; }

static void queue_rst(u32 src, u32 dst, u16 sp, u16 dp, u32 seq, u32 ack, bool with_ack) {
    if (s_nrst == NRST) return;
    s_rst[s_nrst].src = src; s_rst[s_nrst].dst = dst; s_rst[s_nrst].sp = sp; s_rst[s_nrst].dp = dp;
    s_rst[s_nrst].seq = seq; s_rst[s_nrst].ack = ack; s_rst[s_nrst].with_ack = with_ack; s_nrst++;
}
static void reset_peer(inet_ep_t *e) { queue_rst(e->lip, e->rip, e->lport, e->rport, e->nxt, e->rcv, true); }
static void queue_fin(inet_ep_t *e) {
    if (e->fin_q) return;
    e->fin_q = true;
    e->state = e->state == S_CLOSE_WAIT ? S_LAST_ACK : S_FW1;
}

static void drop_kids(inet_ep_t *l) {
    for (inet_ep_t *k = s_all, *nx; k; k = nx) { nx = k->next; if (k->parent == l) { reset_peer(k); ep_free(k); } }
}
void inet_close(inet_ep_t *e) {
    e->wake = NULL; e->ctx = NULL;
    if (e->state == S_LISTEN) { drop_kids(e); ep_free(e); return; }
    if (e->proto == INET_UDP || e->state == S_CLOSED || e->state == S_SYN_SENT) { ep_free(e); return; }
    if (e->rl && e->state != S_TIME_WAIT) { reset_peer(e); ep_free(e); return; }   /* data nobody will read */
    e->orphan = true;
    if (e->state == S_EST || e->state == S_CLOSE_WAIT) queue_fin(e);
    /* FIN_WAIT2 ends by the other end's FIN or by this timer (inet_output starts it). */
    if (e->state == S_TIME_WAIT) { mem_free(e->rb); e->rb = NULL; e->rl = 0; }
}
void inet_disconnect(inet_ep_t *e) {
    if (e->proto != INET_UDP) return;
    e->peer = false; e->rip = 0; e->rport = 0; e->err = 0;
    if (!e->addressed) e->lip = 0;
}
int inet_shutdown(inet_ep_t *e, bool rd, bool wr) {
    if (e->proto == INET_UDP) { if (!e->peer) return -INET_E_NOTCONN; if (rd) { e->rd_shut = true; wake(e); } return 0; }
    if (e->state == S_LISTEN) {                          /* as Linux: it stops listening, and may start again */
        if (rd) { drop_kids(e); e->state = S_CLOSED; wake(e); }
        return 0;
    }
    if (e->state == S_CLOSED || e->state == S_SYN_SENT) return -INET_E_NOTCONN;
    if (rd) e->rd_shut = true;
    if (wr && (e->state == S_EST || e->state == S_CLOSE_WAIT)) queue_fin(e);
    wake(e);
    return 0;
}

u32 inet_ready(const inet_ep_t *e) {
    u32 r = 0;
    if (e->proto == INET_UDP) {
        if (e->qh || e->rd_shut) r |= INET_IN;
        if (e->err) r |= INET_ERR | INET_IN;
        return s_nout < UDP_OUTMAX ? r | INET_OUT : r;
    }
    if (e->state == S_LISTEN) {
        for (inet_ep_t *k = s_all; k; k = k->next) if (k->parent == e && k->ready) return INET_IN;
        return 0;
    }
    if (e->state == S_SYN_SENT || e->state == S_SYN_RCVD) return 0;
    if (e->state == S_CLOSED && !e->used) return INET_OUT | INET_HUP;
    bool rd_end = e->rd_shut || e->fin_in || e->state == S_CLOSED, wr_end = e->fin_q || e->state == S_CLOSED;
    if (e->rl || rd_end) r |= INET_IN;
    if (rd_end) r |= INET_RDHUP;
    if (wr_end || INET_SNDBUF - e->tl >= INET_SNDBUF / 4) r |= INET_OUT;
    if (rd_end && wr_end) r |= INET_HUP;
    if (e->err) r |= INET_ERR | INET_IN | INET_OUT;
    return r;
}
void inet_names(const inet_ep_t *e, u32 *lip, u16 *lport, u32 *rip, u16 *rport) {
    if (lip) *lip = e->lip;
    if (lport) *lport = e->lport;
    if (rip) *rip = e->rip;
    if (rport) *rport = e->rport;
}
bool inet_connected(const inet_ep_t *e) { return e->proto == INET_UDP ? e->peer : e->state >= S_EST; }
bool inet_connecting(const inet_ep_t *e) { return e->state == S_SYN_SENT; }
bool inet_listening(const inet_ep_t *e) { return e->state == S_LISTEN; }
u32 inet_count(int where) {
    u32 n = 0;
    for (inet_ep_t *e = s_all; e; e = e->next)
        if (e->proto == INET_UDP ? (e->bound && where == INET_WIRE) : ((e->state >= S_SYN_SENT && where_of(e) == where) || (e->state == S_LISTEN && where == INET_WIRE && e->lip >> 24 != 127))) n++;
    return n;
}

/* ── UDP ──────────────────────────────────────────────────────────────────── */
static dgram_t *dgram_new(const void *b, u32 n) {
    dgram_t *d = (dgram_t *)mem_new((u32)sizeof *d + n);
    if (!d) return NULL;
    kmemset(d, 0, sizeof *d);
    d->len = n;
    if (n) kmemcpy(d->b, b, n);
    return d;
}
static bool udp_give(inet_ep_t *hit, u32 src, u16 sp, const u8 *b, u32 n) {
    if (hit->qn >= UDP_QMAX || hit->rd_shut) return true;
    dgram_t *d = dgram_new(b, n);
    if (!d) return true;
    d->ip = src; d->port = sp;
    if (hit->qt) hit->qt->next = d; else hit->qh = d;
    hit->qt = d; hit->qn++;
    wake_for(hit, INET_IN);
    return true;
}
static u32 place(const inet_ep_t *e, u32 group) { u32 i = 0; while (i < e->ngrp && e->grp[i] != group) i++; return i; }
int inet_join(inet_ep_t *e, u32 group) {
    if (e->proto != INET_UDP || !inet_is_multicast(group)) return -INET_E_INVAL;
    if (place(e, group) < e->ngrp) return -INET_E_ADDRINUSE;
    if (e->ngrp == NGRP) return -INET_E_NOBUFS;
    e->grp[e->ngrp++] = group;
    return 0;
}
int inet_leave(inet_ep_t *e, u32 group) {
    u32 i = place(e, group);
    if (i == e->ngrp) return -INET_E_ADDRNOTAVAIL;
    e->grp[i] = e->grp[--e->ngrp];
    return 0;
}
void inet_multicast_loop(inet_ep_t *e, bool on) { e->noloop = !on; }
static void group_in(u32 src, u16 sp, u32 dst, u16 dp, const u8 *b, u32 n) {
    bool any = false;
    for (inet_ep_t *e = s_all; e && !any; e = e->next) any = place(e, dst) < e->ngrp;
    for (inet_ep_t *e = s_all; any && e; e = e->next)
        if (e->proto == INET_UDP && e->bound && e->lport == dp && (!e->lip || e->lip == dst) && (!e->peer || (e->rip == src && e->rport == sp))) udp_give(e, src, sp, b, n);
}
static bool udp_in(u32 src, u16 sp, u32 dst, u16 dp, const u8 *b, u32 n) {
    inet_ep_t *hit = NULL;
    if (inet_is_multicast(dst)) { group_in(src, sp, dst, dp, b, n); return true; }
    for (inet_ep_t *e = s_all; e; e = e->next) {
        if (e->proto != INET_UDP || !e->bound || e->lport != dp || (e->lip && e->lip != dst)) continue;
        if (e->peer) { if (e->rip == src && e->rport == sp) { hit = e; break; } continue; }
        if (!hit) hit = e;
    }
    return hit && udp_give(hit, src, sp, b, n);
}
i64 inet_sendto(inet_ep_t *e, u32 ip, u16 port, const void *buf, u32 n) {
    if (e->err) return -(i64)take(e);
    if (!ip && !port) { if (!e->peer) return -INET_E_DESTADDRREQ; ip = e->rip; port = e->rport; }
    if (!ip) ip = 0x7F000001u;
    if (!port) return -INET_E_INVAL;
    bool local = inet_is_local(ip);
    if (!local && !s_nic) return -INET_E_NETUNREACH;
    if (n > (local ? INET_UDP_MAX : INET_SEG_MAX - 8)) return -INET_E_MSGSIZE;
    if (!e->bound) { int rc = pick_port(e, 0); if (rc) return rc; }
    u32 src = e->lip && !inet_is_multicast(e->lip) ? e->lip : source_for(ip);
    if (inet_is_multicast(ip) && !e->noloop && s_nout < UDP_OUTMAX) group_in(src, e->lport, ip, port, (const u8 *)buf, n);
    if (local) {
        if (!udp_in(src, e->lport, ip, port, (const u8 *)buf, n) && e->peer) { e->err = INET_E_CONNREFUSED; wake(e); }
        return n;
    }
    if (s_nout >= UDP_OUTMAX) { s_outfull = true; return -INET_E_AGAIN; }
    dgram_t *d = dgram_new(buf, n);
    if (!d) return -INET_E_NOBUFS;
    d->src = src; d->dst = ip; d->sport = e->lport; d->port = port;
    if (s_outt) s_outt->next = d; else s_out = d;
    s_outt = d; s_nout++;
    return n;
}
i64 inet_recvfrom(inet_ep_t *e, void *buf, u32 n, u32 *ip, u16 *port, bool peek) {
    dgram_t *d = e->qh;
    if (!d) return e->err ? -(i64)take(e) : e->rd_shut ? 0 : -INET_E_AGAIN;
    if (umin(n, d->len)) kmemcpy(buf, d->b, umin(n, d->len));
    if (ip) *ip = d->ip;
    if (port) *port = d->port;
    u32 len = d->len;
    if (!peek) { e->qh = d->next; if (!e->qh) e->qt = NULL; e->qn--; mem_free(d); }
    return len;
}

/* ── segments out ─────────────────────────────────────────────────────────── */
static u32 seal(u8 *o, u32 n, u32 src, u32 dst, u8 proto, u32 at) {
    wr16(o + at, 0);
    u16 c = csum(src, dst, proto, o, n);
    if (proto == INET_UDP && !c) c = 0xFFFF;
    kmemcpy(o + at, &c, 2);
    return n;
}
/* Data [off, off+n) of the send queue, with the flags and options given. */
static u32 build(inet_ep_t *e, u8 *o, u32 seq, u32 flags, u32 off, u32 n) {
    u32 h = 20;
    wr16(o, e->lport); wr16(o + 2, e->rport); wr32(o + 4, seq);
    wr32(o + 8, flags & F_ACK ? e->rcv : 0);
    if (flags & F_SYN) {
        o[20] = 2; o[21] = 4; wr16(o + 22, MSS_WIRE); h = 24;
        if (e->state == S_SYN_SENT || e->scaled) { o[24] = 1; o[25] = 3; o[26] = 3; o[27] = WSCALE; h = 28; }
    }
    u32 room = INET_RCVBUF - e->rl, w;
    if ((flags & F_SYN) || !e->scaled) { w = umin(room, 65535); room = w; }
    else { w = umin(room >> WSCALE, 65535); room = w << WSCALE; }
    if (cmp(e->rcv + room, e->edge) > 0 || (flags & F_SYN)) e->edge = e->rcv + room;
    o[12] = (u8)(h / 4 << 4); o[13] = (u8)flags; wr16(o + 14, w); wr16(o + 18, 0);
    if (n) ring_out(e->tb, INET_SNDBUF, e->th + off, o + h, n);
    if (flags & F_ACK) e->acks = e->acks ? e->acks - 1 : 0;
    return seal(o, h + n, e->lip, e->rip, INET_TCP, 16);
}
static void arm(inet_ep_t *e, u32 now) { if (e->tmode != T_RTX) { e->tmode = T_RTX; e->timer = now + e->rto; } }
static void sent(inet_ep_t *e, u32 now, u32 end) {      /* everything before end has gone out */
    if (cmp(end, e->max) > 0) {
        if (!e->timing) { e->timing = true; e->rtt_seq = end; e->rtt_at = now; }
        e->max = end;
    }
    if (cmp(end, e->nxt) > 0) e->nxt = end;
    arm(e, now);
}
static u32 tcp_out(inet_ep_t *e, u32 now, u8 *o) {
    if (e->state == S_SYN_SENT || e->state == S_SYN_RCVD) {
        if (!e->syn_due) return 0;
        e->syn_due = false;
        u32 n = build(e, o, e->iss, F_SYN | (e->state == S_SYN_RCVD ? F_ACK : 0), 0, 0);
        sent(e, now, e->iss + 1);
        return n;
    }
    if (e->state < S_EST) return 0;
    if (e->state == S_FW2 && e->orphan && e->tmode == T_NONE) { e->tmode = T_WAIT; e->timer = now + FIN2_WAIT; }
    if (e->state == S_EST || e->state == S_CLOSE_WAIT || e->state == S_FW1 || e->state == S_CLOSING || e->state == S_LAST_ACK) {
        u32 fin_at = e->una + e->tl;
        if (e->rtx1) {                                  /* fast retransmit: the first missing segment */
            e->rtx1 = false; e->timing = false;
            u32 n = umin(e->tl, e->mss);
            bool fin = e->fin_q && n == e->tl && cmp(e->max, fin_at) > 0;
            if (n || fin) return build(e, o, e->una, F_ACK | (fin ? F_FIN : 0) | (n ? F_PSH : 0), 0, n);
        }
        if (e->probe) {                                 /* one byte past a closed window */
            e->probe = false;
            if (e->tl) { if (cmp(e->una + 1, e->max) > 0) e->max = e->una + 1; return build(e, o, e->una, F_ACK | F_PSH, 0, 1); }
        }
        u32 off = e->nxt - e->una;
        if (off <= e->tl) {
            u32 avail = e->tl - off, win = umin(e->cwnd, e->wnd), room = win > off ? win - off : 0;
            u32 n = umin(umin(avail, e->mss), room);
            if (n < avail && n < e->mss && off) n = 0;  /* wait for a window worth a segment */
            bool fin = e->fin_q && n == avail;
            if (n || fin) {
                u32 seq = e->nxt;
                u32 len = build(e, o, seq, F_ACK | (fin ? F_FIN : 0) | (n == avail && n ? F_PSH : 0), off, n);
                sent(e, now, seq + n + fin);
                return len;
            }
            if (avail && !off && e->tmode == T_NONE) { e->tmode = T_PERSIST; e->tries = 0; e->timer = now + e->rto; }
        }
    }
    return e->acks ? build(e, o, e->nxt, F_ACK, 0, 0) : 0;
}
/* A timer ran out. May free e. */
static void tcp_timer(inet_ep_t *e, u32 now) {
    if (e->tmode == T_WAIT) { ep_end(e, 0); return; }
    e->rto = umin(e->rto * 2, RTO_MAX);
    e->timing = false;
    e->tries++;
    if (e->tmode == T_PERSIST) {
        if (e->orphan && e->tries > DATA_TRIES) { reset_peer(e); ep_end(e, INET_E_TIMEDOUT); return; }
        e->probe = true; e->timer = now + e->rto;
        return;
    }
    bool syn = e->state == S_SYN_SENT || e->state == S_SYN_RCVD;
    if (e->tries > (syn ? SYN_TRIES : DATA_TRIES)) { ep_end(e, INET_E_TIMEDOUT); return; }
    if (syn) { e->syn_due = true; e->timer = now + e->rto; return; }
    u32 flight = e->max - e->una;
    if (e->tries == 1) e->ssthresh = umax(flight / 2, 2 * e->mss);
    e->cwnd = e->mss; e->nxt = e->una; e->dup = 0; e->fastrec = e->rtx1 = false;
    e->tmode = T_NONE;                                   /* sending again arms it */
    if (!e->wnd && e->tl) { e->tmode = T_PERSIST; e->timer = now; }
}

u32 inet_output(u32 now, int where, u8 o[INET_SEG_MAX], u32 *src, u32 *dst, u8 *proto) {
    for (u32 i = 0; i < s_nrst; i++) {
        if ((inet_is_local(s_rst[i].dst) ? INET_LOOP : INET_WIRE) != where) continue;
        kmemset(o, 0, 20);
        wr16(o, s_rst[i].sp); wr16(o + 2, s_rst[i].dp); wr32(o + 4, s_rst[i].seq); wr32(o + 8, s_rst[i].ack);
        o[12] = 5 << 4; o[13] = (u8)(F_RST | (s_rst[i].with_ack ? F_ACK : 0));
        *src = s_rst[i].src; *dst = s_rst[i].dst; *proto = INET_TCP;
        s_nrst--;
        for (u32 k = i; k < s_nrst; k++) s_rst[k] = s_rst[k + 1];
        return seal(o, 20, *src, *dst, INET_TCP, 16);
    }
    if (where == INET_WIRE && s_out) {
        dgram_t *d = s_out;
        s_out = d->next; if (!s_out) s_outt = NULL;
        s_nout--;
        if (s_outfull) { s_outfull = false; for (inet_ep_t *e = s_all; e; e = e->next) if (e->proto == INET_UDP) wake_for(e, INET_OUT); }
        u32 n = d->len + 8;
        wr16(o, d->sport); wr16(o + 2, d->port); wr16(o + 4, n);
        if (d->len) kmemcpy(o + 8, d->b, d->len);
        *src = d->src; *dst = d->dst; *proto = INET_UDP;
        mem_free(d);
        return seal(o, n, *src, *dst, INET_UDP, 6);
    }
    /* Round robin: each call goes on where the last one stopped. */
    for (int lap = 0; lap < 2; lap++) {
        inet_ep_t *e = lap ? s_all : s_cursor;
        while (e) {
            s_cursor = e->next;                          /* ep_free keeps it valid */
            if (e->proto == INET_TCP && where_of(e) == where) {
                if (e->tmode != T_NONE && cmp(now, e->timer) >= 0) {
                    bool gone = e->tmode == T_WAIT;
                    inet_ep_t *was = e;
                    tcp_timer(e, now);
                    for (e = s_all; e && e != was; e = e->next) { }
                    if (!e || gone) { e = s_cursor; continue; }
                }
                u32 n = tcp_out(e, now, o);
                if (n) { *src = e->lip; *dst = e->rip; *proto = INET_TCP; return n; }
            }
            e = s_cursor;
        }
    }
    return 0;
}

/* ── segments in ──────────────────────────────────────────────────────────── */
static void parse_syn(inet_ep_t *e, const u8 *s, u32 h) {
    u32 mss = MSS_DEFAULT; bool ws = false;
    for (u32 i = 20; i < h; ) {
        u8 k = s[i];
        if (k == 0) break;
        if (k == 1) { i++; continue; }
        if (i + 1 >= h || s[i + 1] < 2 || i + s[i + 1] > h) break;
        if (k == 2 && s[i + 1] == 4) mss = be16(s + i + 2);
        if (k == 3 && s[i + 1] == 3) { ws = true; e->sscale = (u8)umin(s[i + 2], 14); }
        i += s[i + 1];
    }
    e->mss = umin(umax(mss, 64), MSS_WIRE);
    e->scaled = ws; if (!ws) e->sscale = 0;
    e->cwnd = 10 * e->mss;
}
static void rtt_sample(inet_ep_t *e, u32 now) {
    u32 r = umax(now - e->rtt_at, 1);
    e->timing = false;
    if (!e->srtt) { e->srtt = r << 3; e->rttvar = r << 1; }
    else {
        i32 d = (i32)r - (i32)(e->srtt >> 3);
        e->srtt = (u32)((i32)e->srtt + d);
        if (d < 0) d = -d;
        e->rttvar = (u32)((i32)e->rttvar + d - (i32)(e->rttvar >> 2));
    }
    e->rto = umin(umax((e->srtt >> 3) + umax(e->rttvar, 4), RTO_MIN), RTO_MAX);
}
static void established(inet_ep_t *e, u32 now, u32 ack, u32 wnd, u32 seq) {
    if (e->timing && cmp(ack, e->rtt_seq) >= 0) rtt_sample(e, now); else e->rto = RTO_FIRST;
    e->una = e->nxt = e->max = ack;
    e->wnd = wnd; e->wl1 = seq; e->wl2 = ack;
    e->state = S_EST; e->tmode = T_NONE; e->tries = 0; e->syn_due = false;
}

/* The acknowledgement and window of a segment. False: the endpoint is gone. */
static bool tcp_ack(inet_ep_t *e, u32 now, u32 seq, u32 ack, u32 wnd, u32 n, bool fin) {
    if (cmp(ack, e->max) > 0) { e->acks = umax(e->acks, 1); return true; }
    if (cmp(ack, e->una) > 0) {
        u32 acked = ack - e->una, data = umin(acked, e->tl);
        bool fin_acked = e->fin_q && acked > data;
        bool was_full = INET_SNDBUF - e->tl < INET_SNDBUF / 4;
        e->th = (e->th + data) % INET_SNDBUF; e->tl -= data;
        e->una = ack;
        if (cmp(e->nxt, ack) < 0) e->nxt = ack;
        if (e->timing && cmp(ack, e->rtt_seq) >= 0) rtt_sample(e, now);
        e->tries = 0;
        if (e->fastrec) {
            if (cmp(ack, e->recover) >= 0) { e->fastrec = false; e->dup = 0; e->cwnd = e->ssthresh; }
            else { e->rtx1 = true; e->cwnd = umax(e->cwnd > acked ? e->cwnd - acked + e->mss : e->mss, e->mss); }
        } else {
            e->dup = 0;
            u32 grow = e->cwnd < e->ssthresh ? acked : umax(e->mss * umin(acked, e->cwnd) / e->cwnd, 1);
            e->cwnd = umin(e->cwnd + grow, CWND_MAX);
        }
        e->tmode = T_NONE;
        if (cmp(e->max, e->una) > 0) arm(e, now);
        if (was_full && INET_SNDBUF - e->tl >= INET_SNDBUF / 4) wake_for(e, INET_OUT);
        if (fin_acked) {
            if (e->state == S_FW1) { e->state = S_FW2; e->tmode = T_NONE; }
            else if (e->state == S_CLOSING) { time_wait(e, now); wake(e); }
            else if (e->state == S_LAST_ACK) { ep_end(e, 0); return false; }
        }
    } else if (ack == e->una && !n && !fin && wnd == e->wnd && e->wnd && cmp(e->max, e->una) > 0) {
        if (++e->dup == 3 && !e->fastrec) {
            e->ssthresh = umax((e->max - e->una) / 2, 2 * e->mss);
            e->cwnd = e->ssthresh + 3 * e->mss;
            e->recover = e->max; e->fastrec = e->rtx1 = true;
        } else if (e->dup > 3) e->cwnd = umin(e->cwnd + e->mss, CWND_MAX);
    }
    if (cmp(seq, e->wl1) > 0 || (seq == e->wl1 && cmp(ack, e->wl2) >= 0)) {
        e->wnd = wnd; e->wl1 = seq; e->wl2 = ack;
        if (wnd && e->tmode == T_PERSIST) { e->tmode = T_NONE; e->probe = false; e->tries = 0; }
    }
    return true;
}

static void ooo_add(inet_ep_t *e, u32 a, u32 b) {
    u32 k = 0;
    for (u32 i = 0; i < e->nooo; i++) {                 /* swallow what it touches */
        if (cmp(e->ooo[i].b, a) >= 0 && cmp(e->ooo[i].a, b) <= 0) {
            if (cmp(e->ooo[i].a, a) < 0) a = e->ooo[i].a;
            if (cmp(e->ooo[i].b, b) > 0) b = e->ooo[i].b;
        } else e->ooo[k++] = e->ooo[i];
    }
    e->nooo = k;
    if (k < NOOO) { e->ooo[k].a = a; e->ooo[k].b = b; e->nooo++; }   /* else it comes again */
}
static void tcp_data(inet_ep_t *e, u32 seq, const u8 *b, u32 n) {
    if (cmp(seq, e->rcv) < 0) { u32 k = e->rcv - seq; if (k >= n) { e->acks = umax(e->acks, 1); return; } seq += k; b += k; n -= k; }
    u32 off = seq - e->rcv, room = INET_RCVBUF - e->rl;
    if (off >= room) { e->acks = umax(e->acks, 1); return; }
    n = umin(n, room - off);
    ring_in(e->rb, INET_RCVBUF, e->rh + e->rl + off, b, n);
    if (off) { ooo_add(e, seq, seq + n); if (e->acks < 8) e->acks++; return; }
    u32 end = seq + n;
    for (u32 i = 0; i < e->nooo; ) {
        if (cmp(e->ooo[i].a, end) <= 0) { if (cmp(e->ooo[i].b, end) > 0) end = e->ooo[i].b; e->ooo[i] = e->ooo[--e->nooo]; i = 0; }
        else i++;
    }
    if (e->rd_shut) e->rh = (e->rh + (end - e->rcv)) % INET_RCVBUF;   /* nobody will read it */
    else e->rl += end - e->rcv;
    e->rcv = end;
    e->acks = umax(e->acks, 1);
    wake_for(e, INET_IN);
}

static void tcp_seg(inet_ep_t *e, u32 now, const u8 *s, u32 h, u32 len) {
    u32 seq = be32(s + 4), ack = be32(s + 8), flags = s[13], n = len - h;
    bool fin = flags & F_FIN;
    if (e->state == S_SYN_SENT) {
        if ((flags & F_ACK) && ack != e->iss + 1) { if (!(flags & F_RST)) queue_rst(e->lip, e->rip, e->lport, e->rport, ack, 0, false); return; }
        if (flags & F_RST) { if (flags & F_ACK) ep_end(e, INET_E_CONNREFUSED); return; }
        if ((flags & (F_SYN | F_ACK)) != (F_SYN | F_ACK)) return;
        e->irs = seq; e->rcv = e->edge = seq + 1;
        parse_syn(e, s, h);
        established(e, now, ack, be16(s + 14), seq);
        e->acks = 1;
        wake(e);
        return;
    }
    u32 room = INET_RCVBUF - e->rl;
    if (flags & F_RST) {
        if (seq == e->rcv) ep_end(e, e->state == S_TIME_WAIT || e->state == S_LAST_ACK || e->state == S_CLOSING ? 0 : e->state == S_CLOSE_WAIT ? INET_E_PIPE : INET_E_CONNRESET);
        else if (cmp(seq, e->rcv) > 0 && seq - e->rcv < room) e->acks = umax(e->acks, 1);     /* RFC 5961 */
        return;
    }
    if (flags & F_SYN) { if (e->state == S_SYN_RCVD && seq == e->irs) e->syn_due = true; else e->acks = umax(e->acks, 1); return; }
    if (!(flags & F_ACK)) return;
    /* Outside the window altogether: only say where we are. */
    if (cmp(seq + n + fin, e->rcv) < 0 || cmp(seq, e->rcv + room) > 0) { e->acks = umax(e->acks, 1); if (cmp(seq, e->rcv) > 0) return; }
    u32 wnd = (u32)be16(s + 14) << e->sscale;
    if (e->state == S_SYN_RCVD) {
        if (ack != e->iss + 1) { queue_rst(e->lip, e->rip, e->lport, e->rport, ack, 0, false); return; }
        established(e, now, ack, wnd, seq);
        e->ready = true; e->serial = ++s_serial;
        if (e->parent) wake_for(e->parent, INET_IN);
    } else if (!tcp_ack(e, now, seq, ack, wnd, n, fin)) return;
    bool open = e->state == S_EST || e->state == S_FW1 || e->state == S_FW2;
    if (n && open && !e->fin_in) {
        if (e->orphan && cmp(seq + n, e->rcv) > 0) { reset_peer(e); ep_end(e, INET_E_CONNRESET); return; }   /* closed: nobody reads this */
        tcp_data(e, seq, s + h, n);
    } else if (n) e->acks = umax(e->acks, 1);
    if (fin) { if (!e->fin_seen) { e->fin_seen = true; e->fin_seq = seq + n; } e->acks = umax(e->acks, 1); }
    if (e->fin_seen && !e->fin_in && e->rcv == e->fin_seq) {
        e->fin_in = true; e->rcv++; e->acks = umax(e->acks, 1);
        if (e->state == S_EST) e->state = S_CLOSE_WAIT;
        else if (e->state == S_FW1) e->state = S_CLOSING;
        else if (e->state == S_FW2) time_wait(e, now);
        wake(e);
    } else if (fin && e->state == S_TIME_WAIT) e->timer = now + MSL2;
}

static bool tcp_in(u32 now, u32 src, u32 dst, const u8 *s, u32 len) {
    if (len < 20) return true;
    u16 sp = be16(s), dp = be16(s + 2);
    if (dp >= INET_PORT_LIMIT) return false;
    u32 h = (u32)(s[12] >> 4) * 4;
    if (h < 20 || h > len || csum(src, dst, INET_TCP, s, len)) return true;
    u32 seq = be32(s + 4), flags = s[13];
    inet_ep_t *e, *l = NULL;
    for (e = s_all; e; e = e->next)
        if (e->proto == INET_TCP && e->state >= S_SYN_SENT && e->lport == dp && e->rport == sp && e->rip == src && e->lip == dst) break;
    if (e && e->state == S_TIME_WAIT && e->orphan && (flags & (F_SYN | F_ACK)) == F_SYN && cmp(seq, e->rcv) > 0) { ep_free(e); e = NULL; }
    if (e) { tcp_seg(e, now, s, h, len); return true; }
    if (flags & F_RST) return true;
    for (e = s_all; e; e = e->next)
        if (e->proto == INET_TCP && e->state == S_LISTEN && e->lport == dp && (!e->lip || e->lip == dst)) { l = e; if (e->lip) break; }
    if (l && !(flags & F_ACK)) {
        if (!(flags & F_SYN) || l->nkids >= l->backlog) return true;    /* full: the client asks again */
        inet_ep_t *k = inet_new(INET_TCP, NULL, NULL);
        if (!k) return true;
        k->lip = dst; k->lport = dp; k->rip = src; k->rport = sp; k->bound = true; k->reuse = l->reuse;
        if (!tcp_start(k)) { ep_free(k); return true; }
        k->state = S_SYN_RCVD; k->irs = seq; k->rcv = k->edge = seq + 1;
        parse_syn(k, s, h);
        k->parent = l; l->nkids++;
        return true;
    }
    if (flags & F_ACK) queue_rst(dst, src, dp, sp, be32(s + 8), 0, false);
    else queue_rst(dst, src, dp, sp, 0, seq + (len - h) + ((flags & F_SYN) ? 1 : 0) + ((flags & F_FIN) ? 1 : 0), true);
    return true;
}

bool inet_input(u32 now, u32 src, u32 dst, u8 proto, const u8 *s, u32 len) {
    if (proto == INET_TCP) return tcp_in(now, src, dst, s, len);
    if (proto != INET_UDP || len < 8) return false;
    u32 n = be16(s + 4); u16 dp = be16(s + 2);
    if (dp >= INET_PORT_LIMIT) return false;
    if (n < 8 || n > len || (be16(s + 6) && csum(src, dst, INET_UDP, s, n))) return true;
    udp_in(src, be16(s), dst, dp, s + 8, n - 8);
    return true;
}
