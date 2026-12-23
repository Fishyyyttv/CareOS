/* The Wayland compositor core, spoken to in raw protocol. */
#include "wl_core.h"
#include "wl_proto.h"
#include <stdarg.h>
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %d: %s\n", __LINE__, #c); } } while (0)

/* ── a memory file ── */
typedef struct { u8 *b; u32 n; int id; } mem_t;
static int s_live;                                       /* fds the core still owns */
static mem_t *mem(u32 n) { mem_t *m = calloc(1, sizeof *m); m->b = calloc(1, n ? n : 1); m->n = n; s_live++; return m; }
static void o_drop(void *f) { mem_t *m = f; free(m->b); free(m); s_live--; }
static i64 o_size(void *f) { return ((mem_t *)f)->n; }
static bool o_read(void *f, u64 off, void *to, u32 n) { mem_t *m = f; if (off + n > m->n) return false; memcpy(to, m->b + off, n); return true; }
static void *o_text(const char *s, u32 n) { mem_t *m = mem(n); memcpy(m->b, s, n); return m; }

/* ── what the core sent: a list of events ── */
typedef struct { u32 id, op, n; u32 w[64]; int fd; } ev_t;
typedef struct { ev_t e[4000]; u32 n, at; u8 part[70000]; u32 plen; bool full, gone; u32 fds, limit; } con_t;
static con_t s_con, s_con2;
static i64 o_send(void *io, const u8 *b, u32 n, void **fds, u32 nfds) {
    con_t *c = io; (void)fds;
    if (c->gone) return -1;
    if (c->full) return 0;
    if (c->limit && n > c->limit) n = c->limit;
    c->fds += nfds;
    memcpy(c->part + c->plen, b, n); c->plen += n;
    u32 off = 0;
    while (c->plen - off >= 8) {
        u32 h[2]; memcpy(h, c->part + off, 8); u32 sz = h[1] >> 16;
        if (c->plen - off < sz) break;
        ev_t *e = &c->e[c->n < 3999 ? c->n++ : 3999]; e->id = h[0]; e->op = h[1] & 0xffff; e->n = (sz - 8) / 4;
        memcpy(e->w, c->part + off + 8, sz - 8 < sizeof e->w ? sz - 8 : sizeof e->w);
        off += sz;
    }
    memmove(c->part, c->part + off, c->plen - off); c->plen -= off;
    return n;
}
static int s_new, s_gone, s_give, s_take, s_pops; static u32 s_ch; static wl_top_t *s_top, *s_top2;
static void o_new(wl_top_t *t) { s_new++; if (s_new == 1) s_top = t; else s_top2 = t; }
static void o_gone(wl_top_t *t) { s_gone++; if (t == s_top) s_top = 0; if (t == s_top2) s_top2 = 0; }
static void o_changed(wl_top_t *t, u32 w) { (void)t; s_ch |= w; }
static wl_rect_t s_bounds = { -100, -50, 1000, 700 };
static void o_bounds(wl_top_t *t, wl_rect_t *r) { (void)t; *r = s_bounds; }
static void o_pops(void) { s_pops++; }
static void o_give(void *fd) { s_give++; o_drop(fd); }
static void *o_take(void) { s_take++; return mem(1); }
static int s_late = -1; static bool o_late(void) { return s_late >= 0 && s_late-- <= 0 ? (s_late = 0, true) : false; }   /* after so many questions; -1 never */
static char s_said[256]; static void o_say(void *fd, const char *s, u32 n) { snprintf(s_said, sizeof s_said, "%.*s", (int)n, s); o_drop(fd); }
static const wl_ops_t OPS = { o_send, o_drop, o_size, o_read, o_text, o_take, o_give, o_new, o_gone, o_changed, o_bounds, o_pops, o_late, o_say };

/* ── a client ── */
typedef struct { wl_client_t *c; con_t *io; u32 reg, comp, shm, wm, seat, sub, vp, ddm, deco, out, next; } cl_t;
static cl_t K;
static u32 put(u8 *b, u32 id, u32 op, const char *s, va_list a) {
    u32 n = 8;
    for (; *s; s++) {
        if (*s == 's') { const char *t = va_arg(a, const char *); u32 l = t ? (u32)strlen(t) + 1 : 0; memcpy(b + n, &l, 4); n += 4; memset(b + n, 0, (l + 3) & ~3u); if (t) memcpy(b + n, t, l); n += (l + 3) & ~3u; }
        else { u32 v = va_arg(a, u32); memcpy(b + n, &v, 4); n += 4; }
    }
    u32 h[2] = { id, n << 16 | op }; memcpy(b, h, 8);
    return n;
}
static void msg(cl_t *k, u32 id, u32 op, const char *s, ...) {
    u8 b[8192]; va_list a; va_start(a, s); u32 n = put(b, id, op, s, a); va_end(a);
    wl_client_input(k->c, b, n, 0, 0); wl_client_flush(k->c);
}
static ev_t *ev(cl_t *k, u32 id, u32 op) {                /* the next such event after the last one looked at */
    for (u32 i = k->io->at; i < k->io->n; i++) if (k->io->e[i].id == id && k->io->e[i].op == op) { k->io->at = i + 1; return &k->io->e[i]; }
    return 0;
}
static ev_t *find(cl_t *k, u32 id, u32 op) { ev_t *e = 0; for (u32 i = 0; i < k->io->n; i++) if (k->io->e[i].id == id && k->io->e[i].op == op) e = &k->io->e[i]; return e; }
static void clear(cl_t *k) { k->io->n = k->io->at = 0; }
static u32 global(cl_t *k, const char *name, u32 *ver) {
    for (u32 i = 0; i < k->io->n; i++) { ev_t *e = &k->io->e[i]; if (e->id == k->reg && e->op == 0 && !strcmp((char *)&e->w[2], name)) { if (ver) *ver = e->w[2 + (e->w[1] + 3) / 4]; return e->w[0]; } }
    return 0;
}
/* Names of globals are their place in the list, so they can be known after clear(). */
static u32 gname(const char *n) { static const char *const o[] = { "wl_compositor", "wl_subcompositor", "wl_shm", "wl_output", "wl_seat", "wl_data_device_manager", "xdg_wm_base", "wp_viewporter", "wp_cursor_shape_manager_v1", "zxdg_decoration_manager_v1", "org_kde_kwin_server_decoration_manager", "wp_fractional_scale_manager_v1" }; for (u32 i = 0; i < 12; i++) if (!strcmp(o[i], n)) return i + 1; return 0; }
static u32 bind(cl_t *k, const char *name, u32 ver) { u32 g = gname(name), id = k->next++; msg(k, k->reg, 0, "usuu", g, name, ver, id); return id; }
static void start(cl_t *k, con_t *io) {
    memset(k, 0, sizeof *k); memset(io, 0, sizeof *io);
    k->io = io; k->c = wl_client_new(io); k->reg = 2; k->next = 3;
    msg(k, 1, 1, "u", 2);
    k->comp = bind(k, "wl_compositor", 5); k->shm = bind(k, "wl_shm", 1); k->wm = bind(k, "xdg_wm_base", 6);
    k->seat = bind(k, "wl_seat", 8); k->sub = bind(k, "wl_subcompositor", 1); k->vp = bind(k, "wp_viewporter", 1);
}
static void stop(cl_t *k) { wl_client_free(k->c); k->c = 0; }
static bool died(cl_t *k, u32 id, u32 code) { ev_t *e = find(k, 1, 0); return wl_client_dead(k->c) && e && e->w[0] == id && e->w[1] == code; }
static mem_t *s_pool; static u32 s_poolid;
static u32 pool(cl_t *k, u32 bytes) {
    s_pool = mem(bytes); u32 id = k->next++; u8 b[64]; u32 m[4] = { k->shm, 16u << 16, id, bytes }; memcpy(b, m, 16);
    void *f = s_pool; wl_client_input(k->c, b, 16, &f, 1); wl_client_flush(k->c); return s_poolid = id;
}
static u32 buffer(cl_t *k, u32 p, u32 off, u32 w, u32 h, u32 fmt) { u32 id = k->next++; msg(k, p, 0, "uuuuuu", id, off, w, h, w * 4, fmt); return id; }
static u32 surface(cl_t *k) { u32 id = k->next++; msg(k, k->comp, 0, "u", id); return id; }
static void fill(u32 off, u32 n, u32 c) { for (u32 i = 0; i < n; i++) memcpy(s_pool->b + off + i * 4, &c, 4); }
typedef struct { u32 s, xs, xt; } win_t;
static win_t toplevel(cl_t *k) { win_t w; w.s = surface(k); w.xs = k->next++; msg(k, k->wm, 2, "uu", w.xs, w.s); w.xt = k->next++; msg(k, w.xs, 1, "u", w.xt); return w; }
static void ack(cl_t *k, u32 xs) { ev_t *e = find(k, xs, 0); CHECK(e); if (e) msg(k, xs, 4, "u", e->w[0]); }
static void show(cl_t *k, u32 s, u32 buf) { msg(k, s, 1, "uuu", buf, 0, 0); msg(k, s, 2, "uuuu", 0, 0, 9999, 9999); msg(k, s, 6, ""); }
static win_t window(cl_t *k, u32 buf) { win_t w = toplevel(k); msg(k, w.s, 6, ""); ack(k, w.xs); show(k, w.s, buf); return w; }
static void reset(void) { s_new = s_gone = s_give = s_take = s_pops = 0; s_ch = 0; s_top = s_top2 = 0; }

