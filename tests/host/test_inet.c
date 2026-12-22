/* tests/host/test_inet.c -- the TCP/UDP engine against itself over a link that
 * loses, repeats and reorders segments. Time is simulated. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "inet.h"

long inet_test_allocs;                         /* inet.c's allocator counts here */
static int bad;
static const char *in = "?";
#define CHECK(x) do { if (!(x)) { bad++; printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, in, #x); } } while (0)
#define LO 0x7F000001u

/* ── the link ── */
typedef struct { u32 at, src, dst, len; u8 proto; u8 b[INET_SEG_MAX]; } pkt_t;
#define QMAX 4096
static pkt_t *q[QMAX]; static int qn;
static u32 now, delay = 5;
static int p_loss, p_dup, p_reorder;           /* percent */
static int (*filter)(const pkt_t *);           /* 1: drop this one */
static u32 passed;
static u32 rnd(void) { static u32 s = 12345; s = s * 1103515245u + 12345u; return s >> 16 & 0x7fff; }
static void put(const pkt_t *p, u32 at) { if (qn == QMAX) return; pkt_t *c = malloc(sizeof *c); *c = *p; c->at = at; q[qn++] = c; }
static void step(void) {
    pkt_t p;
    while ((p.len = inet_output(now, INET_LOOP, p.b, &p.src, &p.dst, &p.proto))) {
        passed++;
        if (filter && filter(&p)) continue;
        if ((int)(rnd() % 100) < p_loss) continue;
        put(&p, now + delay + ((int)(rnd() % 100) < p_reorder ? 7 : 0));
        if ((int)(rnd() % 100) < p_dup) put(&p, now + delay + 3);
    }
    now++;
    for (int i = 0; i < qn; ) {
        if ((i32)(now - q[i]->at) < 0) { i++; continue; }
        pkt_t *c = q[i]; memmove(q + i, q + i + 1, (size_t)(--qn - i) * sizeof *q);
        inet_input(now, c->src, c->dst, c->proto, c->b, c->len);
        free(c);
    }
}
static void run(u32 ms) { while (ms--) step(); }
static void clean(void) { p_loss = p_dup = p_reorder = 0; filter = NULL; delay = 5; }
static u16 rd16(const u8 *b) { return (u16)(b[0] << 8 | b[1]); }

static inet_ep_t *listener(u16 port, u32 backlog) {
    inet_ep_t *l = inet_new(INET_TCP, NULL, NULL);
    CHECK(l && inet_bind(l, LO, port, true) == 0 && inet_listen(l, backlog) == 0);
    return l;
}
static void pair(u16 port, inet_ep_t **a, inet_ep_t **b) {
    inet_ep_t *l = listener(port, 4);
    *a = inet_new(INET_TCP, NULL, NULL);
    CHECK(inet_connect(*a, LO, port, now) == -INET_E_INPROGRESS);
    *b = NULL;
    for (int i = 0; i < 60000 && !*b; i++) { step(); *b = inet_accept(l, NULL, NULL); }
    CHECK(*b != NULL);
    for (int i = 0; i < 20000 && !(inet_ready(*a) & INET_OUT); i++) step();
    inet_close(l);
}
static u8 pat(u32 i, u32 k) { return (u8)(i * 31 + (i >> 8) * 7 + (i >> 16) * 13 + k); }

/* n bytes from a to b and n back, at once; both ends check every byte. */
static u32 bulk(inet_ep_t *a, inet_ep_t *b, u32 n) {
    static u8 t[20000];
    u32 sa = 0, sb = 0, ra = 0, rb = 0, t0 = now;
    while ((ra < n || rb < n) && now - t0 < 400000) {
        for (int k = 0; k < 2; k++) {
            inet_ep_t *e = k ? b : a; u32 *s = k ? &sb : &sa, *r = k ? &rb : &ra;
            u32 w = n - *s < sizeof t ? n - *s : (u32)sizeof t;
            for (u32 i = 0; i < w; i++) t[i] = pat(*s + i, (u32)k);
            i64 x = w ? inet_send(e, t, w) : 0;
            if (x > 0) *s += (u32)x; else CHECK(x == 0 || x == -INET_E_AGAIN);
            while ((x = inet_recv(e, t, 1 + rnd() % 9000, false)) > 0) {
                for (i64 i = 0; i < x; i++) if (t[i] != pat(*r + (u32)i, (u32)!k)) { CHECK(!"byte differs"); return 0; }
                *r += (u32)x;
            }
            CHECK(x == -INET_E_AGAIN);
            if (x != -INET_E_AGAIN) return 0;
        }
        step();
    }
    CHECK(ra == n && rb == n);
    return now - t0;
}
static void drain(void) { clean(); run(130000); CHECK(inet_count(INET_LOOP) == 0); CHECK(inet_test_allocs == 0); inet_test_allocs = 0; }

