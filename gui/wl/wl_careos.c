/* CareOS gui/wl/wl_careos.c -- see wl_careos.h. */
#include "wl_careos.h"
#include "wl_apps.h"
#include "webopen.h"
#include "wl_core.h"
#include "clipboard.h"
#include "canvas.h"
#include "careshell.h"
#include "cscale.h"
#include "damage.h"
#include "latecursor.h"
#include "../../drivers/keyraw.h"
#include "dnd.h"
#include "../../kernel/linux/portal.h"
#include "../../kernel/linux/lx_kio.h"
#include "../../kernel/linux/lx_vfs.h"

/* ── connections ──────────────────────────────────────────────────────────── */
#define CONS 24
typedef struct { struct lx_sock *s; wl_client_t *c; u32 session; bool kick; } con_t;
static con_t s_con[CONS];
static struct lx_sock *s_listen; static char s_path[48]; static u32 s_uid;
static bool s_up, s_redraw; static i32 s_ow, s_oh;
static lx_fd_t *box(lx_fd_t f) { lx_fd_t *p = (lx_fd_t *)kmalloc(sizeof *p); if (p) *p = f; else lx_obj_release(&f); return p; }

static i64 o_send(void *io, const u8 *b, u32 n, void **fds, u32 nfds) {
    lx_fd_t f[64];
    if (nfds > 64) return -1;
    for (u32 i = 0; i < nfds; i++) f[i] = *(lx_fd_t *)fds[i];
    return lxk_send(((con_t *)io)->s, b, n < 32768 ? n : 32768, f, nfds);
}
static void o_fd_drop(void *fd) { lx_obj_release((lx_fd_t *)fd); kfree(fd); }
static i64  o_fd_size(void *fd) { return lxk_size((lx_fd_t *)fd); }
static bool o_fd_read(void *fd, u64 off, void *to, u32 n) { return lxk_read((lx_fd_t *)fd, off, to, n); }
static void *o_fd_text(const char *s, u32 n) { lx_fd_t f; return lxk_text(&f, s, n) ? box(f) : 0; }

static void con_end(con_t *k) {
    wl_client_free(k->c);                                  /* its windows say goodbye while k is still there */
    lxk_close(k->s);
    kmemset(k, 0, sizeof *k);
}
/* A program that never waits for the screen must not hold up the desktop. */
#define TURN_MS 8u                                          /* for one program; the clock moves in steps of 4 */
#define PUMP_MS 12u                                         /* for all of them, the rest next time */
static u32 s_until, s_turn;
static bool o_late(void) { return (i32)(timer_ms() - s_until) >= 0; }
static void con_read(con_t *k) {
    static u8 buf[32768];
    s_until = timer_ms() + TURN_MS;
    wl_client_run(k->c);
    while (!wl_client_dead(k->c) && !wl_client_behind(k->c) && !o_late()) {
        lx_fd_t *f = 0; u32 nf = 0; void *fd[64]; u32 n = 0;
        i64 r = lxk_recv(k->s, buf, sizeof buf, &f, &nf);
        for (u32 i = 0; i < nf; i++) { void *p = n < 64 ? box(f[i]) : 0; if (p) fd[n++] = p; else if (n >= 64) lx_obj_release(&f[i]); }
        if (f) kfree(f);
        if (r <= 0) { for (u32 i = 0; i < n; i++) o_fd_drop(fd[i]); if (r < 0) k->kick = true; return; }
        wl_client_input(k->c, buf, (u32)r, fd, n);
    }
}
static void let_in(void) {
    for (u32 i = 0; s_listen && i < CONS; i++) {
        if (s_con[i].s) continue;
        u32 ses = 0;
        struct lx_sock *s = lxk_accept(s_listen, &ses);
        if (!s) return;
        s_con[i] = (con_t){ s, 0, ses, false };
        if (!(s_con[i].c = wl_client_new(&s_con[i]))) { lxk_close(s); s_con[i].s = 0; }
    }
}
bool wl_win_connected(u32 session) {
    let_in();
    for (u32 i = 0; i < CONS; i++) if (s_con[i].s && s_con[i].session == session) return true;
    return false;
}

