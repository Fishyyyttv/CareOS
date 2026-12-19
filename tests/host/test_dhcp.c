/* tests/host/test_dhcp.c -- the DHCP client: its packets byte for byte, what it
 * takes from answers (and what it refuses), and its timing against a server
 * that answers, refuses, keeps silent or goes away. Every check is reported, so
 * one run shows all that is wrong. */
#include "dhcp.h"

static int bad;
static const char *in;
#define CHECK(x) do { if (!(x)) { bad++; printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, in, #x); } } while (0)

static const u8 MAC[6] = { 0x52, 0x54, 0x00, 0xAB, 0xCD, 0xEF };
#define IP(a, b, c, d) (((u32)(a) << 24) | ((u32)(b) << 16) | ((u32)(c) << 8) | (u32)(d))
#define SRV  IP(192, 168, 77, 2)
#define ADDR IP(192, 168, 77, 15)

static u32 rd32(const u8 *p) { return IP(p[0], p[1], p[2], p[3]); }
static void wr32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

/* Option `code` of a message, NULL when it is not there. */
static const u8 *opt(const u8 *m, u32 len, u8 code, u8 *n) {
    for (u32 o = 240; o + 1 < len && m[o] != 255; ) {
        if (!m[o]) { o++; continue; }
        if (m[o] == code) { if (n) *n = m[o + 1]; return m + o + 2; }
        o += 2u + m[o + 1];
    }
    return NULL;
}
static u32 opt32(const u8 *m, u32 len, u8 code) { u8 n; const u8 *p = opt(m, len, code, &n); return p && n >= 4 ? rd32(p) : 0; }
static u8 type_of(const u8 *m, u32 len) { const u8 *p = opt(m, len, 53, NULL); return p ? *p : 0; }

/* ---- A server ---- */
typedef struct { u8 b[600]; u32 n; } msg_t;
static void head(msg_t *m, u8 type, u32 xid, u32 yiaddr, u32 server) {
    memset(m, 0, sizeof *m);
    m->b[0] = 2; m->b[1] = 1; m->b[2] = 6;
    wr32(m->b + 4, xid); wr32(m->b + 16, yiaddr);
    memcpy(m->b + 28, MAC, 6);
    wr32(m->b + 236, 0x63825363u);
    m->n = 240;
    m->b[m->n++] = 53; m->b[m->n++] = 1; m->b[m->n++] = type;
    if (server) { m->b[m->n++] = 54; m->b[m->n++] = 4; wr32(m->b + m->n, server); m->n += 4; }
}
static void add32(msg_t *m, u8 code, u32 v) { m->b[m->n++] = code; m->b[m->n++] = 4; wr32(m->b + m->n, v); m->n += 4; }
static void end(msg_t *m) { m->b[m->n++] = 255; }
static msg_t answer(u8 type, u32 xid, u32 ip, u32 lease_s) {
    msg_t m; head(&m, type, xid, type == DHCP_NAK ? 0 : ip, SRV);
    if (type != DHCP_NAK) {
        add32(&m, 1, IP(255, 255, 255, 0)); add32(&m, 3, IP(192, 168, 77, 2)); add32(&m, 6, IP(192, 168, 77, 3));
        add32(&m, 51, lease_s);
    }
    end(&m);
    return m;
}