static void t_handshake(void) {
    inet_ep_t *a, *b; pair(8000, &a, &b);
    u32 l1, r1, l2, r2; u16 lp1, rp1, lp2, rp2;
    inet_names(a, &l1, &lp1, &r1, &rp1); inet_names(b, &l2, &lp2, &r2, &rp2);
    CHECK(l1 == LO && r1 == LO && rp1 == 8000 && lp2 == 8000 && lp1 == rp2 && lp1 >= 32768 && lp1 < 49152);
    CHECK(inet_connected(a) && inet_connected(b) && inet_ready(a) == INET_OUT);
    CHECK(inet_connect(a, LO, 8000, now) == -INET_E_ISCONN);
    CHECK(inet_send(a, "hello", 5) == 5); run(20);
    CHECK(inet_unread(b) == 5 && (inet_ready(b) & INET_IN));
    char t[8]; CHECK(inet_recv(b, t, 8, true) == 5 && inet_recv(b, t, 8, false) == 5 && !memcmp(t, "hello", 5));
    CHECK(inet_recv(b, t, 8, false) == -INET_E_AGAIN);
    inet_close(a); inet_close(b);
}
static void t_bulk_clean(void) { inet_ep_t *a, *b; pair(8001, &a, &b); u32 ms = bulk(a, b, 1 << 20); CHECK(ms < 3000); inet_close(a); inet_close(b); }
static void t_bulk_lossy(void) {
    p_loss = 5; p_reorder = 5; p_dup = 2;
    inet_ep_t *a, *b; pair(8002, &a, &b);
    u32 ms = bulk(a, b, 1 << 20); CHECK(ms < 120000);
    printf("  bulk_lossy: 1 MiB each way in %u simulated ms\n", ms);
    inet_close(a); inet_close(b);
}
static int gap_n;
static int drop_second_data(const pkt_t *p) { u32 h = (p->b[12] >> 4) * 4u; return p->len > h && ++gap_n == 2; }
static void t_fin_after_gap(void) {
    inet_ep_t *a, *b; pair(8003, &a, &b);
    static u8 t[8000], g[9000]; for (u32 i = 0; i < sizeof t; i++) t[i] = pat(i, 9);
    gap_n = 0; filter = drop_second_data;
    CHECK(inet_send(a, t, sizeof t) == sizeof t); inet_close(a);
    u32 got = 0; i64 x = 0;
    for (int i = 0; i < 5000; i++) { step(); while ((x = inet_recv(b, g + got, sizeof g - got, false)) > 0) got += (u32)x; if (x == 0) break; }
    CHECK(x == 0 && got == sizeof t && !memcmp(t, g, sizeof t) && gap_n >= 2);
    inet_close(b);
}
static void t_half_close(void) {
    inet_ep_t *a, *b; pair(8004, &a, &b); char t[8];
    CHECK(inet_shutdown(a, false, true) == 0); run(30);
    CHECK(inet_recv(b, t, 8, false) == 0 && (inet_ready(b) & (INET_IN | INET_RDHUP)) == (INET_IN | INET_RDHUP) && !(inet_ready(b) & INET_HUP));
    CHECK(inet_send(a, "x", 1) == -INET_E_PIPE);
    CHECK(inet_send(b, "late", 4) == 4); run(30);
    CHECK(inet_recv(a, t, 8, false) == 4 && !memcmp(t, "late", 4));
    CHECK(inet_shutdown(b, false, true) == 0); run(30);
    CHECK(inet_recv(a, t, 8, false) == 0 && (inet_ready(a) & INET_HUP) && (inet_ready(b) & INET_HUP));
    inet_close(a); inet_close(b);
}
static void t_zero_window(void) {
    inet_ep_t *a, *b; pair(8005, &a, &b);
    static u8 t[4096], g[4096]; u32 s = 0, r = 0;
    for (int i = 0; i < 10000; i++) { for (u32 k = 0; k < sizeof t; k++) t[k] = pat(s + k, 1); i64 x = inet_send(a, t, sizeof t); if (x > 0) s += (u32)x; step(); }
    CHECK(s <= INET_RCVBUF + INET_SNDBUF && s >= INET_RCVBUF && !(inet_ready(a) & INET_OUT));
    u32 before = passed; run(20000); CHECK(passed - before < 60);          /* probes, not a storm */
    filter = NULL; u32 want = s + 300000, ok = 1;
    for (int i = 0; i < 60000 && r < want; i++) {
        if (s < want) { u32 w = want - s < sizeof t ? want - s : (u32)sizeof t; for (u32 k = 0; k < w; k++) t[k] = pat(s + k, 1); i64 x = inet_send(a, t, w); if (x > 0) s += (u32)x; }
        i64 x = inet_recv(b, g, sizeof g, false);
        for (i64 k = 0; k < x; k++) if (g[k] != pat(r + (u32)k, 1)) ok = 0;
        if (x > 0) r += (u32)x;
        step();
    }
    CHECK(r == want && ok);
    inet_close(a); inet_close(b);
}
static int from_b_only(const pkt_t *p) { return rd16(p->b) == 8012; }
static void t_lost_window_update(void) {       /* the reader makes room, and the segment that says so is lost */
    inet_ep_t *a, *b; pair(8012, &a, &b); static u8 g[INET_RCVBUF]; u32 s = 0;
    for (int i = 0; i < 3000; i++) { i64 x = inet_send(a, g, 4096); if (x > 0) s += (u32)x; step(); }
    filter = from_b_only; u32 r = 0; i64 x; while ((x = inet_recv(b, g, sizeof g, false)) > 0) r += (u32)x;
    run(100); filter = NULL; CHECK(r == INET_RCVBUF && inet_unread(b) <= 1);
    u32 t0 = now; while (r < s && now - t0 < 90000) { step(); while ((x = inet_recv(b, g, sizeof g, false)) > 0) r += (u32)x; }
    CHECK(r == s && now - t0 < 65000);
    inet_close(a); inet_close(b);
}
static void t_prompt_window_update(void) {     /* and when it is not lost, sending goes on at once */
    inet_ep_t *a, *b; pair(8013, &a, &b); static u8 g[INET_RCVBUF];
    for (int i = 0; i < 3000; i++) { inet_send(a, g, 4096); step(); }
    while (inet_recv(b, g, sizeof g, false) > 0) { }
    run(2 * delay + 4); CHECK(inet_unread(b) > 0);
    while (inet_recv(b, g, sizeof g, false) > 0) { }
    inet_close(a); inet_close(b);
}
static void t_refused(void) {
    inet_ep_t *a = inet_new(INET_TCP, NULL, NULL);
    CHECK(inet_connect(a, LO, 9, now) == -INET_E_INPROGRESS); CHECK(inet_connecting(a) && inet_ready(a) == 0);
    run(2 * delay + 4);
    CHECK(inet_ready(a) & INET_ERR); CHECK(inet_take_error(a) == INET_E_CONNREFUSED && inet_take_error(a) == 0);
    inet_close(a);
}
static int drop_all(const pkt_t *p) { (void)p; return 1; }
static void t_syn_timeout(void) {
    inet_ep_t *a = inet_new(INET_TCP, NULL, NULL); filter = drop_all; u32 t0 = now;
    inet_connect(a, LO, 9, now); while (inet_connecting(a) && now - t0 < 200000) step();
    CHECK(now - t0 >= 15000 && now - t0 <= 130000 && inet_take_error(a) == INET_E_TIMEDOUT);
    inet_close(a);
}
static void t_reset(void) {                    /* closing with unread data resets the other end */
    inet_ep_t *a, *b; pair(8006, &a, &b); char t[8];
    inet_send(a, "unread", 6); run(20); inet_close(b); run(20);
    CHECK((inet_ready(a) & (INET_ERR | INET_HUP)) == (INET_ERR | INET_HUP));
    CHECK(inet_recv(a, t, 8, false) == -INET_E_CONNRESET && inet_recv(a, t, 8, false) == 0);
    CHECK(inet_send(a, "x", 1) == -INET_E_PIPE);
    inet_close(a);
}
static void t_dead_peer(void) {                /* data nobody acknowledges ends the connection */
    inet_ep_t *a, *b; pair(8007, &a, &b); filter = drop_all; u32 t0 = now;
    inet_send(a, "x", 1); while (!(inet_ready(a) & INET_ERR) && now - t0 < 2000000) step();
    CHECK(inet_take_error(a) == INET_E_TIMEDOUT); CHECK(now - t0 > 60000 && now - t0 < 1000000);
    inet_close(a); inet_close(b); filter = drop_all; run(700000);
}
static void t_backlog(void) {
    inet_ep_t *l = listener(8008, 2), *c[4], *s;
    for (int i = 0; i < 4; i++) { c[i] = inet_new(INET_TCP, NULL, NULL); inet_connect(c[i], LO, 8008, now); }
    run(40); int up = 0; for (int i = 0; i < 4; i++) up += inet_connected(c[i]);
    CHECK(up == 2 && (inet_ready(l) & INET_IN));
    int n = 0; for (int i = 0; i < 9000; i++) { while ((s = inet_accept(l, NULL, NULL))) { n++; inet_close(s); } step(); }
    CHECK(n == 4 && !(inet_ready(l) & INET_IN));
    for (int i = 0; i < 4; i++) inet_close(c[i]);
    c[0] = inet_new(INET_TCP, NULL, NULL); inet_connect(c[0], LO, 8008, now); run(30);
    inet_close(l); run(30);                     /* never accepted: reset */
    CHECK(inet_take_error(c[0]) == INET_E_CONNRESET); inet_close(c[0]);
}
static void t_ports(void) {
    inet_ep_t *l = listener(8009, 1), *x = inet_new(INET_TCP, NULL, NULL), *u = inet_new(INET_UDP, NULL, NULL);
    CHECK(inet_bind(x, LO, 8009, false) == -INET_E_ADDRINUSE && inet_bind(x, 0, 8009, true) == -INET_E_ADDRINUSE);
    CHECK(inet_bind(u, 0, 8009, false) == 0);   /* another protocol, another space */
    CHECK(inet_bind(x, 0x01020304, 1, false) == -INET_E_ADDRNOTAVAIL);
    CHECK(inet_bind(x, LO, 50000, false) == -INET_E_ADDRINUSE);   /* net.c's */
    CHECK(inet_bind(x, 0, 0, false) == 0); u16 p; inet_names(x, NULL, &p, NULL, NULL); CHECK(p >= 32768 && p < 49152);
    CHECK(inet_bind(x, 0, 8010, false) == -INET_E_INVAL);          /* twice */
    inet_close(l); inet_close(x); inet_close(u);
    x = inet_new(INET_TCP, NULL, NULL); CHECK(inet_connect(x, 0x08080808, 80, now) == -INET_E_NETUNREACH); inet_close(x);
}
static void t_udp(void) {
    inet_ep_t *a = inet_new(INET_UDP, NULL, NULL), *b = inet_new(INET_UDP, NULL, NULL), *c = inet_new(INET_UDP, NULL, NULL);
    static u8 big[INET_UDP_MAX + 1], g[INET_UDP_MAX + 1]; u32 ip; u16 port, ap;
    CHECK(inet_bind(b, 0, 5300, false) == 0);
    CHECK(inet_sendto(a, 0, 0, "x", 1) == -INET_E_DESTADDRREQ);
    CHECK(inet_sendto(a, LO, 5300, "one", 3) == 3 && inet_sendto(a, LO, 5300, "", 0) == 0 && inet_sendto(a, LO, 5300, "three", 5) == 5); step();
    inet_names(a, NULL, &ap, NULL, NULL);
    CHECK(inet_unread(b) == 3 && inet_recvfrom(b, g, 2, &ip, &port, true) == 3 && inet_recvfrom(b, g, 9, &ip, &port, false) == 3 && ip == LO && port == ap);
    CHECK(inet_recvfrom(b, g, 9, NULL, NULL, false) == 0 && inet_recvfrom(b, g, 9, NULL, NULL, false) == 5);
    CHECK(inet_recvfrom(b, g, 9, NULL, NULL, false) == -INET_E_AGAIN);
    CHECK(inet_connect(b, LO, ap, now) == 0); inet_sendto(c, LO, 5300, "no", 2); step();   /* not from its peer */
    CHECK(inet_unread(b) == 0 && !(inet_ready(b) & INET_IN) && inet_sendto(b, 0, 0, "re", 2) == 2); step(); CHECK(inet_unread(a) == 2);
    for (u32 i = 0; i < sizeof big; i++) big[i] = pat(i, 3);
    CHECK(inet_sendto(a, LO, 5300, big, INET_UDP_MAX) == INET_UDP_MAX && inet_sendto(a, LO, 5300, big, INET_UDP_MAX + 1) == -INET_E_MSGSIZE); step();
    CHECK(inet_recvfrom(b, g, sizeof g, NULL, NULL, false) == INET_UDP_MAX && !memcmp(big, g, INET_UDP_MAX));
    for (int i = 0; i < 100; i++) inet_sendto(a, LO, 5300, "z", 1);
    int n = 0; while (inet_recvfrom(b, g, 9, NULL, NULL, false) >= 0) n++; CHECK(n == 64);
    CHECK(inet_connect(c, LO, 5300, now) == 0); inet_disconnect(c); u32 li, ri; inet_names(c, &li, NULL, &ri, NULL);
    CHECK(!inet_connected(c) && li == 0 && ri == 0 && inet_sendto(c, 0, 0, "x", 1) == -INET_E_DESTADDRREQ);
    CHECK(inet_connect(c, LO, 7, now) == 0 && inet_sendto(c, 0, 0, "x", 1) == 1 && inet_take_error(c) == INET_E_CONNREFUSED);
    inet_config(0x0A00020F);
    CHECK(inet_sendto(a, 0x0A000203, 53, big, 1473) == -INET_E_MSGSIZE && inet_sendto(a, 0x0A000203, 53, "q", 1) == 1);
    u8 o[INET_SEG_MAX], pr; u32 s, d;
    CHECK(inet_output(now, INET_WIRE, o, &s, &d, &pr) == 9 && pr == INET_UDP && s == 0x0A00020F && d == 0x0A000203 && rd16(o + 2) == 53 && rd16(o) == ap);
    CHECK(inet_output(now, INET_WIRE, o, &s, &d, &pr) == 0);
    inet_config(0);
    inet_close(a); inet_close(b); inet_close(c);
}
static pkt_t seen; static int grab(const pkt_t *p) { if (p->len > (p->b[12] >> 4) * 4u) seen = *p; return 0; }
static void t_bad_segments(void) {
    inet_ep_t *a, *b; pair(8011, &a, &b); u8 g[64];
    filter = grab; inet_send(a, "abcdef", 6); run(20); CHECK(inet_recv(b, g, 64, false) == 6);
    pkt_t p = seen; p.b[p.len - 1] ^= 1; inet_input(now, p.src, p.dst, p.proto, p.b, p.len);      /* checksum */
    for (u32 n = 0; n < 20; n++) inet_input(now, seen.src, seen.dst, INET_TCP, seen.b, n);
    for (u32 n = 0; n < 8; n++) inet_input(now, seen.src, seen.dst, INET_UDP, seen.b, n);
    p = seen; for (int h = 0; h < 16; h++) { p.b[12] = (u8)(h << 4); inet_input(now, p.src, p.dst, p.proto, p.b, p.len); }
    for (int i = 0; i < 200000; i++) { p = seen; for (int k = 0; k < 3; k++) p.b[rnd() % p.len] = (u8)rnd(); inet_input(now, p.src, p.dst, p.proto, p.b, 1 + rnd() % p.len); }
    CHECK(inet_connected(b) && inet_recv(b, g, 64, false) == -INET_E_AGAIN);
    CHECK(bulk(a, b, 50000) > 0);
    inet_close(a); inet_close(b);
}
extern u32 inet_test_iss;                      /* nonzero: the next initial sequence number */
static void t_seq_wrap(void) {
    for (u32 k = 0; k < 4; k++) {
        inet_test_iss = 0xFFFFFFFFu - k * 3000; inet_ep_t *a, *b; pair((u16)(8020 + k), &a, &b);
        inet_test_iss = 0; p_loss = 2; bulk(a, b, 200000); clean(); inet_close(a); inet_close(b);
    }
}
static int woke; static void wake(void *c, u32 what) { if (what & INET_IN) woke += *(int *)c; if (what & INET_OUT) woke += 1000 * *(int *)c; }
static void t_wake(void) {
    int one = 1; inet_ep_t *a, *b; pair(8030, &a, &b); inet_ep_t *u = inet_new(INET_UDP, wake, &one); inet_bind(u, LO, 8031, false);
    inet_ep_t *l = inet_new(INET_TCP, wake, &one); inet_bind(l, LO, 8032, false); inet_listen(l, 3);
    woke = 0; inet_sendto(u, LO, 8031, "x", 1); step(); CHECK(woke == 1);
    inet_ep_t *c = inet_new(INET_TCP, NULL, NULL); woke = 0; inet_connect(c, LO, 8032, now); run(30); CHECK(woke > 0);
    inet_ep_t *s = inet_accept(l, wake, &one); woke = 0; inet_send(c, "x", 1); run(20); CHECK(woke == 1); woke = 0; inet_send(s, "y", 1); run(20); CHECK(woke == 0);
    static u8 z[INET_SNDBUF + INET_RCVBUF]; while (inet_send(s, z, 9000) > 0) step(); CHECK(!(inet_ready(s) & INET_OUT));
    woke = 0; while (inet_recv(c, z, sizeof z, false) > 0) run(20); CHECK(woke == 1000 && (inet_ready(s) & INET_OUT));   /* room again, said once */
    woke = 0; inet_close(c); run(20); CHECK(woke > 0);
    inet_close(a); inet_close(b); inet_close(u); inet_close(l); inet_close(s);
}
static void t_reuse_after_close(void) {        /* a server restarts on its port; clients come back at once */
    for (int k = 0; k < 5; k++) { inet_ep_t *a, *b; pair(8040, &a, &b); CHECK(bulk(a, b, 3000) > 0); inet_close(b); inet_close(a); run(30); }
}