/* ── windows ──────────────────────────────────────────────────────────────── */
static window_t *win_of(const wl_top_t *t) { return t ? (window_t *)t->win : 0; }
static i32 grown(i32 len, u32 s) {                          /* the smallest length that lays out as len */
    if (s == CSCALE_ONE) return len;
    i32 v = (i32)(((i64)len * s) >> 16);
    while (cscale_logical(v, s) > len) v--;
    while (cscale_logical(v, s) < len) v++;
    return v;
}
/* The size w has, or is on its way to. */
static rect_t place_of(const window_t *w) { return w->animating && w->anim_kind == WM_ANIM_NONE ? w->target_rect : w->rect; }
/* The size of w's content, as its program sees it. */
static void content(const window_t *w, i32 *cw, i32 *ch) {
    rect_t r = place_of(w); u32 s = wm_content_scale(w);
    if (w->fullscreen) { *cw = r.w; *ch = r.h; return; }
    *cw = cscale_logical(r.w, s) - 2; *ch = cscale_logical(r.h - TITLEBAR_H, s) - 1;
    if (*cw < 1) *cw = 1;
    if (*ch < 1) *ch = 1;
}
/* From the world to w's content, and back. */
static void inside(const window_t *w, i32 wx, i32 wy, i32 *cx, i32 *cy) {
    u32 s = wm_content_scale(w);
    if (w->fullscreen) { *cx = wx - w->rect.x; *cy = wy - w->rect.y; return; }
    *cx = cscale_to_content(w->rect.x, wx, s) - w->rect.x - 1;
    *cy = cscale_to_content(w->rect.y + TITLEBAR_H, wy, s) - w->rect.y - TITLEBAR_H;
}
static rect_t on_screen(const window_t *w, wl_rect_t r) {
    u32 s = wm_content_scale(w);
    if (w->fullscreen) return canvas_rect(rect_make(w->rect.x + r.x, w->rect.y + r.y, r.w, r.h));
    i32 x0 = (i32)(((i64)(r.x + 1) * s) >> 16), x1 = (i32)(((i64)(r.x + 1 + r.w) * s) >> 16);
    i32 y0 = (i32)(((i64)r.y * s) >> 16), y1 = (i32)(((i64)(r.y + r.h) * s) >> 16);
    return canvas_rect(rect_make(w->rect.x + x0, w->rect.y + TITLEBAR_H + y0, x1 - x0, y1 - y0));
}
static void set_size(window_t *w, i32 cw, i32 ch) {         /* w grows or shrinks to that content */
    u32 s = wm_content_scale(w);
    i32 ww = grown(cw + 2, s), hh = TITLEBAR_H + grown(ch + 1, s);
    wm_damage_window(w);
    if (w->animating && w->anim_kind == WM_ANIM_NONE) { w->target_rect.w = ww; w->target_rect.h = hh; }
    else { w->rect.w = w->target_rect.w = ww; w->rect.h = w->target_rect.h = hh; }
    wm_damage_window(w);
    wm_touch(w); s_redraw = true;
}
static u32 states_of(const window_t *w) {
    return (w->focused && !w->minimized ? WL_ST_ACTIVE : 0) | (w->fullscreen ? WL_ST_FULL : w->maximized ? WL_ST_MAX : 0) | (w->resizing ? WL_ST_RESIZE : 0);
}
/* The program and the window agree on a size: a change on the desktop is asked
 * of the program, one at a time; what the program chose itself is taken over,
 * unless the window is filled, snapped or being resized. */