/* ---- Packets ---- */
static void packets_out(void) {
    in = "discover";
    u8 m[DHCP_MSG_MAX]; u8 n = 0;
    u32 len = dhcp_build(m, DHCP_DISCOVER, 0x12345678u, MAC, 0, 0, 0);
    CHECK(len >= 300 && len <= DHCP_MSG_MAX);                    /* old servers drop shorter ones */
    if (len < 300) return;
    CHECK(m[0] == 1 && m[1] == 1 && m[2] == 6 && m[3] == 0);
    CHECK(rd32(m + 4) == 0x12345678u);
    CHECK(m[10] == 0x80 && m[11] == 0);                          /* answer to everybody: no address yet */
    CHECK(rd32(m + 12) == 0 && rd32(m + 16) == 0 && rd32(m + 20) == 0 && rd32(m + 24) == 0);
    CHECK(!memcmp(m + 28, MAC, 6));
    CHECK(rd32(m + 236) == 0x63825363u);
    CHECK(type_of(m, len) == DHCP_DISCOVER);
    const u8 *id = opt(m, len, 61, &n);
    CHECK(id && n == 7 && id[0] == 1 && !memcmp(id + 1, MAC, 6));
    const u8 *ask = opt(m, len, 55, &n);
    CHECK(ask && memchr(ask, 1, n) && memchr(ask, 3, n) && memchr(ask, 6, n) && memchr(ask, 51, n) && memchr(ask, 54, n));
    CHECK(!opt(m, len, 50, NULL) && !opt(m, len, 54, NULL));

    in = "request";
    len = dhcp_build(m, DHCP_REQUEST, 7, MAC, 0, ADDR, SRV);
    CHECK(type_of(m, len) == DHCP_REQUEST && opt32(m, len, 50) == ADDR && opt32(m, len, 54) == SRV && rd32(m + 12) == 0);

    in = "renewal";
    len = dhcp_build(m, DHCP_REQUEST, 7, MAC, ADDR, 0, 0);
    CHECK(rd32(m + 12) == ADDR && m[10] == 0);                   /* it can be reached at its address */
    CHECK(!opt(m, len, 50, NULL) && !opt(m, len, 54, NULL));     /* RFC 2131, 4.3.6: must not be there */
}

static u16 sum16(const u8 *p, u32 n, u32 s) {
    for (u32 i = 0; i + 1 < n; i += 2) s += (u32)p[i] << 8 | p[i + 1];
    if (n & 1) s += (u32)p[n - 1] << 8;
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)s;
}
static void frames(void) {
    in = "frame";
    u8 m[DHCP_MSG_MAX], f[DHCP_FRAME_MAX];
    for (u32 odd = 0; odd < 2; odd++) {
        memset(m, 0, sizeof m);
        u32 len = dhcp_build(m, DHCP_DISCOVER, 1, MAC, 0, 0, 0);
        if (!len) { CHECK(len); return; }
        len -= odd;
        u32 src = odd ? ADDR : 0, n = dhcp_frame(f, MAC, src, m, len);
        CHECK(n == 42 + len);
        static const u8 ALL[6] = { 255, 255, 255, 255, 255, 255 };
        CHECK(!memcmp(f, ALL, 6) && !memcmp(f + 6, MAC, 6) && f[12] == 8 && f[13] == 0);
        CHECK(f[14] == 0x45 && (u32)(f[16] << 8 | f[17]) == 28 + len && f[23] == 17);
        CHECK(rd32(f + 26) == src && rd32(f + 30) == DHCP_BROADCAST);
        CHECK(sum16(f + 14, 20, 0) == 0xFFFF);
        CHECK((f[34] << 8 | f[35]) == 68 && (f[36] << 8 | f[37]) == 67 && (u32)(f[38] << 8 | f[39]) == 8 + len);
        CHECK(f[40] | f[41]);                                     /* 0 would say: no checksum */
        CHECK(sum16(f + 34, 8 + len, sum16(f + 26, 8, 17 + 8 + len)) == 0xFFFF);
        CHECK(!memcmp(f + 42, m, len));
    }
}

