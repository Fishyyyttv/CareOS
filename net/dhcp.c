/* net/dhcp.c -- see dhcp.h. */
#include "dhcp.h"

#define MAGIC    0x63825363u
#define OPTS     240u                       /* where the options begin */
#define TRIES    4u                         /* questions to one server before something else is tried */
#define LEASE_MAX (24u * 86400u)            /* s: the ms clock compares spans up to 2^31 */

enum { O_PAD = 0, O_MASK = 1, O_ROUTER = 3, O_DNS = 6, O_NAME = 12, O_WANT = 50, O_LEASE = 51, O_OVERLOAD = 52,
       O_TYPE = 53, O_SERVER = 54, O_ASK = 55, O_SIZE = 57, O_T1 = 58, O_T2 = 59, O_ID = 61, O_END = 255 };

static u32  get32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void put16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }

/* ---- Packets --------------------------------------------------------------- */
u32 dhcp_build(u8 out[DHCP_MSG_MAX], u8 type, u32 xid, const u8 mac[6], u32 ciaddr, u32 want, u32 server) {
    kmemset(out, 0, DHCP_MSG_MAX);
    out[0] = 1; out[1] = 1; out[2] = 6;                          /* question, Ethernet */
    put32(out + 4, xid);
    if (!ciaddr) out[10] = 0x80;                                 /* answer to everybody: no address yet */
    put32(out + 12, ciaddr);
    kmemcpy(out + 28, mac, 6);
    put32(out + 236, MAGIC);
    u8 *o = out + OPTS;
    *o++ = O_TYPE; *o++ = 1; *o++ = type;
    *o++ = O_ID; *o++ = 7; *o++ = 1; kmemcpy(o, mac, 6); o += 6;
    if (want)   { *o++ = O_WANT;   *o++ = 4; put32(o, want);   o += 4; }
    if (server) { *o++ = O_SERVER; *o++ = 4; put32(o, server); o += 4; }
    *o++ = O_SIZE; *o++ = 2; put16(o, 576); o += 2;
    *o++ = O_NAME; *o++ = 6; kmemcpy(o, "careos", 6); o += 6;
    static const u8 ASK[] = { O_MASK, O_ROUTER, O_DNS, O_LEASE, O_SERVER, O_T1, O_T2 };
    *o++ = O_ASK; *o++ = sizeof ASK; kmemcpy(o, ASK, sizeof ASK); o += sizeof ASK;
    *o++ = O_END;
    u32 n = (u32)(o - out);
    return n < 300u ? 300u : n;                                  /* the size of a BOOTP message: some drop shorter ones */
}

/* What the options of an answer said. */
typedef struct { u8 type, overload; u32 mask, router, dns, server, lease, t1, t2; } opts_t;

static void read_opts(const u8 *p, const u8 *end, opts_t *o) {
    while (p < end && *p != O_END) {
        u8 code = *p++;
        if (code == O_PAD) continue;
        if (p >= end || p[0] > end - p - 1) return;              /* longer than what is there */
        u8 n = *p++;
        u32 v = n >= 4 ? get32(p) : 0;                           /* of a list, the first */
        switch (code) {
        case O_TYPE:     if (n) o->type = p[0]; break;
        case O_OVERLOAD: if (n) o->overload = p[0]; break;
        case O_MASK:     o->mask = v; break;
        case O_ROUTER:   o->router = v; break;
        case O_DNS:      o->dns = v; break;
        case O_SERVER:   o->server = v; break;
        case O_LEASE:    o->lease = v; break;
        case O_T1:       o->t1 = v; break;
        case O_T2:       o->t2 = v; break;
        default: break;
        }
        p += n;
    }
}