static void settle(window_t *w, u32 now) {
    wl_top_t *t = w->wl; wl_view_t v; i32 cw, ch;
    if (w->anim_kind == WM_ANIM_CLOSE) return;
    content(w, &cw, &ch);
    if (!w->resizing) wl_top_scale(t, (wm_content_scale(w) * 120 + 32768) >> 16);      /* once the size is let go of */
    bool answered = wl_top_settled(t), sized = cw != w->wl_w || ch != w->wl_h;
    if (sized && (answered || now - w->wl_ms > 250)) { w->wl_w = cw; w->wl_h = ch; w->wl_ms = now; w->wl_vw = w->wl_vh = 0; }
    wl_top_configure(t, w->wl_w, w->wl_h, states_of(w));
    if (sized || !wl_top_settled(t) || w->maximized || w->fullscreen || w->snap || w->resizing || w->dragging) return;
    if (!wl_top_view(t, &v) || (v.w == cw && v.h == ch) || (v.w == w->wl_vw && v.h == w->wl_vh)) return;
    w->wl_vw = v.w; w->wl_vh = v.h;
    set_size(w, v.w, v.h);
    content(w, &w->wl_w, &w->wl_h);
    wl_top_adopt(t);
}
static void title_of(window_t *w) {
    w->prog = (u16)wl_prog_of(w->wl->app_id);
    const char *s = w->wl->title[0] ? w->wl->title : wl_prog_name(w->prog);
    u32 n = 0; while (s[n] && n < sizeof w->title - 1) n++;
    if (s[n]) {                                             /* too long: not cut within a word */
        n -= 3;
        while (n && ((u8)s[n] & 0xC0) == 0x80) n--;
        while (n && (s[n - 1] == ' ' || s[n - 1] == '-')) n--;
        kmemcpy(w->title, s, n); kmemcpy(w->title + n, "...", 4);
    } else { kmemcpy(w->title, s, n); w->title[n] = 0; }
    char *o = w->title;                                 /* long dashes: the title font has none */
    for (const char *c = w->title; *c; ) { if ((u8)c[0] == 0xE2 && (u8)c[1] == 0x80 && ((u8)c[2] == 0x93 || (u8)c[2] == 0x94)) { *o++ = '-'; c += 3; } else *o++ = *c++; }
    *o = 0;
}
static void asked(wl_top_t *t, u32 ch);
static void o_top_new(wl_top_t *t) {
    wl_view_t v; rect_t room = shell_free();
    wl_top_view(t, &v);
    i32 ww = v.w + 2, hh = v.h + TITLEBAR_H + 1;
    if (ww > room.w) ww = room.w;
    if (hh > room.h) hh = room.h;
    t->win = 0;
    /* A dialog belongs to its window. Else: where the program is in front, where it was
     * just started from, or where its other windows are. Nobody is taken there for it. */
    window_t *p = win_of(t->parent), *f = wm_focused(); u32 prog = wl_prog_of(t->app_id), to = wl_prog_flow(prog);
    if (p) to = p->desktop;
    else if (f && f->app == APP_LINUX && f->prog == prog) to = g_current_desktop;
    else if (to == g_current_desktop && !wl_prog_multi(prog)) { window_t *o = wm_find_prog(APP_LINUX, prog); if (o) to = o->desktop; }
    window_t *w = wm_open_new(APP_LINUX, "Linux", room.x + (room.w - ww) / 2, room.y + (room.h - hh) / 2, ww, hh);
    if (!w) { wl_top_close(t); return; }                    /* no room for one more: CareOS has said so */
    w->wl = t; t->win = w;
    title_of(w);
    if (to < wm_desktop_count() && to != g_current_desktop) {
        char msg[96]; ksprintf(msg, "It opened a window in %s.", wm_desktop_name(to));
        wm_desktop_move_window(w, to);
        notify_push(shell_win_name(w), msg, g_theme->ac);
    }
    if (p) wm_shift(w, p->rect.x + (p->rect.w - w->rect.w) / 2 - w->rect.x, p->rect.y + (p->rect.h - w->rect.h) / 2 - w->rect.y);
    content(w, &w->wl_w, &w->wl_h);
    w->wl_ms = timer_ms();
    wl_top_adopt(t);
    s_redraw = true;
}
#ifdef CAREOS_QA_WL
static u32 s_pictures;
rect_t wl_win_qa_rect(const window_t *w, i32 x, i32 y) { return on_screen(w, (wl_rect_t){ x, y, 1, 1 }); }
void wl_win_qa_size(const window_t *w, i32 *cw, i32 *ch) { content(w, cw, ch); }
u32  wl_win_qa_pictures(void) { return s_pictures; }
void gui_damage_all_qa(void) { gui_damage_full(); s_redraw = true; }
#endif
static void o_top_gone(wl_top_t *t) {
    window_t *w = win_of(t);
    t->win = 0;
    if (!w) return;
    w->wl = 0;
    if (w->fullscreen) wm_set_fullscreen(w, false);
    wm_close(w); s_redraw = true;
}
static void o_top_changed(wl_top_t *t, u32 ch) {
    window_t *w = win_of(t);
    if (!w) return;
    if (ch & (WL_CH_PICTURE | WL_CH_SIZE)) wm_touch(w);
#ifdef CAREOS_QA_WL
    s_pictures += ch & WL_CH_PICTURE;
#endif
    if (ch & WL_CH_TITLE) { title_of(w); wm_touch(w); }
    if (ch & ~(WL_CH_PICTURE | WL_CH_SIZE | WL_CH_TITLE | WL_CH_LIMITS)) asked(t, ch);
}
static void o_popups(void) { s_redraw = true; }
static void o_bounds(wl_top_t *t, wl_rect_t *r) {
    window_t *w = win_of(t);
    if (!w) { rect_t f = shell_free(); *r = (wl_rect_t){ 0, 0, f.w - 2, f.h - TITLEBAR_H - 1 }; return; }     /* no window yet: all it could get */
    rect_t b = canvas_unrect(w->fullscreen ? rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H) : shell_free());
    i32 x0, y0, x1, y1;
    inside(w, b.x, b.y, &x0, &y0); inside(w, b.x + b.w, b.y + b.h, &x1, &y1);
    *r = (wl_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}
void wl_win_limits(const window_t *w, i32 *minw, i32 *minh, i32 *maxw, i32 *maxh) {
    const wl_top_t *t = w->wl; u32 s = wm_content_scale(w);
    i32 a = 160, b = TITLEBAR_H + 40;
    *maxw = *maxh = 0;
    if (t) {
        if (t->min_w > 0 && t->min_w < 16384 && grown(t->min_w + 2, s) > a) a = grown(t->min_w + 2, s);
        if (t->min_h > 0 && t->min_h < 16384 && TITLEBAR_H + grown(t->min_h + 1, s) > b) b = TITLEBAR_H + grown(t->min_h + 1, s);
        if (t->max_w > 0 && t->max_w < 16384) { *maxw = grown(t->max_w + 2, s); if (*maxw < a) *maxw = a; }
        if (t->max_h > 0 && t->max_h < 16384) { *maxh = TITLEBAR_H + grown(t->max_h + 1, s); if (*maxh < b) *maxh = b; }
    }
    rect_t room = shell_free();
    if (a > room.w) a = room.w;
    if (b > room.h) b = room.h;
    *minw = a; *minh = b;
}
void app_linux_draw(window_t *w) {
    wl_view_t v;
    if (!w->wl || !wl_top_view(w->wl, &v)) return;
    i32 x = w->rect.x + !w->fullscreen, y = w->rect.y + (w->fullscreen ? 0 : TITLEBAR_H);
    if (!w->fullscreen) { gfx_blend_premul(x, y, v.w, v.h, v.px, v.pw, v.ph, v.stride, v.opaque); return; }
    {                                                       /* a picture smaller than the screen sits in the middle */
        x += (w->rect.w - v.w) / 2;                         /* ... and so does one that is larger, while the window grows */
        y += (w->rect.h - v.h) / 2;
    }
    gfx_blend_premul(x, y, v.pw, v.ph, v.px, v.pw, v.ph, v.stride, v.opaque);
}
/* Where w's picture changed since this was last asked, in the window's own pixels
 * (from its corner; w 0: nowhere), and the picture's size. False: all of it may have. */