static void packets_in(void) {
    dhcp_reply_t r; msg_t m;
    in = "offer";
    m = answer(DHCP_OFFER, 9, ADDR, 86400);
    memset(&r, 0xEE, sizeof r);
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r));
    CHECK(r.type == DHCP_OFFER && r.lease.ip == ADDR && r.lease.mask == IP(255, 255, 255, 0) && r.lease.router == SRV);
    CHECK(r.lease.dns == IP(192, 168, 77, 3) && r.lease.server == SRV && r.lease.lease_s == 86400);
    CHECK(r.lease.t1_s == 43200 && r.lease.t2_s == 75600);       /* a half and seven eighths, when not given */

    in = "several routers and name servers";
    head(&m, DHCP_ACK, 9, ADDR, SRV);
    m.b[m.n++] = 0;                                              /* padding between options */
    m.b[m.n++] = 3; m.b[m.n++] = 8; wr32(m.b + m.n, IP(192, 168, 77, 1)); wr32(m.b + m.n + 4, IP(192, 168, 77, 9)); m.n += 8;
    m.b[m.n++] = 6; m.b[m.n++] = 8; wr32(m.b + m.n, IP(9, 9, 9, 9)); wr32(m.b + m.n + 4, IP(1, 1, 1, 1)); m.n += 8;
    add32(&m, 51, 1000); add32(&m, 58, 300); add32(&m, 59, 800); end(&m);
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r) && r.type == DHCP_ACK && r.lease.router == IP(192, 168, 77, 1) && r.lease.dns == IP(9, 9, 9, 9));
    CHECK(r.lease.t1_s == 300 && r.lease.t2_s == 800);
    CHECK(r.lease.mask == IP(255, 255, 255, 0));                 /* none given: by class */

    in = "nothing optional";
    head(&m, DHCP_ACK, 9, IP(10, 1, 2, 3), SRV); add32(&m, 51, 60); add32(&m, 58, 70); add32(&m, 59, 20); end(&m);
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r) && r.lease.router == 0 && r.lease.dns == 0 && r.lease.mask == IP(255, 0, 0, 0));
    CHECK(r.lease.t1_s == 30 && r.lease.t2_s == 52);             /* senseless times are not used */

    in = "for ever";
    m = answer(DHCP_ACK, 9, ADDR, 0xFFFFFFFFu);
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r) && r.lease.lease_s <= 24u * 86400u && r.lease.lease_s >= 86400u);      /* fits the ms clock */

    in = "options in the file and name fields";
    head(&m, DHCP_ACK, 9, ADDR, SRV); m.b[m.n++] = 52; m.b[m.n++] = 1; m.b[m.n++] = 3; end(&m);
    m.b[108] = 51; m.b[109] = 4; wr32(m.b + 110, 500); m.b[114] = 255;
    m.b[44] = 3; m.b[45] = 4; wr32(m.b + 46, IP(192, 168, 77, 7)); m.b[50] = 255;
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r) && r.lease.lease_s == 500 && r.lease.router == IP(192, 168, 77, 7));

    in = "nak";
    m = answer(DHCP_NAK, 9, 0, 0);
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r) && r.type == DHCP_NAK && r.lease.server == SRV);

    in = "refused";
    m = answer(DHCP_OFFER, 9, ADDR, 100);
    CHECK(!dhcp_parse(m.b, m.n, 8, MAC, &r));                    /* another question */
    static const u8 OTHER[6] = { 0x52, 0x54, 0, 1, 2, 3 };
    CHECK(!dhcp_parse(m.b, m.n, 9, OTHER, &r));                  /* another computer */
    m.b[0] = 1; CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r)); m.b[0] = 2;       /* another client's question */
    m.b[236] ^= 1; CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r)); m.b[236] ^= 1;
    CHECK(dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_OFFER, 9, 0, 100);                     CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_ACK, 9, 0xFFFFFFFFu, 100);             CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_ACK, 9, IP(127, 0, 0, 1), 100);        CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_ACK, 9, IP(224, 0, 0, 1), 100);        CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_ACK, 9, ADDR, 0);                      CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    m = answer(DHCP_DISCOVER, 9, ADDR, 100);               CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));
    head(&m, DHCP_OFFER, 9, ADDR, 0); add32(&m, 51, 100); end(&m); CHECK(!dhcp_parse(m.b, m.n, 9, MAC, &r));      /* whose? */

    /* Cut off anywhere, or with lengths that lie: never read past the end (the
     * address sanitizer watches: each copy is exactly as long as it says). */
    in = "cut off";
    m = answer(DHCP_ACK, 9, ADDR, 100);
    for (u32 n = 0; n <= m.n; n++) {
        u8 *cut = malloc(n ? n : 1); memcpy(cut, m.b, n);
        bool ok = dhcp_parse(cut, n, 9, MAC, &r);
        if (n < 240) CHECK(!ok);
        free(cut);
    }
    in = "noise";
    u32 x = 1;
    for (u32 k = 0; k < 20000; k++) {
        u8 *p = malloc(m.n); memcpy(p, m.b, m.n);
        for (u32 j = 0; j < 4; j++) { x = x * 1103515245u + 12345u; p[(x >> 8) % m.n] = (u8)(x >> 24); }
        dhcp_parse(p, m.n, 9, MAC, &r);
        free(p);
    }
}