static void t_eof_after_reset(void) {          /* the server answers, closes, and resets what we still send */
    inet_ep_t *a, *b; char g[8]; pair(8050, &a, &b);
    inet_send(b, "abc", 3); inet_close(b); run(30); inet_send(a, "x", 1); run(30);
    CHECK(inet_recv(a, g, 8, false) == 3 && inet_recv(a, g, 8, false) == 0 && inet_recv(a, g, 8, false) == 0);
    CHECK(inet_send(a, "y", 1) == -INET_E_PIPE);
    inet_close(a);
}
static void t_listener_shutdown(void) {
    int one = 1; inet_ep_t *l = inet_new(INET_TCP, wake, &one), *c = inet_new(INET_TCP, NULL, NULL);
    CHECK(inet_bind(l, LO, 8060, true) == 0 && inet_listen(l, 4) == 0 && inet_connect(c, LO, 8060, now) == -INET_E_INPROGRESS); run(30);
    CHECK(inet_shutdown(l, false, true) == 0 && (inet_ready(l) & INET_IN));              /* only the write side: nothing happens */
    woke = 0; CHECK(inet_shutdown(l, true, true) == 0 && woke > 0 && !inet_listening(l) && !inet_accept(l, NULL, NULL)); run(30);
    char g; CHECK(inet_recv(c, &g, 1, false) == -INET_E_CONNRESET);
    CHECK(inet_listen(l, 4) == 0); inet_close(c); inet_close(l);
}
static void t_multicast(void) {
    u32 G = 0xE00000FBu, ME = 0x0A00020Fu; inet_config(ME); u8 o[INET_SEG_MAX], g[16]; u32 s, d, ip; u8 p; u16 port;
    inet_ep_t *a = inet_new(INET_UDP, NULL, NULL), *b = inet_new(INET_UDP, NULL, NULL), *t = inet_new(INET_UDP, NULL, NULL);
    CHECK(inet_bind(a, 0, 5353, true) == 0 && inet_bind(b, G, 5353, true) == 0);
    CHECK(inet_sendto(t, G, 5353, "zero", 4) == 4 && inet_unread(a) == 0);                          /* nobody is in the group */
    CHECK(inet_output(now, INET_WIRE, o, &s, &d, &p) == 12 && s == ME && d == G);                   /* it goes out all the same */
    CHECK(inet_join(a, ME) == -INET_E_INVAL && inet_join(a, G) == 0 && inet_join(a, G) == -INET_E_ADDRINUSE && inet_join(b, G) == 0);
    CHECK(inet_sendto(t, G, 5353, "one", 3) == 3 && inet_recvfrom(a, g, 9, &ip, &port, false) == 3 && ip == ME && inet_recvfrom(b, g, 9, NULL, NULL, false) == 3);
    CHECK(inet_output(now, INET_WIRE, o, &s, &d, &p) == 11);
    CHECK(inet_input(now, ME, G, INET_UDP, o, 11) && inet_unread(a) == 3 && inet_unread(b) == 3);      /* and from the network, to everyone */
    inet_recvfrom(a, g, 9, NULL, NULL, false); inet_multicast_loop(t, false); inet_sendto(t, G, 5353, "two", 3); CHECK(inet_unread(a) == 0);
    CHECK(inet_leave(a, G) == 0 && inet_leave(a, G) == -INET_E_ADDRNOTAVAIL); inet_close(b);
    inet_input(now, ME, G, INET_UDP, o, 11); CHECK(inet_unread(a) == 0);
    while (inet_output(now, INET_WIRE, o, &s, &d, &p)) { }
    inet_config(0); CHECK(inet_sendto(t, G, 5353, "x", 1) == -INET_E_NETUNREACH);
    inet_close(a); inet_close(t);
}
static void t_udp_full(void) {
    int one = 1; inet_config(0x0A00020Fu); inet_ep_t *u = inet_new(INET_UDP, wake, &one); int n = 0; u8 o[INET_SEG_MAX]; u32 s, d; u8 p;
    while (n < 5000 && inet_sendto(u, 0x0A000202u, 9, "x", 1) == 1) n++;
    CHECK(n > 0 && n < 5000 && !(inet_ready(u) & INET_OUT)); woke = 0;
    CHECK(inet_output(now, INET_WIRE, o, &s, &d, &p) && woke == 1000 && (inet_ready(u) & INET_OUT));
    while (inet_output(now, INET_WIRE, o, &s, &d, &p)) { } CHECK(woke == 1000);
    inet_close(u); inet_config(0);
}