bool wl_win_news(const window_t *w, rect_t *r, i32 *vw, i32 *vh) {
    wl_view_t v; wl_rect_t n; bool all;
    *r = rect_make(0, 0, 0, 0);
    if (!w->wl || w->fullscreen || !wl_top_news(w->wl, &v, &n, &all) || all || v.pw <= 0 || v.ph <= 0) return false;
    *vw = v.w; *vh = v.h;
    if (!n.w) return true;
    const i64 s = wm_content_scale(w), dw = v.w * s >> 16, dh = v.h * s >> 16;
    const i32 m = (i32)(s >> 16) + 3;                        /* enlarged, a pixel reaches into its neighbours */
    *r = rect_make((i32)(s >> 16) + (i32)(n.x * dw / v.pw) - m, TITLEBAR_H + (i32)(n.y * dh / v.ph) - m, (i32)(n.w * dw / v.pw) + 2 * m + 2, (i32)(n.h * dh / v.ph) + 2 * m + 2);
    return true;
}
bool wl_win_direct(const window_t *w) {
    wl_view_t v; i32 want;
    if (!w->wl || !wl_top_view(w->wl, &v)) return true;
    want = (i32)(((i64)v.w * wm_content_scale(w) + 32768) >> 16);
    return kabs(want - v.pw) <= 1;
}

/* A close button asks the program, which may have something to say first. One
 * that does not answer any more is ended by the second click. */
static void put_out(wl_client_t *c) {
    con_t *k = (con_t *)wl_client_io(c);
    k->kick = true;
    if (k->session) linux_session_kill(k->session);
}
bool app_linux_close_query(window_t *w) {
    if (!w->wl) return true;
    u32 now = timer_ms();
    wl_client_t *c = w->wl->client;
    if (w->wl_close && wl_client_silent(c, now) > 3000) { put_out(c); return false; }     /* its windows go with it */
    wl_top_close(w->wl); wl_client_ping(c, now);
    w->wl_close = true; w->wl_close_at = now;
    return false;
}
void app_linux_close(window_t *w) {                          /* log-out, or the picture went before the window */
    if (!w->wl) return;
    w->wl->win = 0;
    wl_top_close(w->wl);
    w->wl = 0;
}

/* ── pointer ──────────────────────────────────────────────────────────────── */
#define CURSOR_MAX 72
static u32 s_hold, s_buttons;                               /* the window that keeps the pointer; buttons a program was told of */
static bool s_told, s_over;                                 /* this time round; last time */
static struct { u32 kind, own; i32 w, h, hx, hy; u32 px[CURSOR_MAX * CURSOR_MAX]; } s_cur;     /* 0 CareOS's, 1 hidden, 2 a picture */