/* ---- The client against a server ---- */
typedef struct { u32 t, dst, len; u8 type; u8 m[DHCP_MSG_MAX]; } sent_t;
static dhcp_t c;
static u32 now;
static bool link;

/* Runs the client until it sends something or `until` has come. */
static bool next(u32 until, sent_t *s) {
    for (; (i32)(until - now) >= 0; now += 100) {
        memset(s, 0, sizeof *s);
        s->len = dhcp_poll(&c, now, link, s->m, &s->dst);
        if (s->len) { s->t = now; s->type = type_of(s->m, s->len); return true; }
    }
    return false;
}
static void reply(u8 type, u32 ip, u32 lease_s) { msg_t m = answer(type, c.xid, ip, lease_s); dhcp_input(&c, now, m.b, m.n); }
static void start(u32 t0) { now = t0; link = true; dhcp_init(&c, MAC, 99); }
static bool bind(u32 t0, u32 lease_s) {
    sent_t s;
    start(t0);
    if (!next(now + 1000, &s) || s.type != DHCP_DISCOVER) return false;
    reply(DHCP_OFFER, ADDR, lease_s);
    if (!next(now + 1000, &s) || s.type != DHCP_REQUEST) return false;
    reply(DHCP_ACK, ADDR, lease_s);
    return c.state == DHCP_BOUND && c.have;
}

static void handshake(void) {
    sent_t s;
    in = "handshake";
    start(500);
    CHECK(c.state == DHCP_NO_LINK && !c.have);
    CHECK(next(now, &s) && s.type == DHCP_DISCOVER && s.dst == DHCP_BROADCAST);        /* at once */
    CHECK(c.state == DHCP_SELECTING);
    u32 xid = rd32(s.m + 4);
    reply(DHCP_OFFER, ADDR, 3600);
    CHECK(!c.have);                                              /* an offer is not a lease */
    CHECK(next(now, &s) && s.type == DHCP_REQUEST && s.dst == DHCP_BROADCAST && rd32(s.m + 4) == xid);
    CHECK(opt32(s.m, s.len, 50) == ADDR && opt32(s.m, s.len, 54) == SRV);
    reply(DHCP_ACK, ADDR, 3600);
    CHECK(c.state == DHCP_BOUND && c.have && c.lease.ip == ADDR && c.lease.router == SRV);
    CHECK(dhcp_left_s(&c, now) == 3600);
    CHECK(!next(now + 1700000, &s));                             /* quiet until half of it is over */

    in = "another server's offer comes later";
    start(0);
    next(now, &s); reply(DHCP_OFFER, ADDR, 3600); next(now, &s);
    reply(DHCP_OFFER, IP(10, 9, 9, 9), 3600);
    CHECK(c.state == DHCP_REQUESTING && c.offer.ip == ADDR);
    msg_t m; head(&m, DHCP_NAK, c.xid, 0, IP(10, 9, 9, 1)); end(&m); dhcp_input(&c, now, m.b, m.n);
    CHECK(c.state == DHCP_REQUESTING);                           /* not the one that was asked */

    in = "an ACK nobody asked for";
    start(0); next(now, &s); reply(DHCP_ACK, ADDR, 3600);
    CHECK(c.state == DHCP_SELECTING && !c.have);
}