bool dhcp_parse(const u8 *m, u32 len, u32 xid, const u8 mac[6], dhcp_reply_t *r) {
    if (len < OPTS || m[0] != 2 || m[1] != 1 || m[2] != 6 || get32(m + 4) != xid || get32(m + 236) != MAGIC) return false;
    for (u32 i = 0; i < 6; i++) if (m[28 + i] != mac[i]) return false;
    opts_t o; kmemset(&o, 0, sizeof o);
    read_opts(m + OPTS, m + len, &o);
    u8 more = o.overload;                                        /* options go on in the file and server name fields */
    if (more & 1) read_opts(m + 108, m + 236, &o);
    if (more & 2) read_opts(m + 44, m + 108, &o);

    kmemset(r, 0, sizeof *r);
    r->type = o.type;
    r->lease.server = o.server;
    if (o.type == DHCP_NAK) return true;
    if ((o.type != DHCP_OFFER && o.type != DHCP_ACK) || !o.server) return false;
    dhcp_lease_t *l = &r->lease;
    l->ip = get32(m + 16);
    u32 top = l->ip >> 24;
    if (!top || top == 127 || top >= 224) return false;          /* no address for a computer */
    if (!o.lease) return false;
    l->mask = o.mask ? o.mask : top < 128 ? 0xFF000000u : top < 192 ? 0xFFFF0000u : 0xFFFFFF00u;
    l->router = o.router;
    l->dns = o.dns;
    l->lease_s = o.lease < LEASE_MAX ? o.lease : LEASE_MAX;
    l->t1_s = o.t1; l->t2_s = o.t2;
    if (!l->t1_s || l->t1_s >= l->t2_s || l->t2_s >= l->lease_s) { l->t1_s = l->lease_s / 2; l->t2_s = (u32)((u64)l->lease_s * 7 / 8); }
    return true;
}

static u32 sum(const u8 *p, u32 n, u32 s) {
    for (u32 i = 0; i < n; i++) s += i & 1 ? p[i] : (u32)p[i] << 8;
    return s;
}
static u32 checksum(u32 s) { while (s >> 16) s = (s & 0xFFFFu) + (s >> 16); return ~s & 0xFFFFu; }

u32 dhcp_frame(u8 out[DHCP_FRAME_MAX], const u8 mac[6], u32 src, const u8 *msg, u32 len) {
    if (len > DHCP_MSG_MAX) return 0;
    kmemset(out, 0xFF, 6); kmemcpy(out + 6, mac, 6); put16(out + 12, 0x0800);
    u8 *ip = out + 14, *udp = ip + 20;
    kmemset(ip, 0, 28);
    ip[0] = 0x45; put16(ip + 2, 28 + len); ip[8] = 64; ip[9] = 17;
    put32(ip + 12, src); put32(ip + 16, DHCP_BROADCAST);
    put16(ip + 10, checksum(sum(ip, 20, 0)));
    put16(udp, DHCP_CLIENT_PORT); put16(udp + 2, DHCP_SERVER_PORT); put16(udp + 4, 8 + len);
    kmemcpy(udp + 8, msg, len);
    u32 c = checksum(sum(udp, 8 + len, sum(ip + 12, 8, 17 + 8 + len)));
    put16(udp + 6, c ? c : 0xFFFFu);                             /* 0 means "none" */
    return 42 + len;
}

/* ---- The client ------------------------------------------------------------- */
static bool due(u32 now, u32 at) { return (i32)(now - at) >= 0; }

static u32 new_xid(dhcp_t *c) {                                  /* xorshift */
    u32 x = c->xid;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return c->xid = x;
}
/* 1, 2, 4 ... 64 s, each a little off, so that many computers do not ask in step. */
static u32 backoff(const dhcp_t *c) {
    u32 n = c->tries ? c->tries - 1 : 0;
    return (1000u << (n < 6 ? n : 6)) + (c->xid >> (n & 15u)) % 500u;
}
static void enter(dhcp_t *c, u8 state, u32 at) { c->state = state; c->tries = 0; c->next_ms = at; c->by_hand = false; }
static void start_over(dhcp_t *c, u32 at) { new_xid(c); enter(c, DHCP_SELECTING, at); }
static void lose(dhcp_t *c, u32 now, u32 want) { c->have = false; c->want = want; c->since_ms = now; }

void dhcp_init(dhcp_t *c, const u8 mac[6], u32 seed) {
    kmemset(c, 0, sizeof *c);
    kmemcpy(c->mac, mac, 6);
    c->xid = (seed ^ get32(mac + 2)) | 1u;
}