static void deliver(window_t *w, i32 wx, i32 wy, mouse_t *m) {
    i32 x, y; u32 now = timer_ms();
    inside(w, wx, wy, &x, &y);
    s_told = true;
    wl_pointer_move(w->wl, x, y, now);
    const struct { bool on, went, came; u32 code; } b[3] = { { m->left, m->left_clicked, m->left_released, 0x110 },
        { m->right, m->right_clicked, m->right_released, 0x111 }, { m->middle, m->middle_clicked, m->middle_released, 0x112 } };
    for (u32 i = 0; i < 3; i++) {
        bool told = s_buttons >> i & 1;
        if (b[i].went && !told) {
            if (wl_popup_grab() && !wl_popup_hit(w->wl, x, y)) { wl_popup_dismiss(); wl_pointer_move(w->wl, x, y, now); }
            s_buttons |= 1u << i; s_hold = w->instance_id; told = true;
            wl_pointer_button(b[i].code, true, now);
        }
        if (told && !b[i].on) { s_buttons &= ~(1u << i); wl_pointer_button(b[i].code, false, now); }
    }
    if (!s_buttons) s_hold = 0;
    if (m->scroll_delta) wl_pointer_wheel(-m->scroll_delta, false, now);
    if (!w->wl) return;                                     /* cannot happen: programs are not read here */
    w->hover_edge = RESIZE_NONE;
}
static void world(const mouse_t *m, i32 *x, i32 *y) { *x = m->x; *y = m->y; canvas_to_world(x, y); }
bool wl_win_pointer_held(mouse_t *m) {
    window_t *w = s_hold ? wm_find_instance(s_hold) : 0;
    if (!w || !w->active || !w->wl) { s_hold = 0; return false; }
    i32 x, y; world(m, &x, &y);
    deliver(w, x, y, m);
    return true;
}
static bool menu_seen(const window_t *w) { return w && w->active && !w->minimized && wm_shown(w) && w->anim_kind == WM_ANIM_NONE; }
bool wl_win_pointer_popup(mouse_t *m) {
    for (u32 i = wl_popup_count(); i-- > 0;) {
        wl_rect_t r; wl_view_t v;
        window_t *w = win_of(wl_popup_get(i, &r, &v));
        if (!menu_seen(w) || !rect_contains(on_screen(w, r), m->x, m->y)) continue;
        i32 x, y; world(m, &x, &y);
        deliver(w, x, y, m);
        return true;
    }
    return false;
}
bool wl_win_mouse(window_t *w, mouse_t *m) {
    if (!w->wl || !menu_seen(w) || w->showing_snap_layouts) return false;
    if (!rect_contains(wm_client_rect(w), m->x, m->y)) return false;
    if (m->left_clicked || m->right_clicked || m->middle_clicked) wm_focus(w);
    deliver(w, m->x, m->y, m);
    return true;
}
static bool cursor_take(void) {                             /* true: it changed */
    wl_view_t v; i32 hx, hy; u32 own = 0, shape, kind = s_told ? wl_cursor(&v, &hx, &hy, &shape) : 0;
    if (kind == 2 && (v.w > CURSOR_MAX || v.h > CURSOR_MAX || hx < 0 || hy < 0 || hx >= v.w || hy >= v.h)) kind = 0;
    if (kind == 3) {
        static const u8 to[35] = { [4] = CURSOR_HAND, [9] = CURSOR_TEXT, [13] = CURSOR_MOVE, [18] = CURSOR_RESIZE_H, [19] = CURSOR_RESIZE_V, [20] = CURSOR_RESIZE_NESW, [21] = CURSOR_RESIZE_NWSE,
            [22] = CURSOR_RESIZE_V, [23] = CURSOR_RESIZE_NWSE, [24] = CURSOR_RESIZE_NESW, [25] = CURSOR_RESIZE_H, [26] = CURSOR_RESIZE_H, [27] = CURSOR_RESIZE_V,
            [28] = CURSOR_RESIZE_NESW, [29] = CURSOR_RESIZE_NWSE, [30] = CURSOR_RESIZE_H, [31] = CURSOR_RESIZE_V, [32] = CURSOR_MOVE };
        g_cursor_shape = (cursor_shape_t)(own = to[shape < 35 ? shape : 0]); kind = 0;
    }
    if (kind == s_cur.kind && own == s_cur.own) {
        if (kind != 2) return false;
        bool same = v.w == s_cur.w && v.h == s_cur.h && hx == s_cur.hx && hy == s_cur.hy;
        for (i32 y = 0; same && y < v.h; y++) for (i32 x = 0; x < v.w; x++) if (v.px[(u32)y * v.stride + (u32)x] != s_cur.px[y * v.w + x]) { same = false; break; }
        if (same) return false;
    }
    i32 x, y; bool shown = latecursor_pos(&x, &y);
    if (shown) { rect_t b = pointer_box(x, y); gui_damage(b.x, b.y, b.w, b.h); }
    latecursor_drop();                                      /* the compositor task leaves it alone until it is drawn again */
    s_cur.kind = kind; s_cur.own = own;
    if (kind == 2) {
        s_cur.w = v.w; s_cur.h = v.h; s_cur.hx = hx; s_cur.hy = hy;
        for (i32 r = 0; r < v.h; r++) kmemcpy(s_cur.px + r * v.w, v.px + (u32)r * v.stride, (size_t)v.w * 4);
    }
    if (shown) { rect_t b = pointer_box(x, y); gui_damage(b.x, b.y, b.w, b.h); }
    return true;
}
bool wl_win_pointer_done(mouse_t *m) {
    if (!s_up) return false;
    if (!s_told) {                                          /* it is over something else */
        u32 now = timer_ms();
        if (s_buttons) {                                    /* its window went while a button was down */
            for (u32 i = 0; i < 3; i++) if (s_buttons >> i & 1) wl_pointer_button(0x110 + i, false, now);
            s_buttons = 0;
        }
        if (s_over) wl_pointer_move(0, 0, 0, now);
        if ((m->left_clicked || m->right_clicked || m->middle_clicked) && wl_popup_grab()) wl_popup_dismiss();
    }
    bool changed = cursor_take();
    s_over = s_told; s_told = false;
    return changed;
}
bool wl_win_cursor_draw(i32 x, i32 y) {
    if (s_cur.kind == 2) gfx_blend_premul(x - s_cur.hx, y - s_cur.hy, s_cur.w, s_cur.h, s_cur.px, s_cur.w, s_cur.h, (u32)s_cur.w, false);
    return s_cur.kind != 0;
}
bool wl_win_cursor_box(i32 x, i32 y, rect_t *r) {
    if (s_cur.kind != 2) return false;
    *r = rect_make(x - s_cur.hx, y - s_cur.hy, s_cur.w, s_cur.h);
    return true;
}
/* A program goes on with the drag that is under way: moving or resizing its window is CareOS's. */
static void asked(wl_top_t *t, u32 ch) {
    window_t *w = win_of(t);
    if (ch & (WL_CH_MOVE | WL_CH_RESIZE)) {
        i32 x, y; mouse_t at; kmemset(&at, 0, sizeof at);
        mouse_peek(&at.x, &at.y); world(&at, &x, &y);
        s_hold = 0; s_buttons = 0;
        if (w->fullscreen || w->maximized) return;
        w->drag_ox = x - (ch & WL_CH_MOVE ? w->rect.x : 0); w->drag_oy = y - (ch & WL_CH_MOVE ? w->rect.y : 0);
        if (ch & WL_CH_MOVE) { w->dragging = true; return; }
        static const u8 edge[11] = { [1] = RESIZE_TOP, [2] = RESIZE_BOTTOM, [4] = RESIZE_LEFT, [8] = RESIZE_RIGHT, [5] = RESIZE_TL, [6] = RESIZE_BL, [9] = RESIZE_TR, [10] = RESIZE_BR };
        if (t->edges > 10 || !edge[t->edges]) return;
        w->resizing = true; w->snap = 0; w->resize_edge = edge[t->edges]; w->restore_rect = w->rect; w->resize_s0 = cscale_get(w->cscale);
        return;
    }
    if ((ch & WL_CH_FULL) && !w->fullscreen) wm_set_fullscreen(w, true);
    if ((ch & WL_CH_UNFULL) && w->fullscreen) wm_set_fullscreen(w, false);
    if ((ch & WL_CH_MAX) && !w->maximized) wm_maximize(w);
    if ((ch & WL_CH_UNMAX) && w->maximized && !w->fullscreen) wm_maximize(w);
    if ((ch & WL_CH_MIN) && !w->minimized) wm_minimize(w);
    gui_damage_full(); s_redraw = true;
}