static void silence(void) {
    sent_t s; u32 last, gap = 0;
    in = "silence";
    start(1000);
    CHECK(!dhcp_silent(&c, now));
    if (!next(now, &s)) { CHECK(!"nothing sent"); return; }
    last = s.t;
    u32 xid = rd32(s.m + 4);
    for (u32 i = 0; i < 12; i++) {
        bool went = next(now + 100000, &s);
        CHECK(went && s.type == DHCP_DISCOVER && rd32(s.m + 4) == xid);
        if (!went) return;
        u32 g = s.t - last;
        CHECK(g >= 900 && g <= 70000 && g + 2200 >= gap);        /* further and further apart, never giving up */
        if (i < 2) CHECK(g < 4000);
        gap = g; last = s.t;
    }
    CHECK(gap >= 50000);
    CHECK(dhcp_silent(&c, now) && !c.have);
    start(0); next(now, &s);
    CHECK(!dhcp_silent(&c, DHCP_SILENT_MS - 200) && dhcp_silent(&c, DHCP_SILENT_MS + 200));

    in = "a server that comes late";
    now = DHCP_SILENT_MS + 200; CHECK(next(now + 70000, &s));
    reply(DHCP_OFFER, ADDR, 3600); next(now, &s); reply(DHCP_ACK, ADDR, 3600);
    CHECK(c.have && !dhcp_silent(&c, now + 60000));

    in = "an offer and then nothing";
    start(0); next(now, &s); reply(DHCP_OFFER, ADDR, 3600);
    u32 asked = 0;
    while (next(now + 70000, &s) && s.type == DHCP_REQUEST && asked < 20) asked++;
    CHECK(asked >= 2 && asked <= 5 && s.type == DHCP_DISCOVER);  /* it starts over */
    CHECK(dhcp_silent(&c, now));
}

static void refusal(void) {
    sent_t s;
    in = "nak to the request";
    start(0); next(now, &s); u32 xid = rd32(s.m + 4); reply(DHCP_OFFER, ADDR, 3600); next(now, &s); reply(DHCP_NAK, 0, 0);
    CHECK(c.state == DHCP_SELECTING && !c.have);
    u32 t = now;
    CHECK(next(now + 5000, &s) && s.type == DHCP_DISCOVER && rd32(s.m + 4) != xid && s.t - t >= 500);      /* no storm */
    CHECK(!opt(s.m, s.len, 50, NULL));                           /* not for that address again */

    in = "nak to the renewal";
    CHECK(bind(0, 1000));
    CHECK(next(now + 600000, &s) && s.type == DHCP_REQUEST);
    reply(DHCP_NAK, 0, 0);
    CHECK(!c.have && c.state == DHCP_SELECTING);                 /* the address is given up at once */
}

static void renewal(u32 t0) {
    sent_t s;
    in = t0 ? "renewal as the clock wraps" : "renewal";
    CHECK(bind(t0, 1000));
    u32 b = now;
    CHECK(next(b + 600000, &s) && s.type == DHCP_REQUEST);
    CHECK(s.t - b >= 490000 && s.t - b <= 510000);
    CHECK(s.dst == SRV && rd32(s.m + 12) == ADDR && c.state == DHCP_RENEWING && c.have);
    reply(DHCP_ACK, ADDR, 1000);
    CHECK(c.state == DHCP_BOUND && dhcp_left_s(&c, now) == 1000);
    b = now;

    in = "the server has gone";
    u32 uni = 0, all = 0;
    while (next(b + 1100000, &s) && s.type == DHCP_REQUEST) {
        CHECK(c.have);
        if (s.dst == SRV) { uni++; CHECK(!all && s.t - b < 876000); }
        else { all++; CHECK(s.dst == DHCP_BROADCAST && s.t - b >= 874000 && rd32(s.m + 12) == ADDR); }
    }
    CHECK(uni >= 2 && uni <= 12 && all >= 1 && all <= 6);
    CHECK(s.type == DHCP_DISCOVER && !c.have && s.t - b >= 999000 && s.t - b <= 1002000);    /* over: not one second longer */
    CHECK(opt32(s.m, s.len, 50) == ADDR);                        /* the same one, if possible */

    in = "somebody else takes the lease over";
    CHECK(bind(t0, 1000)); b = now;
    while (next(b + 1100000, &s) && s.dst == SRV) { }
    CHECK(c.state == DHCP_REBINDING);
    msg_t m; head(&m, DHCP_ACK, c.xid, ADDR, IP(192, 168, 77, 4)); add32(&m, 51, 400); end(&m); dhcp_input(&c, now, m.b, m.n);
    CHECK(c.state == DHCP_BOUND && c.lease.server == IP(192, 168, 77, 4) && c.lease.lease_s == 400);

    in = "a lease counts from the question";
    CHECK(bind(t0, 100));
    next(now + 60000, &s); now += 3000; reply(DHCP_ACK, ADDR, 100);
    CHECK(dhcp_left_s(&c, now) == 97);
}