static void t_registry(void) {
    reset(); start(&K, &s_con); u32 v;
    static const struct { const char *n; u32 v; } g[] = { {"wl_compositor",6},{"wl_subcompositor",1},{"wl_shm",1},{"wl_output",4},{"xdg_wm_base",6},{"wl_seat",8},{"wl_data_device_manager",3},{"wp_viewporter",1},{"wp_cursor_shape_manager_v1",1},{"zxdg_decoration_manager_v1",1},{"org_kde_kwin_server_decoration_manager",1},{"wp_fractional_scale_manager_v1",1} };
    for (u32 i = 0; i < sizeof g / sizeof *g; i++) { CHECK(global(&K, g[i].n, &v) == gname(g[i].n)); if (v != g[i].v) { fails++; printf("FAIL version of %s: %u\n", g[i].n, v); } }
    ev_t *f = ev(&K, K.shm, 0); CHECK(f && f->w[0] == 0); f = ev(&K, K.shm, 0); CHECK(f && f->w[0] == 1);
    CHECK(find(&K, K.seat, EV_wl_seat_capabilities)->w[0] == 3);
    u32 o = bind(&K, "wl_output", 4); CHECK(find(&K, o, EV_wl_output_mode)->w[1] == 1280 && find(&K, o, EV_wl_output_mode)->w[2] == 720 && find(&K, o, EV_wl_output_done));
    msg(&K, 1, 0, "u", K.next); CHECK(find(&K, K.next, 0) && find(&K, 1, 1)->w[0] == K.next); K.next++;     /* sync, then its id is free again */
    CHECK(!wl_client_dead(K.c)); stop(&K);
    start(&K, &s_con); msg(&K, 2, 0, "usuu", 9999, "wl_shm", 1, K.next); CHECK(died(&K, 2, 0)); stop(&K);
    start(&K, &s_con); msg(&K, 2, 0, "usuu", global(&K, "wl_shm", 0), "wl_seat", 1, K.next); CHECK(died(&K, 2, 0)); stop(&K);
    start(&K, &s_con); msg(&K, 2, 0, "usuu", global(&K, "wl_shm", 0), "wl_shm", 77, K.next); CHECK(died(&K, 2, 0)); stop(&K);
}
static void t_wire(void) {
    for (u32 cut = 1; cut < 60; cut++) {                    /* every split parses the same */
        start(&K, &s_con); u8 b[256]; u32 a = K.next, m[] = { K.comp, 12u << 16, a, K.comp, 12u << 16, a + 1, a, 12u << 16 | 3, a + 2, a, 8u << 16 | 6, 1, 12u << 16, a + 3 };
        memcpy(b, m, sizeof m); u32 n = sizeof m;
        for (u32 at = 0; at < n; at += cut) wl_client_input(K.c, b + at, n - at < cut ? n - at : cut, 0, 0);
        wl_client_flush(K.c); CHECK(!wl_client_dead(K.c) && find(&K, a + 3, 0)); stop(&K);
    }
#define BAD(id_, code_, ...) do { start(&K, &s_con); u32 m[] = { __VA_ARGS__ }; wl_client_input(K.c, (u8 *)m, sizeof m, 0, 0); wl_client_flush(K.c); CHECK(died(&K, id_, code_)); stop(&K); } while (0)
    BAD(1, 1, 1, 4u << 16);                                 /* shorter than its header */
    BAD(1, 1, 1, 13u << 16, 0, 0);                          /* not in words */
    BAD(1, 0, 555, 8u << 16);                               /* no such object */
    BAD(1, 1, 1, 8u << 16 | 9);                             /* no such request */
    BAD(1, 1, 1, 8u << 16);                                 /* an argument is missing */
    BAD(1, 1, 1, 16u << 16, 60, 0);                         /* one too many */
    BAD(1, 1, K.comp, 12u << 16, 3);                        /* the id is taken */
    BAD(1, 1, K.comp, 12u << 16, 0xff000001);               /* ids of the server's range */
    BAD(1, 1, K.shm, 16u << 16, 60, 100);                   /* its fd did not come */
    BAD(1, 1, 2, 28u << 16, 1, 4, 0x41414141, 1, 60);       /* a string without its end */
    BAD(1, 1, 2, 24u << 16, 1, 0xfffffff0, 1, 60);          /* a string longer than the message */
    start(&K, &s_con); K.comp = bind(&K, "wl_compositor", 4); u32 s = surface(&K); msg(&K, s, REQ_wl_surface_offset, "uu", 1, 1); CHECK(wl_client_dead(K.c)); stop(&K);  /* newer than the version bound */
    start(&K, &s_con); s = surface(&K); msg(&K, K.sub, 1, "uuu", K.next, s, K.shm); CHECK(wl_client_dead(K.c)); stop(&K);        /* an object of another kind */
    int live = s_live; start(&K, &s_con); void *f[3] = { mem(1), mem(1), mem(1) }; wl_client_input(K.c, 0, 0, f, 3); stop(&K); CHECK(s_live == live);  /* fds nobody asked for */
}
static void t_shm(void) {
    int live = s_live;
    start(&K, &s_con); u32 p = pool(&K, 400); CHECK(!wl_client_dead(K.c));
    msg(&K, p, 0, "uuuuuu", K.next, 0, 10, 10, 40, 7); CHECK(died(&K, K.shm, 0) || died(&K, p, 0)); stop(&K);           /* a format it was not offered */
    static const u32 bad[][4] = { {0,10,11,40}, {4,10,10,40}, {0,10,10,39}, {0,0,10,40}, {0,10,0,40}, {0xfffffff0,1,1,4}, {0,0x40000001,1,4}, {0,1,0x40000001,4}, {0,0x7fffffff,0x7fffffff,0x7fffffff} };
    for (u32 i = 0; i < sizeof bad / sizeof *bad; i++) { start(&K, &s_con); p = pool(&K, 400); msg(&K, p, 0, "uuuuuu", K.next, bad[i][0], bad[i][1], bad[i][2], bad[i][3], 0); CHECK(wl_client_dead(K.c)); stop(&K); }
    start(&K, &s_con); mem_t *m = mem(100); u32 w[] = { K.shm, 16u << 16, K.next, 400 }; void *f = m; wl_client_input(K.c, (u8 *)w, 16, &f, 1); wl_client_flush(K.c); CHECK(died(&K, K.shm, 2)); stop(&K);  /* larger than its file */
    start(&K, &s_con); p = pool(&K, 400); msg(&K, p, 2, "u", 200); CHECK(wl_client_dead(K.c)); stop(&K);               /* pools only grow */
    CHECK(s_live == live);
}
static void t_picture(void) {
    reset(); int live = s_live; wl_view_t v;
    start(&K, &s_con); u32 p = pool(&K, 100 * 80 * 4 * 2), b1 = buffer(&K, p, 0, 100, 80, 0), b2 = buffer(&K, p, 32000, 100, 80, 1);
    win_t w = toplevel(&K); CHECK(!find(&K, w.xs, 0)); msg(&K, w.s, 6, "");
    ev_t *e = find(&K, w.xt, EV_xdg_toplevel_configure); CHECK(e && e->w[0] == 0 && e->w[1] == 0 && find(&K, w.xs, 0) && s_new == 0);   /* asked for its own size, no window yet */
    ack(&K, w.xs); fill(0, 8000, 0xff112233); u32 cb = K.next++; msg(&K, w.s, 3, "u", cb); show(&K, w.s, b1);
    CHECK(s_new == 1 && s_top && wl_top_view(s_top, &v) && v.w == 100 && v.h == 80 && v.px[0] == 0xff112233 && v.px[79 * v.stride + 99] == 0xff112233);
    CHECK(ev(&K, b1, 0) && !ev(&K, b1, 0)); K.io->at = 0; CHECK(!find(&K, cb, 0));
    wl_top_frame(s_top, 77); wl_client_flush(K.c); CHECK(find(&K, cb, 0) && find(&K, cb, 0)->w[0] == 77); u32 n = K.io->n; wl_top_frame(s_top, 78); wl_client_flush(K.c); CHECK(K.io->n == n);
    fill(0, 8000, 0xff445566); msg(&K, w.s, 1, "uuu", b1, 0, 0); msg(&K, w.s, 9, "uuuu", 10, 20, 5, 4); s_ch = 0; msg(&K, w.s, 6, "");   /* only what it says changed */
    CHECK(wl_top_view(s_top, &v) && v.px[20 * v.stride + 10] == 0xff445566 && v.px[23 * v.stride + 14] == 0xff445566 && v.px[20 * v.stride + 15] == 0xff112233 && v.px[24 * v.stride + 10] == 0xff112233 && (s_ch & WL_CH_PICTURE) && !(s_ch & WL_CH_SIZE));
    fill(32000, 8000, 0x00778899); show(&K, w.s, b2); CHECK(wl_top_view(s_top, &v) && v.opaque && v.px[0] == 0xff778899);     /* XRGB: the top byte means nothing */
    msg(&K, w.xs, 3, "uuuu", 10, 5, 60, 40); fill(0, 8000, 0xff000001); show(&K, w.s, b1); CHECK(wl_top_view(s_top, &v) && v.w == 60 && v.h == 40);   /* without its shadow */
    u32 mark = 0xffabcdef; memcpy(s_pool->b + (5 * 100 + 10) * 4, &mark, 4); show(&K, w.s, b1); wl_top_view(s_top, &v); CHECK(v.px[0] == mark);
    s_pool->n = 100 * 4 * 40;                              /* its file shrinks under us: the rest is blank, not read */
    fill(0, 4000, 0xff0a0b0c); show(&K, w.s, b1); CHECK(!wl_client_dead(K.c) && wl_top_view(s_top, &v) && v.px[0] == 0xff0a0b0c && v.px[39 * v.stride] == 0);
    msg(&K, w.xt, 2, "s", "A title"); msg(&K, w.xt, 3, "s", "org.x"); msg(&K, w.xt, 8, "uu", 50, 30); msg(&K, w.s, 6, ""); CHECK(!strcmp(s_top->title, "A title") && !strcmp(s_top->app_id, "org.x") && s_top->min_w == 50 && (s_ch & WL_CH_TITLE));
    msg(&K, b2, 0, ""); msg(&K, b1, 0, ""); msg(&K, p, 1, ""); CHECK(wl_top_view(s_top, &v));                         /* the picture is ours */
    msg(&K, w.s, 1, "uuu", 0, 0, 0); msg(&K, w.s, 6, ""); CHECK(s_gone == 1 && !s_top);                                /* no buffer: no window */
    stop(&K); CHECK(s_live == live && s_gone == 1);
    start(&K, &s_con); p = pool(&K, 400); b1 = buffer(&K, p, 0, 10, 10, 0); w = toplevel(&K); show(&K, w.s, b1); CHECK(died(&K, w.xs, 3)); stop(&K);  /* a picture before it was told a size */
}
/* Firefox shows one dot first and its picture later: no window until there is something to see. */
static void t_dot(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 80000), dot = buffer(&K, p, 0, 1, 1, 0), b = buffer(&K, p, 0, 100, 100, 0); win_t w = toplevel(&K);
    msg(&K, w.s, 6, ""); ack(&K, w.xs); u32 cb = K.next++; msg(&K, w.s, 3, "u", cb); show(&K, w.s, dot);
    CHECK(s_new == 0 && find(&K, cb, 0) && !wl_client_dead(K.c));                                                      /* it may go on drawing */
    ev_t *e = find(&K, w.xt, EV_xdg_toplevel_configure); CHECK(e && e->w[0] == 1000 && e->w[1] == 700); u32 n = K.io->n;   /* told a size, once */
    show(&K, w.s, dot); CHECK(find(&K, w.xt, EV_xdg_toplevel_configure) == e && K.io->n <= n + 1);
    msg(&K, w.xt, 9, ""); CHECK(s_ch == 0); show(&K, w.s, b); CHECK(s_new == 1 && s_ch == WL_CH_MAX);                 /* what it asked meanwhile is kept */
    show(&K, w.s, dot); CHECK(s_new == 1 && s_gone == 0); stop(&K);
    reset(); start(&K, &s_con); w = toplevel(&K); msg(&K, w.xt, 9, ""); msg(&K, w.s, 6, "");                         /* it wants to be filled from the start */
    e = find(&K, w.xt, EV_xdg_toplevel_configure); CHECK(e && e->w[0] == 1000 && e->w[1] == 700 && e->w[2] >= 4 && e->w[3] == 1); stop(&K);
}
/* Who decides a window's size: CareOS sees when the program has caught up with the last configure. */
static void t_settled(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 80000), b = buffer(&K, p, 0, 100, 100, 0), b2 = buffer(&K, p, 40000, 100, 50, 0); win_t w = window(&K, b);
    CHECK(wl_top_settled(s_top));
    wl_top_configure(s_top, 100, 50, 0); wl_client_flush(K.c); CHECK(!wl_top_settled(s_top));
    show(&K, w.s, b); CHECK(!wl_top_settled(s_top));                               /* drawn before it knew */
    ack(&K, w.xs); CHECK(!wl_top_settled(s_top)); show(&K, w.s, b2); CHECK(wl_top_settled(s_top));
    show(&K, w.s, b); CHECK(wl_top_settled(s_top));                                /* now it wants another size itself */
    u32 n = K.io->n; wl_top_adopt(s_top); wl_top_configure(s_top, 100, 100, 0); wl_client_flush(K.c); CHECK(K.io->n == n);       /* its own size is no news to it */
    msg(&K, w.xt, 9, ""); clear(&K); wl_top_configure(s_top, 100, 100, 0); wl_client_flush(K.c); CHECK(find(&K, w.xt, 0));       /* it asked: it is answered, even with no */
    n = K.io->n; wl_top_configure(s_top, 100, 100, 0); wl_client_flush(K.c); CHECK(K.io->n == n);
    /* does it still answer? */
    CHECK(!wl_client_silent(K.c, 5000)); wl_client_ping(K.c, 1000); wl_client_ping(K.c, 1500); wl_client_flush(K.c);
    ev_t *e = ev(&K, K.wm, 0); CHECK(e && !ev(&K, K.wm, 0) && wl_client_silent(K.c, 4000) == 3000);
    if (e) msg(&K, K.wm, 3, "u", e->w[0] + 1);
    CHECK(wl_client_silent(K.c, 4000) == 3000); if (e) msg(&K, K.wm, 3, "u", e->w[0]);
    CHECK(!wl_client_silent(K.c, 4000));
    stop(&K);
}
static void t_configure(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 40000), b = buffer(&K, p, 0, 100, 100, 0); win_t w = window(&K, b);
    clear(&K); wl_top_configure(s_top, 300, 200, WL_ST_ACTIVE | WL_ST_MAX); wl_client_flush(K.c); ev_t *e = find(&K, w.xt, 0);
    u32 set = 0; for (u32 i = 0; e && i < e->w[2] / 4 && i < 8; i++) set |= 1u << e->w[3 + i];
    CHECK(e && e->w[0] == 300 && e->w[1] == 200 && e->w[2] == 24 && find(&K, w.xs, 0) && set == (1u << 1 | 1u << 4 | 0xFu << 5));   /* maximized, active; "tiled" on every side: CareOS draws the frame */
    u32 n = K.io->n; wl_top_configure(s_top, 300, 200, WL_ST_ACTIVE | WL_ST_MAX); wl_client_flush(K.c); CHECK(K.io->n == n);
    wl_top_close(s_top); wl_client_flush(K.c); CHECK(find(&K, w.xt, 1));
    s_ch = 0; msg(&K, w.xt, 9, ""); CHECK(s_ch & WL_CH_MAX); msg(&K, w.xt, 13, ""); CHECK(s_ch & WL_CH_MIN);
    win_t d = window(&K, b); msg(&K, d.xt, 1, "u", w.xt); CHECK(s_top2 && s_top2->parent == s_top);
    msg(&K, w.xt, 0, ""); msg(&K, w.xs, 0, ""); msg(&K, w.s, 0, ""); CHECK(s_gone == 1 && s_top2->parent == 0 && !wl_client_dead(K.c));
    stop(&K); CHECK(s_gone == 2);
    start(&K, &s_con); u32 dm = bind(&K, "zxdg_decoration_manager_v1", 1), km = bind(&K, "org_kde_kwin_server_decoration_manager", 1); w = toplevel(&K);
    msg(&K, dm, 1, "uu", K.next, w.xt); CHECK(find(&K, K.next, 0) && find(&K, K.next, 0)->w[0] == 2); K.next++; CHECK(find(&K, km, 0)->w[0] == 2);
    msg(&K, km, 0, "uu", K.next, w.s); CHECK(find(&K, K.next, 0)); K.next++; stop(&K);
}
static void t_sub(void) {
    reset(); start(&K, &s_con); wl_view_t v; u32 p = pool(&K, 80000), big = buffer(&K, p, 0, 50, 50, 1), sm = buffer(&K, p, 40000, 10, 10, 0), sm2 = buffer(&K, p, 50000, 10, 10, 0);
    fill(0, 2500, 0xff000000); fill(40000, 100, 0xffff0000); fill(50000, 100, 0x80008000);
    win_t w = window(&K, big); u32 s1 = surface(&K), u1 = K.next++, s2 = surface(&K), u2 = K.next++;
    msg(&K, K.sub, 1, "uuu", u1, s1, w.s); msg(&K, K.sub, 1, "uuu", u2, s2, w.s); msg(&K, u1, 1, "uu", 5, 5); msg(&K, u2, 1, "uu", 10, 10);
    show(&K, s1, sm); show(&K, s2, sm2); wl_top_view(s_top, &v); CHECK(v.px[5 * v.stride + 5] == 0xff000000);              /* waits for the window's commit */
    msg(&K, w.s, 6, ""); wl_top_view(s_top, &v); CHECK(v.w == 50 && v.px[5 * v.stride + 5] == 0xffff0000 && v.px[4 * v.stride + 5] == 0xff000000 && v.px[15 * v.stride + 15] == 0xff008000);
    u32 mix = v.px[12 * v.stride + 12]; CHECK((mix >> 16 & 255) >= 126 && (mix >> 16 & 255) <= 129 && (mix >> 8 & 255) == 128);   /* the second lies over the first */
    msg(&K, u2, 3, "u", s1); msg(&K, w.s, 6, ""); wl_top_view(s_top, &v); CHECK(v.px[12 * v.stride + 12] == 0xffff0000);    /* now below */
    msg(&K, u1, 5, ""); fill(40000, 100, 0xff0000ff); show(&K, s1, sm); wl_top_view(s_top, &v); CHECK(v.px[5 * v.stride + 5] == 0xff0000ff);   /* free running */
    u32 vp = K.next++; msg(&K, K.vp, 1, "uu", vp, s1); msg(&K, vp, 2, "uu", 20, 20); msg(&K, s1, 6, ""); wl_top_view(s_top, &v); CHECK(v.px[24 * v.stride + 24] == 0xff0000ff && v.px[25 * v.stride + 25] == 0xff000000);
    u32 half = 0xff00ff00; memcpy(s_pool->b + 40000 + 4 * 55, &half, 4); msg(&K, vp, 1, "uuuu", 5 * 256, 5 * 256, 1 * 256, 1 * 256); show(&K, s1, sm); wl_top_view(s_top, &v); CHECK(v.px[5 * v.stride + 5] == half && v.px[24 * v.stride + 24] == half);
    msg(&K, vp, 1, "uuuu", 5 * 256, 5 * 256, 6 * 256, 1 * 256); msg(&K, s1, 6, ""); CHECK(wl_client_dead(K.c)); stop(&K);   /* a source outside its buffer */
    start(&K, &s_con); s1 = surface(&K); s2 = surface(&K); msg(&K, K.sub, 1, "uuu", K.next++, s1, s2); msg(&K, K.sub, 1, "uuu", K.next++, s2, s1); CHECK(wl_client_dead(K.c)); stop(&K);   /* a ring */
    reset(); start(&K, &s_con); p = pool(&K, 80000); big = buffer(&K, p, 0, 50, 50, 1); sm = buffer(&K, p, 40000, 10, 10, 0); w = window(&K, big); s1 = surface(&K); msg(&K, K.sub, 1, "uuu", K.next++, s1, w.s); show(&K, s1, sm);
    msg(&K, w.s, 0, ""); msg(&K, s1, 6, ""); show(&K, s1, sm); CHECK(s_gone == 1); stop(&K);                                  /* its window goes first */
}
static u32 positioner(cl_t *k, u32 w, u32 h, u32 ax, u32 ay, u32 aw, u32 ah, u32 anchor, u32 grav, u32 adj) {
    u32 id = k->next++; msg(k, k->wm, 1, "u", id); msg(k, id, 1, "uu", w, h); msg(k, id, 2, "uuuu", ax, ay, aw, ah); msg(k, id, 3, "u", anchor); msg(k, id, 4, "u", grav); msg(k, id, 5, "u", adj); return id;
}
static win_t popup(cl_t *k, win_t par, u32 pos, u32 buf, bool grab) {
    win_t w; w.s = surface(k); w.xs = k->next++; msg(k, k->wm, 2, "uu", w.xs, w.s); w.xt = k->next++; msg(k, w.xs, 2, "uuu", w.xt, par.xs, pos);
    if (grab) msg(k, w.xt, 1, "uu", k->seat, 1);
    msg(k, w.s, 6, ""); ack(k, w.xs); show(k, w.s, buf); return w;
}
static void t_popup(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 200000), b = buffer(&K, p, 0, 200, 200, 1), m = buffer(&K, p, 160000, 50, 40, 0); win_t w = window(&K, b); wl_rect_t r; wl_view_t v;
    u32 ptr = K.next++, kbd = K.next++; msg(&K, K.seat, 0, "u", ptr); msg(&K, K.seat, 1, "u", kbd); wl_kbd_focus(s_top);