/* ── dragging from CareOS into a program (gui/dnd.c) ──────────────────────── */
static bool s_dragging;
void wl_win_drag_begin(const dnd_payload_t *p) {
    s_dragging = s_up && p->data && (p->type == DND_FILE || p->type == DND_TEXT || p->type == DND_URL);
    if (!s_dragging) return;
    if (p->type != DND_FILE) { wl_drag_begin(false, p->data, p->len); return; }
    const char *all = p->more ? p->more : p->data; u32 cap = (u32)kstrlen(all) * 3 + 32 * 64, n = 0;
    char *u = (char *)kmalloc(cap), full[FS_PATH_MAX + 8];
    for (const char *q = all; u && *q;) {
        u32 k = 0; while (q[k] && q[k] != '\n') k++;
        if (k && k < FS_PATH_MAX) { kstrcpy(full, "/careos"); kmemcpy(full + 7, q, k); u32 l = po_uri(full, k + 7, u + n, cap - n - 2); if (l) { n += l; u[n++] = '\r'; u[n++] = '\n'; } }
        q += k; if (*q) q++;
    }
    if (u) { wl_drag_begin(true, u, n); kfree(u); } else s_dragging = false;
}
bool wl_win_drag(window_t *w, i32 wx, i32 wy) {
    if (!s_dragging) return false;
    i32 x = 0, y = 0;
    bool in = w && w->app == APP_LINUX && w->wl && menu_seen(w) && rect_contains(wm_client_rect(w), wx, wy);
    if (in) inside(w, wx, wy, &x, &y);
    wl_drag_move(in ? w->wl : 0, x, y, timer_ms());
    return in && wl_drag_wanted();
}
static u32 s_let_go;
void wl_win_drag_end(bool drop) { if (s_dragging) wl_drag_end(drop); s_dragging = false; s_let_go = timer_ms(); }

/* ── keyboard ─────────────────────────────────────────────────────────────── */
void wl_win_key(window_t *w) {
    (void)w;
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    keyraw_offer();
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}
void wl_win_keys(bool to_programs) {
    static u32 s_held;                                      /* the modifier keys that are down: bits of MODS */
    static const struct { u8 code, mod; } MODS[] = { { 42, 1 }, { 54, 1 }, { 29, 4 }, { 97, 4 }, { 56, 8 }, { 100, 8 } };
    u32 layout = keyboard_get_layout();
    window_t *w = to_programs ? wm_focused() : 0;
    if (s_up) { wl_set_keymap(layout); wl_kbd_focus(w && w->app == APP_LINUX && !w->minimized && w->anim_kind != WM_ANIM_CLOSE ? w->wl : 0); }
    for (;;) {
        key_raw_t k; bool mine, lost;
        u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
        bool any = keyraw_take(&k, &mine, &lost);
        if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
        if (!any) break;
        u32 code = keyraw_evdev(k.code);
        if (lost) s_held = 0;
        for (u32 i = 0; i < 6; i++) if (code == MODS[i].code) s_held = k.down ? s_held | 1u << i : s_held & ~(1u << i);
        if (!s_up || !code || code == 125 || code == 126) continue;            /* the Care key is the desktop's */
        if (!k.repeat && (mine || !k.down)) wl_key(code, k.down, timer_ms());
        u32 mods = 0;
        for (u32 i = 0; i < 6; i++) if (s_held >> i & 1) mods |= i == 5 && (layout == 1 || layout == 2) ? 128u : MODS[i].mod;
        wl_mods(mods, 16u | (keyboard_caps_on() ? 2u : 0));   /* the number pad types numbers in CareOS */
    }
}