static void by_hand(void) {
    sent_t s;
    in = "asked to renew";
    CHECK(bind(0, 86400));
    now += 60000;
    u32 xid = c.xid;
    dhcp_renew(&c, now);
    CHECK(c.have);                                               /* goes on working meanwhile */
    CHECK(next(now, &s) && s.type == DHCP_REQUEST && rd32(s.m + 12) == ADDR && rd32(s.m + 4) != xid);
    reply(DHCP_ACK, ADDR, 86400);
    CHECK(c.state == DHCP_BOUND && dhcp_left_s(&c, now) == 86400);

    in = "asked to renew, no answer";
    dhcp_renew(&c, now);
    u32 t = now, n = 0;
    while (next(t + 60000, &s)) n++;
    CHECK(n >= 2 && n <= 5 && c.state == DHCP_BOUND && c.have);  /* the lease is still good */
    u32 left = dhcp_left_s(&c, now);
    CHECK(left > 86300 && left < 86400);

    in = "asked while there is no lease";
    start(0); for (u32 i = 0; i < 8; i++) next(now + 70000, &s);
    dhcp_renew(&c, now);
    CHECK(next(now, &s) && s.type == DHCP_DISCOVER && !dhcp_silent(&c, now));       /* at once, not in a minute */

    in = "asked while there is no link";
    start(0); link = false; next(now + 1000, &s);
    dhcp_renew(&c, now);
    CHECK(!next(now + 5000, &s) && c.state == DHCP_NO_LINK);
}

static void cable(void) {
    sent_t s;
    in = "no cable at first";
    start(0); link = false;
    CHECK(!next(60000, &s) && c.state == DHCP_NO_LINK && !dhcp_silent(&c, now));
    link = true;
    u32 t = now;
    CHECK(next(now + 1000, &s) && s.type == DHCP_DISCOVER && s.t == t && !dhcp_silent(&c, now));

    in = "cable pulled";
    CHECK(bind(0, 86400));
    now += 5000; link = false; next(now, &s);
    CHECK(!c.have && c.state == DHCP_NO_LINK && dhcp_left_s(&c, now) == 0);
    now += 5000; link = true;
    CHECK(next(now, &s) && s.type == DHCP_DISCOVER && opt32(s.m, s.len, 50) == ADDR);
    reply(DHCP_OFFER, ADDR, 86400); next(now, &s);
    link = false; next(now + 100, &s); reply(DHCP_ACK, ADDR, 86400);
    CHECK(!c.have);                                              /* too late: the cable is out */
}

int main(void) {
    packets_out();
    frames();
    packets_in();
    handshake();
    silence();
    refusal();
    renewal(0);
    renewal(0xFFFFFFFFu - 700000u);
    by_hand();
    cable();
    if (bad) { printf("test_dhcp: %d checks failed\n", bad); return 1; }
    printf("test_dhcp: all passed\n");
    return 0;
}