#define POS(want_x, want_y, want_w, want_h, ...) do { u32 q = positioner(&K, __VA_ARGS__); win_t o = popup(&K, w, q, m, false); ev_t *e = find(&K, o.xt, 0); \
        if (!e || (i32)e->w[0] != (want_x) || (i32)e->w[1] != (want_y) || (i32)e->w[2] != (want_w) || (i32)e->w[3] != (want_h)) { fails++; printf("FAIL %d: popup at %d,%d %dx%d\n", __LINE__, e ? (i32)e->w[0] : -1, e ? (i32)e->w[1] : -1, e ? (i32)e->w[2] : -1, e ? (i32)e->w[3] : -1); } \
        msg(&K, o.xt, 0, ""); msg(&K, o.xs, 0, ""); msg(&K, o.s, 0, ""); } while (0)
    POS(10, 40, 50, 40, 50, 40, 10, 20, 30, 20, 6, 8, 0);            /* below its button, from the left edge to the right */
    POS(35, 40, 50, 40, 50, 40, 10, 20, 100, 20, 2, 2, 0);           /* centred below */
    s_bounds = (wl_rect_t){ 0, 0, 200, 70 };
    POS(10, 40, 50, 40, 50, 40, 10, 20, 30, 20, 6, 8, 0);            /* no permission to move: it hangs over */
    POS(10, 30, 50, 40, 50, 40, 10, 20, 30, 20, 6, 8, 2);            /* slides up */
    POS(10, 40, 50, 30, 50, 40, 10, 20, 30, 20, 6, 8, 32);           /* shrinks */
    POS(10, 5, 50, 40, 50, 40, 10, 45, 30, 20, 6, 8, 8);             /* flips over the button */
    s_bounds = (wl_rect_t){ -100, -50, 1000, 700 };
    int pops = s_pops; u32 q = positioner(&K, 50, 40, 10, 20, 30, 20, 6, 8, 0); win_t o = popup(&K, w, q, m, true); CHECK(wl_popup_count() == 1 && s_pops > pops && wl_popup_get(0, &r, &v) == s_top && r.x == 10 && r.y == 40 && r.w == 50 && v.w == 50);
    win_t o2 = popup(&K, o, positioner(&K, 50, 40, 0, 10, 50, 10, 7, 8, 0), m, true); CHECK(wl_popup_count() == 2 && wl_popup_get(1, &r, &v) && r.x == 60 && r.y == 50);   /* a submenu, in the window's coordinates */
    CHECK(wl_popup_grab() && wl_popup_hit(s_top, 65, 55) && !wl_popup_hit(s_top, 5, 5));
    clear(&K); wl_pointer_move(s_top, 65, 55, 1); wl_client_flush(K.c); ev_t *e = find(&K, ptr, 0); CHECK(e && e->w[1] == o2.s && e->w[2] == 5 * 256 && e->w[3] == 5 * 256);
    CHECK(find(&K, kbd, 1) == 0 || find(&K, kbd, 1)->w[1] == o2.s);
    wl_popup_dismiss(); wl_client_flush(K.c); CHECK(ev(&K, o2.xt, 1) && ev(&K, o.xt, 1) && wl_popup_count() == 0 && !wl_popup_grab());  /* the last one first */
    msg(&K, o2.xt, 0, ""); msg(&K, o.xt, 0, ""); CHECK(!wl_client_dead(K.c));
    o = popup(&K, w, q, m, true); CHECK(wl_popup_count() == 1); stop(&K); CHECK(wl_popup_count() == 0 && !wl_popup_grab());
    start(&K, &s_con); w = toplevel(&K); u32 bare = K.next++; msg(&K, K.wm, 1, "u", bare); u32 s = surface(&K), xs = K.next++; msg(&K, K.wm, 2, "uu", xs, s); msg(&K, xs, 2, "uuu", K.next, w.xs, bare); CHECK(wl_client_dead(K.c)); stop(&K);   /* a place without a size */
}
static void t_pointer(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 80000), b = buffer(&K, p, 0, 100, 100, 1), sm = buffer(&K, p, 40000, 20, 20, 1); win_t w = window(&K, b);
    u32 s1 = surface(&K), u1 = K.next++; msg(&K, K.sub, 1, "uuu", u1, s1, w.s); msg(&K, u1, 1, "uu", 50, 50); show(&K, s1, sm); msg(&K, w.s, 6, "");
    u32 ptr = K.next++; msg(&K, K.seat, 0, "u", ptr); clear(&K);
    wl_pointer_move(s_top, 10, 12, 5); wl_client_flush(K.c); ev_t *e = find(&K, ptr, EV_wl_pointer_enter); CHECK(e && e->w[1] == w.s && e->w[2] == 10 * 256 && e->w[3] == 12 * 256 && find(&K, ptr, EV_wl_pointer_frame));
    clear(&K); wl_pointer_move(s_top, 11, 12, 6); wl_client_flush(K.c); e = find(&K, ptr, EV_wl_pointer_motion); CHECK(e && e->w[0] == 6 && e->w[1] == 11 * 256 && !find(&K, ptr, EV_wl_pointer_enter));
    u32 n = K.io->n; wl_pointer_move(s_top, 11, 12, 7); wl_client_flush(K.c); CHECK(K.io->n == n);                        /* it did not move */
    clear(&K); wl_pointer_move(s_top, 55, 56, 8); wl_client_flush(K.c); e = find(&K, ptr, EV_wl_pointer_enter); CHECK(find(&K, ptr, EV_wl_pointer_leave) && e && e->w[1] == s1 && e->w[2] == 5 * 256 && e->w[3] == 6 * 256);
    clear(&K); wl_pointer_button(0x110, true, 9); wl_pointer_move(s_top, -30, 200, 10); wl_client_flush(K.c); e = find(&K, ptr, EV_wl_pointer_button); CHECK(e && e->w[2] == 0x110 && e->w[3] == 1);
    e = find(&K, ptr, EV_wl_pointer_motion); CHECK(e && (i32)e->w[1] == -80 * 256 && e->w[2] == 150 * 256 && !find(&K, ptr, EV_wl_pointer_leave));   /* a drag stays with what it began on */
    s_ch = 0; msg(&K, w.xt, 5, "uu", K.seat, 1); CHECK((s_ch & WL_CH_MOVE) && find(&K, ptr, EV_wl_pointer_leave)); clear(&K); wl_pointer_button(0x110, false, 11); wl_client_flush(K.c); CHECK(!find(&K, ptr, EV_wl_pointer_button));   /* that drag is CareOS's now */
    wl_pointer_move(s_top, 5, 5, 11); clear(&K); wl_pointer_button(0x110, true, 11); wl_client_flush(K.c); CHECK(find(&K, ptr, EV_wl_pointer_button)); msg(&K, w.xt, 5, "uu", K.seat, 1);
    wl_pointer_move(s_top, 5, 5, 11); clear(&K); wl_pointer_button(0x110, true, 11); wl_client_flush(K.c); CHECK(find(&K, ptr, EV_wl_pointer_button)); msg(&K, w.xt, 5, "uu", K.seat, 1);   /* nobody tells of that drag's release: the next press counts all the same */
    wl_pointer_move(s_top, 5, 5, 11); wl_pointer_button(0x110, true, 11); msg(&K, w.xt, 6, "uuu", K.seat, 1, 10); CHECK((s_ch & WL_CH_RESIZE) && s_top->edges == 10); wl_pointer_button(0x110, false, 11);
    wl_pointer_move(s_top, 5, 5, 11); wl_pointer_button(0x110, true, 11); wl_pointer_move(s_top, -9, 5, 11); clear(&K); wl_pointer_button(0x110, false, 11); wl_client_flush(K.c); CHECK(find(&K, ptr, EV_wl_pointer_button) && find(&K, ptr, EV_wl_pointer_button)->w[3] == 0 && find(&K, ptr, EV_wl_pointer_leave));
    s_ch = 0; msg(&K, w.xt, 5, "uu", K.seat, 1); CHECK(!(s_ch & WL_CH_MOVE));                                             /* no button down: it may not */
    clear(&K); wl_pointer_move(s_top, 10, 10, 12); wl_pointer_wheel(2, false, 13); wl_client_flush(K.c); e = find(&K, ptr, EV_wl_pointer_axis); CHECK(e && e->w[1] == 0 && (i32)e->w[2] == 20 * 256 && find(&K, ptr, EV_wl_pointer_axis_value120)->w[1] == 240);
    wl_view_t v; i32 hx, hy; u32 sh; CHECK(wl_cursor(&v, &hx, &hy, &sh) == 0); u32 cs = surface(&K), ser = find(&K, ptr, EV_wl_pointer_enter)->w[0];
    msg(&K, ptr, 0, "uuuu", ser, 0, 0, 0); CHECK(wl_cursor(&v, &hx, &hy, &sh) == 1);
    msg(&K, ptr, 0, "uuuu", ser, cs, 3, 4); show(&K, cs, sm); CHECK(wl_cursor(&v, &hx, &hy, &sh) == 2 && v.w == 20 && hx == 3 && hy == 4);
    u32 cm = bind(&K, "wp_cursor_shape_manager_v1", 1), cd = K.next++; msg(&K, cm, 1, "uu", cd, ptr); msg(&K, cd, 1, "uu", ser, 9); CHECK(wl_cursor(&v, &hx, &hy, &sh) == 3 && sh == 9);
    clear(&K); wl_pointer_move(0, 0, 0, 14); wl_client_flush(K.c); CHECK(find(&K, ptr, EV_wl_pointer_leave) && wl_cursor(&v, &hx, &hy, &sh) == 0);
    u32 reg = K.next++; msg(&K, K.comp, 1, "u", reg); msg(&K, reg, 1, "uuuu", 0, 0, 20, 20); msg(&K, w.s, 5, "u", reg); msg(&K, reg, 0, ""); msg(&K, w.s, 6, ""); clear(&K);
    wl_pointer_move(s_top, 30, 30, 15); wl_client_flush(K.c); CHECK(!find(&K, ptr, 0)); wl_pointer_move(s_top, 19, 19, 15); wl_client_flush(K.c); CHECK(find(&K, ptr, 0));   /* only where it takes input */
    msg(&K, w.xt, 0, ""); msg(&K, w.s, 0, ""); wl_pointer_move(0, 0, 0, 16); wl_pointer_button(0x110, true, 17); wl_pointer_button(0x110, false, 17); stop(&K);
}
static void t_keys(void) {
    reset(); start(&K, &s_con); u32 p = pool(&K, 40000), b = buffer(&K, p, 0, 100, 100, 1); win_t w = window(&K, b), w2 = window(&K, b); u32 kb = K.next++;
    K.io->fds = 0; msg(&K, K.seat, 1, "u", kb); ev_t *e = find(&K, kb, 0); u32 len; const char *t = wl_keymap_text(0, &len); CHECK(e && e->w[0] == 1 && e->w[1] == len && K.io->fds == 1 && strlen(t) + 1 == len && find(&K, kb, 5));
    clear(&K); wl_key(30, true, 1); wl_client_flush(K.c); CHECK(K.io->n == 0); wl_key(30, false, 1);                       /* nobody has the focus */
    wl_kbd_focus(s_top); wl_client_flush(K.c); e = find(&K, kb, 1); CHECK(e && e->w[1] == w.s && e->w[2] == 0 && find(&K, kb, 4));
    clear(&K); wl_key(30, true, 2); wl_key(30, true, 3); wl_client_flush(K.c); CHECK(ev(&K, kb, 3) && !ev(&K, kb, 3));      /* repeats are the program's own business */
    clear(&K); wl_mods(1, 0); wl_client_flush(K.c); e = find(&K, kb, 4); CHECK(e && e->w[1] == 1 && e->w[3] == 0); wl_mods(0, 2); wl_client_flush(K.c); CHECK(find(&K, kb, 4)->w[3] == 2); wl_mods(0, 0);
    clear(&K); wl_kbd_focus(s_top2); wl_client_flush(K.c); e = find(&K, kb, 1); CHECK(find(&K, kb, 2)->w[1] == w.s && e && e->w[1] == w2.s && e->w[2] == 0);
    clear(&K); wl_key(30, false, 4); wl_client_flush(K.c); CHECK(!find(&K, kb, 3));                                          /* that press was the other window's */
    msg(&K, w2.xt, 0, ""); msg(&K, w2.s, 0, ""); wl_key(31, true, 5); wl_kbd_focus(0); stop(&K);
    for (u32 l = 0; l < 4; l++) { t = wl_keymap_text(l, &len); CHECK(t && strstr(t, "xkb_keymap") && strstr(t, "xkb_symbols")); }
}
static void t_clip(void) {
    reset(); int live = s_live; start(&K, &s_con);
    u32 p = pool(&K, 40000), b = buffer(&K, p, 0, 100, 100, 1); window(&K, b); u32 dm = bind(&K, "wl_data_device_manager", 3), dd = K.next++; msg(&K, dm, 1, "uu", dd, K.seat);
    wl_clip_changed(true); wl_kbd_focus(s_top); wl_client_flush(K.c); ev_t *e = find(&K, dd, 5); CHECK(e && e->w[0] >= 0xff000000u); u32 off = e ? e->w[0] : 0; bool utf = false;
    for (u32 i = 0; i < K.io->n; i++) if (K.io->e[i].id == off && K.io->e[i].op == 0 && !strcmp((char *)&K.io->e[i].w[1], "text/plain;charset=utf-8")) utf = true;
    CHECK(utf); u8 buf[64]; u32 m[] = { off, 0, 11, 0x74786574, 0x616c702f, 0x00006e69 }; m[1] = 24u << 16 | 1; memcpy(buf, m, 24); void *f = mem(1);
    wl_client_input(K.c, buf, 24, &f, 1); CHECK(s_give == 1 && !wl_client_dead(K.c));                                     /* paste */
    u32 src = K.next++; msg(&K, dm, 0, "u", src); msg(&K, src, 0, "s", "text/plain;charset=utf-8"); K.io->fds = 0; msg(&K, dd, 1, "uu", src, 1); CHECK(s_take == 1 && find(&K, src, EV_wl_data_source_send) && K.io->fds == 1);   /* copy */
    wl_clip_changed(true); wl_client_flush(K.c); CHECK(find(&K, src, EV_wl_data_source_cancelled)); wl_clip_changed(false); wl_client_flush(K.c); CHECK(find(&K, dd, 5)->w[0] == 0);
    msg(&K, off, 2, ""); CHECK(!wl_client_dead(K.c)); stop(&K); CHECK(s_live == live);
}
static void t_drag(void) {
    static const char F[] = "file:///careos/home/a/b.png\r\n";
    reset(); int live = s_live; start(&K, &s_con);
    u32 p = pool(&K, 40000), b = buffer(&K, p, 0, 100, 100, 1); window(&K, b); u32 dm = bind(&K, "wl_data_device_manager", 3), dd = K.next++; msg(&K, dm, 1, "uu", dd, K.seat);
    for (int round = 0; round < 4; round++) {                                                                              /* 0 it wants it, then dropped; 1 dropped first; 2 dropped, never wanted; 3 called off */
        clear(&K); s_said[0] = 0; wl_drag_begin(true, F, sizeof F - 1); wl_drag_move(s_top, 10, 20, 5); wl_client_flush(K.c);
        ev_t *e = find(&K, dd, EV_wl_data_device_enter), *o = find(&K, dd, EV_wl_data_device_data_offer); CHECK(e && o && (i32)e->w[2] == 10 * 256 && (i32)e->w[3] == 20 * 256 && e->w[4] == o->w[0]); if (!e || !o) break;
        u32 off = o->w[0], ser = e->w[0]; o = find(&K, off, EV_wl_data_offer_offer); CHECK(o && !strcmp((char *)&o->w[1], "text/uri-list")); CHECK(!wl_drag_wanted());
        wl_drag_move(s_top, 11, 20, 6); wl_client_flush(K.c); CHECK(find(&K, dd, EV_wl_data_device_motion));
        if (round == 1 || round == 2) { wl_drag_end(true); wl_client_flush(K.c); CHECK(wl_drag_landing() && !find(&K, dd, EV_wl_data_device_drop)); }
        if (round != 2) { msg(&K, off, REQ_wl_data_offer_accept, "us", ser, "text/uri-list"); msg(&K, off, REQ_wl_data_offer_set_actions, "uu", 3, 1); wl_client_flush(K.c); o = find(&K, off, EV_wl_data_offer_action); CHECK(o && o->w[0] == 1); }
        if (round == 0) { CHECK(wl_drag_wanted()); wl_drag_end(true); }
        if (round >= 2) wl_drag_end(false);
        wl_client_flush(K.c); CHECK(!wl_drag_landing() && !!find(&K, dd, EV_wl_data_device_drop) == (round < 2) && !!find(&K, dd, EV_wl_data_device_leave) == (round >= 2));
        if (round < 2) { u8 buf[64]; u32 m[2 + 1 + 4] = { off, 28u << 16 | REQ_wl_data_offer_receive, 14 }; memcpy(m + 3, "text/uri-list\0\0", 16); memcpy(buf, m, 28); void *f = mem(1); wl_client_input(K.c, buf, 28, &f, 1); CHECK(!strcmp(s_said, F)); msg(&K, off, REQ_wl_data_offer_finish, ""); }
        msg(&K, off, REQ_wl_data_offer_destroy, ""); CHECK(!wl_client_dead(K.c));
    }
    wl_drag_begin(true, F, sizeof F - 1); wl_drag_move(s_top, 1, 1, 7); stop(&K); wl_drag_move(0, 0, 0, 8); wl_drag_end(true); CHECK(s_live == live && !wl_drag_landing());   /* the program ends under it */
}
static void t_late(void) {
    reset(); start(&K, &s_con); clear(&K); u32 m[300]; for (u32 i = 0; i < 100; i++) { m[i * 3] = 1; m[i * 3 + 1] = 12u << 16; m[i * 3 + 2] = K.next; }
    s_late = 10; wl_client_input(K.c, (u8 *)m, sizeof m, 0, 0); wl_client_flush(K.c); CHECK(wl_client_behind(K.c) && K.io->n == 22);   /* the first and ten more, a callback and an id each */
    wl_client_run(K.c); wl_client_flush(K.c); CHECK(wl_client_behind(K.c) && K.io->n == 24);                                /* never none at all */
    s_late = -1; wl_client_run(K.c); wl_client_flush(K.c); CHECK(!wl_client_behind(K.c) && K.io->n == 200 && !wl_client_dead(K.c)); stop(&K);
}
static void t_limits(void) {
    reset(); start(&K, &s_con); s_con.full = true; u8 b[12]; u32 n = 0;
    for (; n < 200000 && !wl_client_dead(K.c); n++) { u32 m[3] = { 1, 12u << 16, K.next }; memcpy(b, m, 12); wl_client_input(K.c, b, 12, 0, 0); }
    CHECK(wl_client_dead(K.c) && n * 24 >= 1000000 && n * 24 < 1300000); stop(&K);                                          /* it never reads: gone after 1 MiB */
    start(&K, &s_con); s_con.limit = 7; msg(&K, 1, 0, "u", K.next); wl_client_flush(K.c); for (int i = 0; i < 20; i++) wl_client_flush(K.c); CHECK(find(&K, K.next, 0) && !wl_client_waiting(K.c)); stop(&K);
    start(&K, &s_con); s_con.gone = true; msg(&K, 1, 0, "u", K.next); CHECK(wl_client_dead(K.c)); stop(&K);
    start(&K, &s_con); for (u32 i = 0; i < 100000 && !wl_client_dead(K.c); i++) { u32 m[3] = { K.comp, 12u << 16, K.next++ }; wl_client_input(K.c, (u8 *)m, 12, 0, 0); } CHECK(wl_client_dead(K.c)); stop(&K);   /* too many objects */
    reset(); start(&K, &s_con); u32 p = pool(&K, 40000), bf = buffer(&K, p, 0, 100, 100, 1); window(&K, bf); cl_t two; start(&two, &s_con2); u32 q = pool(&two, 40000); window(&two, buffer(&two, q, 0, 100, 100, 1));
    clear(&two); u32 big = pool(&two, 4000000), bb = buffer(&two, big, 0, 1000, 1000, 1); n = 0;
    for (; n < 200 && !wl_client_dead(two.c); n++) show(&two, surface(&two), bb);
    CHECK(wl_client_dead(two.c) && n >= 50 && n <= 70 && !wl_client_dead(K.c)); stop(&two);                                 /* pictures: 256 MB for one program */
    start(&two, &s_con2); for (n = 0; n < 30000 && !wl_client_dead(two.c); n++) { u32 g = two.next++; msg(&two, two.comp, 1, "u", g); for (u32 i = 0; i < 1000 && !wl_client_dead(two.c); i++) msg(&two, g, 1, "uuuu", i, i, 5, 5); clear(&two); }
    CHECK(wl_client_dead(two.c) && n < 14000); stop(&two);                                                                  /* regions count too */
    start(&two, &s_con2); big = pool(&two, 4000000); bb = buffer(&two, big, 0, 1000, 1000, 1); for (n = 0; n < 60; n++) show(&two, surface(&two), bb);
    CHECK(!wl_client_dead(two.c)); cl_t tre; static con_t c3; start(&tre, &c3); big = pool(&tre, 4000000); bb = buffer(&tre, big, 0, 1000, 1000, 1); for (n = 0; n < 60 && !wl_client_dead(tre.c); n++) show(&tre, surface(&tre), bb);
    CHECK(wl_client_dead(tre.c) && n > 30 && n < 45 && !wl_client_dead(two.c) && !wl_client_dead(K.c)); stop(&two); stop(&tre);   /* and 384 MB for all */
    s_top2 = 0; s_gone = 0; start(&two, &s_con2); q = pool(&two, 40000); window(&two, buffer(&two, q, 0, 100, 100, 1));
    msg(&two, 777, 0, ""); CHECK(wl_client_dead(two.c) && !wl_client_dead(K.c) && s_top); wl_kbd_focus(s_top2); wl_pointer_move(s_top2, 5, 5, 1); stop(&two); CHECK(s_gone == 1 && s_top); wl_kbd_focus(s_top); wl_pointer_move(s_top, 5, 5, 1); stop(&K);
}
static u32 s_rng = 12345; static u32 rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
static void t_fuzz(void) {
    int live = s_live; u32 deaths = 0;
#define WL_N 200000
    for (u32 i = 0, on = 0; i < WL_N; i++) {
        if (!on || wl_client_dead(K.c)) {
            if (on) { stop(&K); deaths++; } reset(); start(&K, &s_con); on = 1; bind(&K, "wl_data_device_manager", 3); bind(&K, "zxdg_decoration_manager_v1", 1); bind(&K, "wp_cursor_shape_manager_v1", 1); bind(&K, "org_kde_kwin_server_decoration_manager", 1);
            u32 p = pool(&K, 40000), b = buffer(&K, p, 0, 50, 50, 0), b2 = buffer(&K, p, 10000, 20, 20, 1); win_t w = window(&K, b); msg(&K, K.seat, 0, "u", K.next++); msg(&K, K.seat, 1, "u", K.next++);
            popup(&K, w, positioner(&K, 20, 20, 1, 1, 5, 5, 6, 8, 63), b2, rnd() & 1); u32 s = surface(&K); msg(&K, K.sub, 1, "uuu", K.next++, s, w.s); msg(&K, K.vp, 1, "uu", K.next++, s); show(&K, s, b2); msg(&K, w.s, 6, "");
        }
        /* mostly well-formed messages, so that they get past the parser */
        u32 m[12], id = 1 + rnd() % K.next, op = rnd() % (rnd() % 4 ? 8 : 15), k = 2, args = rnd() % 7; void *f[1]; u32 nf = 0;
        for (u32 a = 0; a < args; a++) { u32 r = rnd() % 8; m[k++] = r < 3 ? 1 + rnd() % (K.next + 1) : r < 5 ? rnd() % 64 : r == 5 ? 0 : r == 6 ? K.next : rnd(); }
        if (rnd() % 16 == 0) { f[0] = mem(rnd() % 5000); nf = 1; }
        m[0] = id; m[1] = (k * 4) << 16 | op; if (rnd() % 400 == 0) m[1] = rnd();
        u32 before = K.next; s_late = rnd() % 4 ? -1 : 0; wl_client_input(K.c, (u8 *)m, k * 4, nf ? f : 0, nf); s_late = -1; wl_client_run(K.c); for (u32 a = 2; a < k; a++) if (m[a] == before && !wl_client_dead(K.c)) { K.next++; break; }
        if (rnd() % 8 == 0) { wl_top_t *t = rnd() % 3 ? s_top : s_top2; wl_view_t v; switch (rnd() % 12) {
            case 0: wl_pointer_move(t, (i32)(rnd() % 80) - 10, (i32)(rnd() % 80) - 10, i); break; case 1: wl_pointer_button(0x110, rnd() & 1, i); break; case 2: wl_kbd_focus(t); break; case 3: wl_key(rnd() % 100, rnd() & 1, i); break;
            case 4: if (t) wl_top_configure(t, (i32)(rnd() % 500), (i32)(rnd() % 500), rnd() % 16); break; case 5: if (t) wl_top_frame(t, i); break; case 6: wl_popup_dismiss(); break; case 7: wl_clip_changed(rnd() & 1); break; case 8: wl_drag_begin(rnd() & 1, "file:///a\r\n", 11); break; case 9: wl_drag_move(t, (i32)(rnd() % 80), (i32)(rnd() % 80), i); break; case 10: wl_drag_end(rnd() & 1); break;
            default: if (t) wl_top_view(t, &v); for (u32 q = 0; q < wl_popup_count(); q++) { wl_rect_t r; wl_popup_get(q, &r, &v); } { i32 x, y; u32 s; wl_cursor(&v, &x, &y, &s); } } }
        wl_client_flush(K.c); if (K.io->n > 3000) clear(&K);
    }
    stop(&K); CHECK(s_live == live && deaths > 100); if (s_live != live) printf("  fds left: %d\n", s_live - live);
    wl_kbd_focus(0); wl_pointer_move(0, 0, 0, 0);
}
/* Only what changed is drawn again, and the picture is the one drawing everything gives. */
static u32 pick(u32 n) { static u32 s = 12345; s = s * 1103515245u + 12345u; return (s >> 8) % n; }
extern u64 wl_drawn;
static void t_damage(void) {
    enum { W = 200, H = 150, SW = 60, SH = 40 };
    reset(); start(&K, &s_con); wl_view_t v; u32 p = pool(&K, 400000), big = buffer(&K, p, 0, W, H, 1), sb[3], ss[3], su[3], sv[3];
    fill(0, W * H, 0xff102030);
    win_t w = window(&K, big);
    for (u32 i = 0; i < 3; i++) {
        sb[i] = buffer(&K, p, 200000 + i * 20000, SW, SH, i == 0); fill(200000 + i * 20000, SW * SH, 0x80400000u + i * 777);
        ss[i] = surface(&K); su[i] = K.next++; sv[i] = K.next++;
        msg(&K, K.sub, 1, "uuu", su[i], ss[i], w.s); msg(&K, su[i], 1, "uu", 10 + 45 * i, 20 + 30 * i); msg(&K, su[i], 5, ""); msg(&K, K.vp, 1, "uu", sv[i], ss[i]); show(&K, ss[i], sb[i]);
    }
    msg(&K, w.s, 6, ""); CHECK(wl_top_view(s_top, &v));
    u32 dot = 0xffffffff; memcpy(s_pool->b + 200000 + (5 * SW + 7) * 4, &dot, 4);
    msg(&K, ss[0], 1, "uuu", sb[0], 0, 0); msg(&K, ss[0], 9, "uuuu", 7, 5, 1, 1); msg(&K, ss[0], 6, "");
    wl_rect_t nw; bool all;
    u64 was = wl_drawn; CHECK(wl_top_news(s_top, &v, &nw, &all)); CHECK(v.px[25 * v.stride + 17] == dot && wl_drawn > was && wl_drawn - was < 100);
    CHECK(wl_top_news(s_top, &v, &nw, &all) && !all && !nw.w);                                   /* asked once, told once */
    was = wl_drawn; msg(&K, w.s, 6, ""); wl_top_view(s_top, &v); CHECK(wl_drawn == was);         /* nothing new at all */
    static u32 seen[W * H]; int bad = 0;
    for (u32 n = 0; n < 1500 && !bad; n++) {
        for (u32 k = pick(4); k-- > 0;) {
            u32 i = pick(4), bw = i == 3 ? W : SW, bh = i == 3 ? H : SH, off = i == 3 ? 0 : 200000 + i * 20000, sf = i == 3 ? w.s : ss[i];
            u32 x = pick(bw), y = pick(bh), rw = 1 + pick(bw - x), rh = 1 + pick(bh - y), a = pick(3) * 127, c = (i == 3 ? 255 : a) << 24 | (a ? pick(a + 1) * 0x010101 : 0);
            for (u32 r = y; r < y + rh; r++) fill(off + (r * bw + x) * 4, rw, c);
            msg(&K, sf, 1, "uuu", i == 3 ? big : sb[i], 0, 0);
            if (pick(2)) msg(&K, sf, 9, "uuuu", x, y, rw, rh); else msg(&K, sf, 2, "uuuu", 0, 0, 9999, 9999);
            if (i < 3 && !pick(6)) msg(&K, su[i], 1, "uu", pick(W), pick(H));
            if (i < 3 && !pick(6)) { if (pick(3)) msg(&K, sv[i], 2, "uu", 1 + pick(150), 1 + pick(120)); else msg(&K, sv[i], 2, "uu", -1, -1); }
            if (i < 3 && !pick(6)) { if (pick(3)) msg(&K, sv[i], 1, "uuuu", pick(20) * 256, pick(20) * 256, (1 + pick(40)) * 256, (1 + pick(20)) * 256); else msg(&K, sv[i], 1, "uuuu", -256, -256, -256, -256); if (pick(2)) msg(&K, sv[i], 2, "uu", 77, 33); }
            msg(&K, sf, 6, "");
            if (!pick(5)) msg(&K, w.s, 6, "");
        }
        if (wl_client_dead(K.c)) { bad = 2; break; }
        wl_top_view(s_top, &v);
        for (u32 y = 0; y < H; y++) memcpy(seen + y * W, v.px + y * v.stride, W * 4);
        msg(&K, w.s, 6, ""); if (wl_top_view(s_top, &v)) for (u32 y = 0; y < H; y++) memcpy(seen + y * W, v.px + y * v.stride, W * 4);
        msg(&K, w.xs, 3, "uuuu", 0, 0, W - 1, H); msg(&K, w.s, 6, ""); wl_top_view(s_top, &v);
        msg(&K, w.xs, 3, "uuuu", 0, 0, W, H); msg(&K, w.s, 6, ""); wl_top_view(s_top, &v);     /* another size: all of it is drawn */
        for (u32 y = 0; y < H; y++) if (memcmp(seen + y * W, v.px + y * v.stride, W * 4)) bad = 1;
    }
    CHECK(!bad); if (bad == 2) { ev_t *e = find(&K, 1, 0); printf("died: %s\n", e ? (char *)&e->w[3] : "?"); }
    stop(&K);
}
/* A window shown at 1.5: the program is told, and once it draws 1.5 times the pixels they are shown one to one. */
static void t_scale(void) {
    reset(); start(&K, &s_con); u32 fm = bind(&K, "wp_fractional_scale_manager_v1", 1); wl_view_t v; wl_rect_t r;
    u32 p = pool(&K, 200000), one = buffer(&K, p, 0, 40, 20, 1), big = buffer(&K, p, 4000, 60, 30, 1), sub1 = buffer(&K, p, 12000, 10, 10, 1), sub15 = buffer(&K, p, 13000, 15, 15, 1), s1, u1;
    win_t w = window(&K, one); u32 f = K.next++; msg(&K, fm, 1, "uu", f, w.s); CHECK(find(&K, f, 0) && find(&K, f, 0)->w[0] == 120);
    s1 = surface(&K); u1 = K.next++; msg(&K, K.sub, 1, "uuu", u1, s1, w.s); u32 f1 = K.next++; msg(&K, fm, 1, "uu", f1, s1); clear(&K);
    CHECK(wl_top_view(s_top, &v) && v.w == 40 && v.pw == 40);
    wl_top_scale(s_top, 120); wl_client_flush(K.c); CHECK(!find(&K, f, 0));                                                   /* nothing new */
    wl_top_scale(s_top, 180); wl_client_flush(K.c); CHECK(find(&K, f, 0) && find(&K, f, 0)->w[0] == 180 && find(&K, f1, 0) && find(&K, f1, 0)->w[0] == 180);
    clear(&K); wl_top_scale(s_top, 180); wl_client_flush(K.c); CHECK(!find(&K, f, 0));                                        /* told once */
    CHECK(wl_top_view(s_top, &v) && v.w == 40 && v.h == 20 && v.pw == 40 && v.ph == 20);                                      /* it has not drawn for it yet */
    for (u32 i = 0; i < 60 * 30; i++) { u32 c = 0xff000000 | i; memcpy(s_pool->b + 4000 + i * 4, &c, 4); }
    u32 vp = K.next++; msg(&K, K.vp, 1, "uu", vp, w.s); msg(&K, vp, 2, "uu", 40, 20); show(&K, w.s, big);
    CHECK(wl_top_view(s_top, &v) && v.w == 40 && v.h == 20 && v.pw == 60 && v.ph == 30 && v.px[29 * v.stride + 59] == (0xff000000 | 1799) && v.px[7 * v.stride + 31] == (0xff000000 | 451));
    /* with something in it: at its place in real pixels, sharp when drawn for it, smooth when not */
    for (u32 i = 0; i < 225; i++) { u32 c = 0xff800000 | i; memcpy(s_pool->b + 13000 + i * 4, &c, 4); }
    u32 v1 = K.next++; msg(&K, K.vp, 1, "uu", v1, s1); msg(&K, v1, 2, "uu", 10, 10); msg(&K, u1, 1, "uu", 4, 6); msg(&K, u1, 5, ""); show(&K, s1, sub15); msg(&K, w.s, 6, "");
    CHECK(wl_top_view(s_top, &v) && v.pw == 60 && v.ph == 30 && v.px[9 * v.stride + 6] == 0xff800000 && v.px[23 * v.stride + 20] == (0xff800000 | 224) && v.px[9 * v.stride + 5] == (0xff000000 | 545) && v.px[24 * v.stride + 20] == (0xff000000 | 1460));
    fill(12000, 50, 0xff000000); fill(12200, 50, 0xff0000ff); show(&K, s1, sub1); wl_top_view(s_top, &v);
    u32 a = v.px[9 * v.stride + 6] & 255, m = v.px[16 * v.stride + 10] & 255, z = v.px[23 * v.stride + 20] & 255; CHECK(a == 0 && z == 255 && m > 20 && m < 235);
    /* pictures that change a little are drawn a little */
    u32 dot = 0xff00ff00; memcpy(s_pool->b + 4000 + (3 * 60 + 40) * 4, &dot, 4); msg(&K, w.s, 1, "uuu", big, 0, 0); msg(&K, w.s, 9, "uuuu", 40, 3, 1, 1); msg(&K, w.s, 6, "");
    wl_rect_t nw; bool all; wl_top_news(s_top, &v, &nw, &all);
    dot = 0xff00ff01; memcpy(s_pool->b + 4000 + (3 * 60 + 40) * 4, &dot, 4); msg(&K, w.s, 1, "uuu", big, 0, 0); msg(&K, w.s, 9, "uuuu", 40, 3, 1, 1); msg(&K, w.s, 6, "");
    u64 was = wl_drawn; CHECK(wl_top_news(s_top, &v, &nw, &all) && !all); CHECK(v.px[3 * v.stride + 40] == dot && wl_drawn - was < 200);
    CHECK(nw.x <= 40 && nw.y <= 3 && nw.x + nw.w > 40 && nw.y + nw.h > 3 && nw.w < 14 && nw.h < 14);
    CHECK(wl_popup_get(0, &r, &v) == 0);
    msg(&K, f, 0, ""); msg(&K, w.s, 0, ""); msg(&K, f1, 0, ""); CHECK(!wl_client_dead(K.c)); stop(&K);
    start(&K, &s_con); fm = bind(&K, "wp_fractional_scale_manager_v1", 1); s1 = surface(&K); msg(&K, fm, 1, "uu", K.next++, s1); msg(&K, fm, 1, "uu", K.next++, s1); CHECK(died(&K, fm, 0)); stop(&K);
}

int main(void) {
    wl_init(&OPS, 1280, 720);
    t_scale();
    t_registry(); t_wire(); t_shm(); t_picture(); t_dot(); t_settled(); t_configure(); t_sub(); t_damage(); t_popup(); t_pointer(); t_keys(); t_clip(); t_drag(); t_late(); t_limits(); t_fuzz();
    printf(fails ? "test_wl_core: %d failed\n" : "test_wl_core: ok\n", fails);
    return fails != 0;
}