/* ── clipboard ────────────────────────────────────────────────────────────── */
#define GIVES 8
#define PATIENCE 10000u
static lx_fd_t s_take; static bool s_taking; static u8 *s_got; static u32 s_ngot, s_take_ms, s_clip_seen;
static struct { lx_fd_t *fd; char *s; u32 n, at, ms; } s_give[GIVES];
static void take_end(void) { if (s_taking) lx_obj_release(&s_take); s_taking = false; }
static void *o_clip_take(void) {
    lx_fd_t w;
    take_end();
    if (!s_got && !(s_got = (u8 *)kmalloc(CLIP_TEXT_MAX))) return 0;
    if (!lxk_pipe(&s_take, &w)) return 0;
    s_taking = true; s_ngot = 0; s_take_ms = timer_ms();
    return box(w);
}
static void give_end(u32 i) { o_fd_drop(s_give[i].fd); if (s_give[i].s) kfree(s_give[i].s); s_give[i].fd = 0; s_give[i].s = 0; }
static void o_fd_say(void *fd, const char *t, u32 n) {
    u32 i = 0;
    while (i < GIVES && s_give[i].fd) i++;
    char *copy = t && n && i < GIVES ? (char *)kmalloc(n) : 0;     /* it may change while the program reads */
    if (!copy) { o_fd_drop(fd); return; }
    kmemcpy(copy, t, n);
    s_give[i].fd = (lx_fd_t *)fd; s_give[i].s = copy; s_give[i].n = n; s_give[i].at = 0; s_give[i].ms = timer_ms();
}
static void o_clip_give(void *fd) { u32 n = 0; const char *t = clip_kind() == CLIP_TEXT ? clip_text(&n) : 0; o_fd_say(fd, t, n); }
static void clip_pump(u32 now) {
    for (int k = 0; s_taking && k < 8; k++) {
        u8 b[4096]; i64 r = lxk_pipe_read(&s_take, b, sizeof b);
        if (r == -LX_EAGAIN) { if (now - s_take_ms > PATIENCE) take_end(); break; }
        if (r > 0) { u32 n = CLIP_TEXT_MAX - s_ngot < (u32)r ? CLIP_TEXT_MAX - s_ngot : (u32)r; kmemcpy(s_got + s_ngot, b, n); s_ngot += n; s_take_ms = now; continue; }
        take_end();
        if (r) break;
        if (s_ngot == CLIP_TEXT_MAX) while (s_ngot && (s_got[s_ngot - 1] & 0x80)) s_ngot--;      /* cut: not within a character */
        clip_set_source(APP_LINUX);
        if (s_ngot) clip_set_text((const char *)s_got, s_ngot, false);
        clip_set_source(APP_NONE);
        s_clip_seen = clip_serial();                        /* the program has it already */
    }
    if (clip_serial() != s_clip_seen) { s_clip_seen = clip_serial(); wl_clip_changed(clip_kind() == CLIP_TEXT); }
    for (u32 i = 0; i < GIVES; i++) {
        if (!s_give[i].fd) continue;
        i64 r = lxk_pipe_write(s_give[i].fd, (const u8 *)s_give[i].s + s_give[i].at, s_give[i].n - s_give[i].at);
        if (r > 0) { s_give[i].at += (u32)r; s_give[i].ms = now; }
        if ((r < 0 && r != -LX_EAGAIN) || s_give[i].at == s_give[i].n || now - s_give[i].ms > PATIENCE) give_end(i);
    }
}

/* ── the desktop's loop ───────────────────────────────────────────────────── */
static const wl_ops_t OPS = { o_send, o_fd_drop, o_fd_size, o_fd_read, o_fd_text, o_clip_take, o_clip_give, o_top_new, o_top_gone, o_top_changed, o_bounds, o_popups, o_late, o_fd_say };
static rect_t s_menus[32]; static u32 s_nmenus;             /* where menus were drawn */

static void menus_moved(void) {                             /* what they covered, and what they cover now */
    for (u32 i = 0; i < s_nmenus; i++) gui_damage(s_menus[i].x, s_menus[i].y, s_menus[i].w, s_menus[i].h);
    s_nmenus = 0;
    for (u32 i = 0; i < wl_popup_count() && s_nmenus < 32; i++) {
        wl_rect_t r; wl_view_t v; window_t *w = win_of(wl_popup_get(i, &r, &v));
        if (!menu_seen(w)) continue;
        rect_t s = s_menus[s_nmenus++] = on_screen(w, r);
        gui_damage(s.x, s.y, s.w, s.h);
    }
}
bool wl_win_pump(void) {
    if (!s_up) return false;
    u32 now = timer_ms();
    if (s_ow != (i32)SCREEN_W || s_oh != (i32)SCREEN_H) { s_ow = (i32)SCREEN_W; s_oh = (i32)SCREEN_H; wl_output_size(s_ow, s_oh); }
    let_in();
    if (wl_drag_landing() && now - s_let_go > 3000) wl_drag_end(false);
    for (u32 n = 0; n < CONS && timer_ms() - now < PUMP_MS; n++) {
        con_t *k = &s_con[s_turn++ % CONS];
        if (!k->s) continue;
        con_read(k);
        if (wl_client_dead(k->c)) wl_client_flush(k->c);    /* why it is thrown out */
        if (k->kick || wl_client_dead(k->c)) con_end(k);
    }
    clip_pump(now);
    for (int i = 0; i < MAX_WINDOWS; i++) { window_t *w = wm_get_window(i); if (w->active && w->app == APP_LINUX && w->wl) settle(w, now); }
    bool r = s_redraw; s_redraw = false;
    if (r) menus_moved();
    return r;
}
/* On the canvas the other Flows' windows are there too, only out of view: they wait. */
static bool in_view(const window_t *w) {
    if (w->minimized || !wm_shown(w)) return false;
    rect_t r = canvas_rect(w->rect);
    return overview_visible() || (r.x < (i32)SCREEN_W && r.y < (i32)SCREEN_H && r.x + r.w > 0 && r.y + r.h > 0);
}
void wl_win_frame(void) {
    if (!s_up) return;
    u32 now = timer_ms();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->active && w->app == APP_LINUX && w->wl && in_view(w)) wl_top_frame(w->wl, now);
    }
}
void wl_win_flush(void) { for (u32 i = 0; i < CONS; i++) if (s_con[i].s) wl_client_flush(s_con[i].c); }
void wl_win_popups_draw(void) {
    for (u32 i = 0; i < wl_popup_count(); i++) {
        wl_rect_t r; wl_view_t v; window_t *w = win_of(wl_popup_get(i, &r, &v));
        if (!menu_seen(w)) continue;
        rect_t s = on_screen(w, r);
        if (kabs(s.w - v.pw) <= 1 && kabs(s.h - v.ph) <= 1) { s.w = v.pw; s.h = v.ph; }      /* drawn for this place */
        gfx_blend_premul(s.x, s.y, s.w, s.h, v.px, v.pw, v.ph, v.stride, v.opaque);
    }
}
void wl_win_pause(void) { s_cur.kind = 0; if (s_up) { wl_kbd_focus(0); wl_popup_dismiss(); wl_win_flush(); } }
void wl_win_session_end(void) {
    s_cur.kind = 0;
    webopen_session_end();
    wl_portal_stop();
    linux_kill_all();
    for (u32 i = 0; i < CONS; i++) if (s_con[i].s) con_end(&s_con[i]);
    if (s_listen) { lxk_unlisten(s_listen, s_path); s_listen = 0; }
    take_end();
    for (u32 i = 0; i < GIVES; i++) if (s_give[i].fd) give_end(i);
    s_hold = s_buttons = s_nmenus = 0;
}
/* The session's message bus (D-Bus): how a second Firefox finds the first. One
 * per login, before the first program; without it programs run all the same. */