/* Renewing, rebinding or over, by the age of the lease. */
static u32 poll_lease(dhcp_t *c, u32 now, u8 *out, u32 *dst) {
    const dhcp_lease_t *l = &c->lease;
    u32 age = now - c->bound_ms, end = l->lease_s * 1000u, t1 = l->t1_s * 1000u, t2 = l->t2_s * 1000u;
    if (age >= end) { lose(c, now, l->ip); start_over(c, now); return 0; }
    if (c->by_hand && c->tries >= TRIES && due(now, c->next_ms)) enter(c, DHCP_BOUND, now);      /* no answer, but the lease is good */
    u8 is = age >= t2 ? DHCP_REBINDING : age >= t1 || c->by_hand ? DHCP_RENEWING : DHCP_BOUND;
    if (is != c->state) { if (c->state == DHCP_BOUND) new_xid(c); enter(c, is, now); }
    if (is == DHCP_BOUND || !due(now, c->next_ms)) return 0;

    c->tries++;
    if (c->by_hand) c->next_ms = now + backoff(c);
    else {                                                       /* half of the time left, but not all the time */
        u32 wait = ((is == DHCP_REBINDING ? end : t2) - age) / 2, least = end / 8 < 60000u ? end / 8 : 60000u;
        c->next_ms = now + (wait > least ? wait : least);
    }
    c->sent_ms = now;
    *dst = is == DHCP_REBINDING ? DHCP_BROADCAST : l->server;
    return dhcp_build(out, DHCP_REQUEST, c->xid, c->mac, l->ip, 0, 0);
}

u32 dhcp_poll(dhcp_t *c, u32 now, bool link, u8 out[DHCP_MSG_MAX], u32 *dst) {
    if (!link) {
        if (c->state != DHCP_NO_LINK) { if (c->have) lose(c, now, c->lease.ip); enter(c, DHCP_NO_LINK, now); }
        return 0;
    }
    if (c->state == DHCP_NO_LINK) { c->since_ms = now; start_over(c, now); }
    if (c->have) {
        u32 n = poll_lease(c, now, out, dst);
        if (n || c->have) return n;
    }
    if (!due(now, c->next_ms)) return 0;
    if (c->state == DHCP_REQUESTING && c->tries >= TRIES) start_over(c, now);
    c->tries++;
    c->next_ms = now + backoff(c);
    *dst = DHCP_BROADCAST;
    if (c->state == DHCP_SELECTING) return dhcp_build(out, DHCP_DISCOVER, c->xid, c->mac, 0, c->want, 0);
    c->sent_ms = now;
    return dhcp_build(out, DHCP_REQUEST, c->xid, c->mac, 0, c->offer.ip, c->offer.server);
}

void dhcp_input(dhcp_t *c, u32 now, const u8 *msg, u32 len) {
    dhcp_reply_t r;
    if (c->state == DHCP_NO_LINK || c->state == DHCP_BOUND || !dhcp_parse(msg, len, c->xid, c->mac, &r)) return;
    if (c->state == DHCP_SELECTING) {                            /* the first offer will do */
        if (r.type != DHCP_OFFER) return;
        c->offer = r.lease;
        enter(c, DHCP_REQUESTING, now);
        return;
    }
    if (c->state == DHCP_REQUESTING && r.lease.server && r.lease.server != c->offer.server) return;
    if (r.type == DHCP_NAK) {
        if (c->have) lose(c, now, 0);
        c->want = 0;
        start_over(c, now + 1000u);                              /* not at once: it may say no again */
    } else if (r.type == DHCP_ACK && (c->have || c->tries)) {
        c->lease = r.lease;
        c->have = true;
        c->bound_ms = c->sent_ms;
        enter(c, DHCP_BOUND, now);
    }
}

void dhcp_renew(dhcp_t *c, u32 now) {
    if (c->state == DHCP_NO_LINK) return;
    if (!c->have) { c->since_ms = now; start_over(c, now); return; }
    if (c->state == DHCP_REBINDING) { c->next_ms = now; return; }
    new_xid(c);
    enter(c, DHCP_RENEWING, now);
    c->by_hand = true;
}

bool dhcp_silent(const dhcp_t *c, u32 now) { return !c->have && c->state != DHCP_NO_LINK && now - c->since_ms >= DHCP_SILENT_MS; }

u32 dhcp_left_s(const dhcp_t *c, u32 now) {
    u32 age = (now - c->bound_ms) / 1000u;
    return c->have && age < c->lease.lease_s ? c->lease.lease_s - age : 0;
}