int main(void) {
    static const struct { const char *n; void (*f)(void); } T[] = {
        {"handshake",t_handshake},{"bulk_clean",t_bulk_clean},{"bulk_lossy",t_bulk_lossy},{"fin_after_gap",t_fin_after_gap},
        {"half_close",t_half_close},{"zero_window",t_zero_window},{"lost_window_update",t_lost_window_update},{"prompt_window_update",t_prompt_window_update},{"refused",t_refused},{"syn_timeout",t_syn_timeout},{"reset",t_reset},
        {"dead_peer",t_dead_peer},{"backlog",t_backlog},{"ports",t_ports},{"udp",t_udp},{"bad_segments",t_bad_segments},
        {"seq_wrap",t_seq_wrap},{"wake",t_wake},{"reuse_after_close",t_reuse_after_close},
        {"eof_after_reset",t_eof_after_reset},{"listener_shutdown",t_listener_shutdown},{"udp_full",t_udp_full},{"multicast",t_multicast},
    };
    inet_seed(0x1234567890ULL);
    for (u32 i = 0; i < sizeof T / sizeof T[0]; i++) { in = T[i].n; clean(); T[i].f(); drain(); }
    printf(bad ? "test_inet: %d failures\n" : "test_inet: ok\n", bad);
    return bad != 0;
}