static char s_bus_env[64] = "DBUS_SESSION_BUS_ADDRESS="; static u32 s_bus;
static bool there(const char *path) {
    static char canon[LX_PATH_MAX], last[LX_NAME_MAX + 1];
    lx_node_t *n = 0;
    if (lx_walk(0, "/", path, 0, &n, canon, last)) return false;
    lx_node_put(n);
    return true;
}
static void bus_start(u32 uid) {
    if (s_bus && linux_session_alive(s_bus)) return;
    char path[40], addr[64]; ksprintf(path, "/run/user/%u/bus", uid); ksprintf(addr, "--address=unix:path=%s", path);
    ksprintf(s_bus_env, "DBUS_SESSION_BUS_ADDRESS=unix:path=%s", path);
    lx_vfs_unlink_path(path);                             /* one that ended leaves its name */
    char *av[] = { "/usr/bin/dbus-daemon", "--session", addr, "--nofork", "--nopidfile", 0 };
    s_bus = 0;
    if (linux_start(av[0], 5, av, 0, &s_bus)) return;
    for (u32 t0 = timer_ms(); timer_ms() - t0 < 1000 && !there(path) && linux_session_alive(s_bus);) task_sleep_until(timer_ms() + 5);
    wl_portal_start(path, uid);
}
const char *const *wl_win_env(void) {
    static const char *const ENV[] = { "WAYLAND_DISPLAY=wayland-0", "XDG_SESSION_TYPE=wayland", "GDK_BACKEND=wayland", "QT_QPA_PLATFORM=wayland",
                                       "NO_AT_BRIDGE=1", s_bus_env,
                                       "GTK_USE_PORTAL=1",                      /* "choose a file" is CareOS's: wl_portal.c */
                                       /* Firefox: no Linux sandbox (it needs namespaces and seccomp), no crash reporter */
                                       "ELECTRON_DISABLE_SANDBOX=1", "ELECTRON_OZONE_PLATFORM_HINT=wayland", "MOZ_ENABLE_WAYLAND=1", "MOZ_CRASHREPORTER_DISABLE=1", "MOZ_DISABLE_CONTENT_SANDBOX=1", "MOZ_DISABLE_GMP_SANDBOX=1",
                                       "MOZ_DISABLE_RDD_SANDBOX=1", "MOZ_DISABLE_SOCKET_PROCESS_SANDBOX=1", "MOZ_DISABLE_UTILITY_SANDBOX=1", 0 };
    u32 uid = user_current_uid();
    const user_t *u = user_get_by_uid(uid);
    u32 gid = u ? u->gid : uid;
    if (!s_up) { s_ow = (i32)SCREEN_W; s_oh = (i32)SCREEN_H; wl_init(&OPS, s_ow, s_oh); s_up = true; s_clip_seen = clip_serial() - 1; }
    if (s_listen && s_uid != uid) { lxk_unlisten(s_listen, s_path); s_listen = 0; }
    if (!s_listen) {
        char dir[32]; ksprintf(dir, "/run/user/%u", uid); ksprintf(s_path, "%s/wayland-0", dir);
        lx_vfs_mkdir_owned("/run/user", 0755, 0, 0); lx_vfs_mkdir_owned(dir, 0700, uid, gid);
        s_listen = lxk_listen(s_path, uid, gid); s_uid = uid;
        if (!s_listen) serial_write("[wl] no socket for Linux windows\n");
    }
    bus_start(uid);
    return s_listen ? ENV : 0;
}
