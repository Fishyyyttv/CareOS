/* CareOS gui/wl/wl_seat.c -- pointer, keyboard, cursor and clipboard. */
#include "wl_int.h"

typedef struct wl_in { wl_obj_t h; struct wl_in *next; } wl_in_t;          /* a wl_pointer, wl_keyboard or wl_data_device */
typedef struct wl_src { wl_obj_t h; u32 n; char mime[16][64]; } wl_src_t;
typedef struct wl_offer { wl_obj_t h; struct wl_offer *next; wl_src_t *src; u32 drag; } wl_offer_t;    /* drag: of which one; 0: the clipboard's */
static wl_in_t *s_ptrs, *s_kbds, *s_dds;
static wl_offer_t *s_offers;

/* pointer */
static wl_surf_t *s_pf;                       /* the surface that has it */
static wl_tl_t *s_pt; static i32 s_x, s_y;    /* the window it is over, or that keeps it during a drag */
static i32 s_lx, s_ly;                        /* last told, in s_pf */
static u32 s_down, s_sent, s_enter, s_ms;     /* buttons down; those s_pf was told of */
static struct { u8 kind; wl_surf_t *s; i32 hx, hy; u32 shape; } s_cur;
/* keyboard */
static wl_surf_t *s_kf; static wl_tl_t *s_kt;
static u8 s_keys[32]; static u32 s_held, s_locked, s_layout;
/* clipboard */
static wl_src_t *s_src; static bool s_text;

static void link(wl_in_t **l, wl_in_t *o) { o->next = *l; *l = o; }
static void unlink(wl_in_t **l, wl_in_t *o) { for (; *l; l = &(*l)->next) if (*l == o) { *l = o->next; return; } }
#define EACH(p, list, cl) for (wl_in_t *p = (list); p; p = p->next) if (p->h.c == (cl))
static u32 fx(i32 v) { return (u32)v << 8; }

/* ── pointer ──────────────────────────────────────────────────────────────── */
static void frame(wl_in_t *p) { if (p->h.ver >= 5) wl_ev(&p->h, EV_wl_pointer_frame, ""); }
static void pointer_focus(wl_surf_t *s, i32 x, i32 y) {
    wl_client_t *was = s_pf ? s_pf->h.c : 0;
    if (s_pf) { wl_serial++; EACH(p, s_ptrs, was) { wl_ev(&p->h, EV_wl_pointer_leave, "uu", wl_serial, s_pf->h.id); frame(p); } }
    if (!s || s->h.c != was) kmemset(&s_cur, 0, sizeof s_cur);
    s_pf = s; s_lx = x; s_ly = y; s_sent = 0;
    if (!s) return;
    s_enter = ++wl_serial;
    EACH(p, s_ptrs, s->h.c) { wl_ev(&p->h, EV_wl_pointer_enter, "uuuu", s_enter, s->h.id, fx(x), fx(y)); frame(p); }
}
static void motion(i32 x, i32 y, u32 ms) {
    if (x == s_lx && y == s_ly) return;
    s_lx = x; s_ly = y;
    EACH(p, s_ptrs, s_pf->h.c) { wl_ev(&p->h, EV_wl_pointer_motion, "uuu", ms, fx(x), fx(y)); frame(p); }
}
void wl_pointer_move(wl_top_t *tp, i32 x, i32 y, u32 ms) {
    s_ms = ms;
    if (x < -(1 << 20) || x > 1 << 20 || y < -(1 << 20) || y > 1 << 20) tp = 0;
    wl_tl_t *t = tp ? TL_OF(tp) : 0;
    if (s_down && s_pf) {                                     /* a drag stays with what it began on */
        if (!t || t != s_pt) return;
        s_x = x; s_y = y;
        i32 sx, sy, ox = 0, oy = 0; wl_view_t v;
        wl_surf_t *r = wl_surf_root(s_pf, &sx, &sy);
        if (!r->xs || !wl_xs_top(r->xs, &ox, &oy) || !wl_xs_view(r->xs, &v)) return;
        i32 gx = r->xs->geo_set ? r->xs->geo.x : 0, gy = r->xs->geo_set ? r->xs->geo.y : 0;
        motion(x - ox - sx + (gx > 0 ? gx : 0), y - oy - sy + (gy > 0 ? gy : 0), ms);
        return;
    }
    s_pt = t; s_x = x; s_y = y;
    i32 lx = 0, ly = 0;
    wl_client_t *g = wl_grab_client();
    wl_surf_t *s = t && (!g || g == t->h.c) ? wl_xdg_hit(t, x, y, &lx, &ly) : 0;
    if (s != s_pf) pointer_focus(s, lx, ly);
    else if (s) motion(lx, ly, ms);
}
void wl_pointer_button(u32 btn, bool down, u32 ms) {
    if (btn < 0x110 || btn > 0x117) return;
    u32 bit = 1u << (btn - 0x110);
    if (!down == !(s_down & bit)) return;
    s_down ^= bit;
    if (s_pf && (down || (s_sent & bit))) {
        if (down) s_sent |= bit; else s_sent &= ~bit;
        wl_serial++;
        EACH(p, s_ptrs, s_pf->h.c) { wl_ev(&p->h, EV_wl_pointer_button, "uuuu", wl_serial, ms, btn, (u32)down); frame(p); }
    }
    if (!s_down) wl_pointer_move(s_pt ? &s_pt->t : 0, s_x, s_y, ms);      /* a drag is over: where is it now? */
}
void wl_pointer_wheel(i32 n, bool side, u32 ms) {
    if (!s_pf || !n) return;
    EACH(p, s_ptrs, s_pf->h.c) {
        if (p->h.ver >= 5) wl_ev(&p->h, EV_wl_pointer_axis_source, "u", 0u);
        if (p->h.ver >= 8) wl_ev(&p->h, EV_wl_pointer_axis_value120, "uu", (u32)side, (u32)(n * 120));
        else if (p->h.ver >= 5) wl_ev(&p->h, EV_wl_pointer_axis_discrete, "uu", (u32)side, (u32)n);
        wl_ev(&p->h, EV_wl_pointer_axis, "uuu", ms, (u32)side, (u32)(n * 10 * 256));
        frame(p);
    }
}
bool wl_seat_drags(wl_client_t *c) { return s_pf && s_pf->h.c == c && s_sent; }
void wl_seat_drag_taken(void) { pointer_focus(0, 0, 0); s_pt = 0; s_down = 0; }      /* nobody tells of its release */
u32 wl_cursor(wl_view_t *v, i32 *hx, i32 *hy, u32 *shape) {
    kmemset(v, 0, sizeof *v); *hx = s_cur.hx; *hy = s_cur.hy; *shape = s_cur.shape;
    if (s_cur.kind != 2) return s_cur.kind;
    wl_surf_t *s = s_cur.s;
    if (!s || !s->px) return 1;
    *v = (wl_view_t){ s->px, (u32)s->pw, s->pw, s->ph, false, s->pw, s->ph };
    return 2;
}
void wl_cursor_frame(wl_client_t *c, u32 ms) { if (s_cur.kind == 2 && s_cur.s && s_cur.s->h.c == c) wl_surf_frame(s_cur.s, ms); }
static bool may_set_cursor(wl_client_t *c, u32 serial) { return s_pf && s_pf->h.c == c && (i32)(serial - s_enter) >= 0; }

/* ── keyboard ─────────────────────────────────────────────────────────────── */
static void send_mods(void) {
    if (!s_kf) return;
    wl_serial++;
    EACH(k, s_kbds, s_kf->h.c) wl_ev(&k->h, EV_wl_keyboard_modifiers, "uuuuu", wl_serial, s_held, 0u, s_locked, 0u);
}
static void send_selection(wl_client_t *c);
static void keyboard_focus(wl_surf_t *s) {
    if (s == s_kf) return;
    wl_client_t *was = s_kf ? s_kf->h.c : 0;
    if (s_kf) { wl_serial++; EACH(k, s_kbds, was) wl_ev(&k->h, EV_wl_keyboard_leave, "uu", wl_serial, s_kf->h.id); }
    kmemset(s_keys, 0, sizeof s_keys);                        /* whoever has it next saw no press of theirs */
    s_kf = s;
    if (!s) return;
    if (s->h.c != was) send_selection(s->h.c);
    wl_serial++;
    EACH(k, s_kbds, s->h.c) wl_ev(&k->h, EV_wl_keyboard_enter, "uua", wl_serial, s->h.id, &wl_serial, 0u);
    send_mods();
}
static void keyboard_target(void) {
    wl_surf_t *m = s_kt ? wl_pop_focus(s_kt) : 0;
    keyboard_focus(m ? m : s_kt && s_kt->xs && s_kt->mapped ? s_kt->xs->s : 0);
}
void wl_kbd_focus(wl_top_t *t) { s_kt = t ? TL_OF(t) : 0; keyboard_target(); }
void wl_key(u32 code, bool down, u32 ms) {
    if (!s_kf || code >= 256 || !(s_keys[code / 8] >> (code % 8) & 1) == !down) return;
    s_keys[code / 8] ^= (u8)(1u << (code % 8));
    wl_serial++;
    EACH(k, s_kbds, s_kf->h.c) wl_ev(&k->h, EV_wl_keyboard_key, "uuuu", wl_serial, ms, code, (u32)down);
}
void wl_mods(u32 held, u32 locked) {
    if (held == s_held && locked == s_locked) return;
    s_held = held; s_locked = locked;
    send_mods();
}
static void send_keymap(wl_in_t *k) {
    u32 n; const char *t = wl_keymap_text(s_layout, &n);
    void *fd = wl_ops->fd_text(t, n);
    if (fd) wl_ev(&k->h, EV_wl_keyboard_keymap, "uhu", 1u, fd, n);
}
void wl_set_keymap(u32 layout) {
    if (layout == s_layout) return;
    s_layout = layout;
    for (wl_in_t *k = s_kbds; k; k = k->next) send_keymap(k);
    send_mods();
}

/* ── clipboard ────────────────────────────────────────────────────────────── */
static const char *const TEXT[] = { "text/plain;charset=utf-8", "text/plain", "UTF8_STRING" };
static bool same(const char *a, const char *b) { u32 n = (u32)kstrlen(a); return kstrlen(b) == n && !kstrncmp(a, b, n); }
static const char *text_type(const char *m) { for (u32 i = 0; i < 3; i++) if (same(m, TEXT[i])) return TEXT[i]; return 0; }
static void send_selection(wl_client_t *c) {
    EACH(d, s_dds, c) {
        if (!s_src && !s_text) { wl_ev(&d->h, EV_wl_data_device_selection, "u", 0u); continue; }
        wl_offer_t *o = (wl_offer_t *)wl_make(c, 0, WLI_wl_data_offer, d->h.ver, sizeof *o);
        if (!o) return;
        o->src = s_src; o->next = s_offers; s_offers = o;
        wl_ev(&d->h, EV_wl_data_device_data_offer, "u", o->h.id);
        if (s_src) for (u32 i = 0; i < s_src->n; i++) wl_ev(&o->h, EV_wl_data_offer_offer, "s", s_src->mime[i]);
        else for (u32 i = 0; i < 3; i++) wl_ev(&o->h, EV_wl_data_offer_offer, "s", TEXT[i]);
        wl_ev(&d->h, EV_wl_data_device_selection, "u", o->h.id);
    }
}
static void src_forget(wl_src_t *s) { for (wl_offer_t *o = s_offers; o; o = o->next) if (o->src == s) o->src = 0; if (s_src == s) s_src = 0; }
void wl_clip_changed(bool has) {
    if (s_src) { wl_src_t *s = s_src; wl_ev(&s->h, EV_wl_data_source_cancelled, ""); src_forget(s); }
    s_text = has;
    if (s_kf) send_selection(s_kf->h.c);
}

/* ── dragging in ──────────────────────────────────────────────────────────── */
static struct { char *s; u32 n, id; bool files, on, accepted, landing; u32 action, ver; wl_surf_t *over; } s_drag;   /* s stays after the drop, until the program read it */
static const char *const FILES[] = { "text/uri-list" };
void wl_drag_begin(bool files, const char *s, u32 n) {
    wl_drag_end(false);
    if (s_drag.s) kfree(s_drag.s);
    s_drag.s = (char *)kmalloc(n + 1); s_drag.n = n; s_drag.files = files;
    if (!++s_drag.id) s_drag.id = 1;
    if (!s_drag.s) return;
    kmemcpy(s_drag.s, s, n); s_drag.s[n] = 0;
    s_drag.on = true; s_drag.landing = false;
}
static bool drag_wanted(void) { return s_drag.on && s_drag.over && s_drag.accepted && (s_drag.ver < 3 || s_drag.action); }
bool wl_drag_wanted(void) { return drag_wanted(); }
static void drag_leave(void) {
    if (s_drag.over) EACH(d, s_dds, s_drag.over->h.c) wl_ev(&d->h, EV_wl_data_device_leave, "");
    s_drag.over = 0; s_drag.accepted = false; s_drag.action = 0;
}
void wl_drag_move(wl_top_t *top, i32 x, i32 y, u32 ms) {
    i32 lx = 0, ly = 0;
    if (!s_drag.on) return;
    wl_surf_t *s = top ? wl_xdg_hit(TL_OF(top), x, y, &lx, &ly) : 0;
    if (s == s_drag.over) { if (s) EACH(d, s_dds, s->h.c) wl_ev(&d->h, EV_wl_data_device_motion, "uuu", ms, fx(lx), fx(ly)); return; }
    drag_leave();
    if (!s) return;
    s_drag.over = s; wl_serial++;
    EACH(d, s_dds, s->h.c) {
        wl_offer_t *o = (wl_offer_t *)wl_make(d->h.c, 0, WLI_wl_data_offer, d->h.ver, sizeof *o);
        if (!o) return;
        o->drag = s_drag.id; o->next = s_offers; s_offers = o; s_drag.ver = d->h.ver;
        wl_ev(&d->h, EV_wl_data_device_data_offer, "u", o->h.id);
        for (u32 i = 0; i < (s_drag.files ? 1u : 3u); i++) wl_ev(&o->h, EV_wl_data_offer_offer, "s", s_drag.files ? FILES[i] : TEXT[i]);
        if (d->h.ver >= 3) wl_ev(&o->h, EV_wl_data_offer_source_actions, "u", 1u);     /* a copy, never a move */
        wl_ev(&d->h, EV_wl_data_device_enter, "uuuuu", wl_serial, s->h.id, fx(lx), fx(ly), o->h.id);
    }
}
/* Let go before the program has said whether it wants it: it may still say so
 * (Firefox asks the page first). The next drag, or CareOS after a while, calls it off. */
static void drag_land(void) {
    if (!s_drag.landing || !drag_wanted()) return;
    EACH(d, s_dds, s_drag.over->h.c) wl_ev(&d->h, EV_wl_data_device_drop, "");
    s_drag.over = 0; s_drag.accepted = s_drag.on = s_drag.landing = false; s_drag.action = 0;
}
bool wl_drag_landing(void) { return s_drag.landing; }
void wl_drag_end(bool drop) {
    if (!s_drag.on) return;
    s_drag.landing = drop && s_drag.over;
    drag_land();
    if (s_drag.landing) return;
    drag_leave();
    s_drag.on = false;
}
static void drag_offer_req(wl_offer_t *f, u32 op, wl_arg_t *a) {
    bool now = f->drag == s_drag.id;
    if (op == REQ_wl_data_offer_accept) { if (now && s_drag.on) { s_drag.accepted = a[1].s != 0; drag_land(); } }
    else if (op == REQ_wl_data_offer_set_actions) {
        if (!now || !s_drag.on) return;
        u32 want = a[0].u & 1;
        if (want != s_drag.action || !want) { s_drag.action = want; wl_ev(&f->h, EV_wl_data_offer_action, "u", want); }
        drag_land();
    } else if (op == REQ_wl_data_offer_receive) {
        if (now && s_drag.s && (s_drag.files ? same(a[0].s, FILES[0]) : text_type(a[0].s) != 0)) wl_ops->fd_say(a[1].fd, s_drag.s, s_drag.n);
        else wl_ops->fd_drop(a[1].fd);
    }
}
static void set_selection(wl_obj_t *dd, wl_src_t *s) {
    if (s && s->h.iface != WLI_wl_data_source) { wl_err(dd, 0, "not a source"); return; }
    if (!s_kf || s_kf->h.c != dd->c) { if (s) wl_ev(&s->h, EV_wl_data_source_cancelled, ""); return; }   /* only who has the keyboard */
    if (s == s_src) return;
    if (s_src) { wl_src_t *old = s_src; wl_ev(&old->h, EV_wl_data_source_cancelled, ""); src_forget(old); }
    s_src = s;
    if (!s) s_text = false;
    for (u32 i = 0; s && i < s->n; i++) {                     /* its text goes to CareOS's clipboard */
        const char *m = text_type(s->mime[i]);
        void *fd = m ? wl_ops->clip_take() : 0;
        if (!m) continue;
        if (fd) { wl_ev(&s->h, EV_wl_data_source_send, "sh", m, fd); s_text = true; }
        break;
    }
    send_selection(dd->c);
}

/* ── requests ─────────────────────────────────────────────────────────────── */
void wl_seat_bound(wl_obj_t *o) {
    wl_ev(o, EV_wl_seat_capabilities, "u", 3u);
    if (o->ver >= 2) wl_ev(o, EV_wl_seat_name, "s", "seat0");
}
void wl_seat_req(wl_obj_t *o, u32 op, wl_arg_t *a) {
    wl_client_t *c = o->c;
    switch (o->iface) {
    case WLI_wl_seat:
        if (op == REQ_wl_seat_get_pointer) {
            wl_in_t *p = (wl_in_t *)wl_make(c, a[0].u, WLI_wl_pointer, o->ver, sizeof *p);
            if (!p) break;
            link(&s_ptrs, p);
            if (s_pf && s_pf->h.c == c) { wl_ev(&p->h, EV_wl_pointer_enter, "uuuu", s_enter, s_pf->h.id, fx(s_lx), fx(s_ly)); frame(p); }
        } else if (op == REQ_wl_seat_get_keyboard) {
            wl_in_t *k = (wl_in_t *)wl_make(c, a[0].u, WLI_wl_keyboard, o->ver, sizeof *k);
            if (!k) break;
            link(&s_kbds, k); send_keymap(k);
            if (o->ver >= 4) wl_ev(&k->h, EV_wl_keyboard_repeat_info, "uu", 25u, 400u);
            if (s_kf && s_kf->h.c == c) { wl_ev(&k->h, EV_wl_keyboard_enter, "uua", ++wl_serial, s_kf->h.id, &wl_serial, 0u); send_mods(); }
        } else if (op == REQ_wl_seat_get_touch) wl_make(c, a[0].u, WLI_wl_touch, o->ver, sizeof(wl_obj_t));
        else wl_destroy(o);
        break;
    case WLI_wl_keyboard: case WLI_wl_touch: wl_destroy(o); break;
    case WLI_wl_pointer: {
        if (op == REQ_wl_pointer_release) { wl_destroy(o); break; }
        wl_surf_t *s = (wl_surf_t *)a[1].o;
        if (s && s->h.iface != WLI_wl_surface) { wl_err(o, 0, "not a surface"); break; }
        if (s && !wl_role(s, ROLE_CURSOR, o, 0)) break;
        if (!may_set_cursor(c, a[0].u)) break;
        s_cur.kind = s ? 2 : 1; s_cur.s = s; s_cur.hx = (i32)a[2].u; s_cur.hy = (i32)a[3].u;
        break;
    }
    case WLI_wp_cursor_shape_manager_v1:
        if (op == REQ_wp_cursor_shape_manager_v1_destroy) wl_destroy(o);
        else if (op == REQ_wp_cursor_shape_manager_v1_get_pointer && a[1].o->iface == WLI_wl_pointer) wl_make(c, a[0].u, WLI_wp_cursor_shape_device_v1, o->ver, sizeof(wl_obj_t));
        else wl_err(o, 0, "not a pointer");
        break;
    case WLI_wp_cursor_shape_device_v1:
        if (op == REQ_wp_cursor_shape_device_v1_destroy) { wl_destroy(o); break; }
        if (!a[1].u || a[1].u > 34) { wl_err(o, 1, "no such shape"); break; }
        if (may_set_cursor(c, a[0].u)) { s_cur.kind = 3; s_cur.s = 0; s_cur.hx = s_cur.hy = 0; s_cur.shape = a[1].u; }
        break;
    case WLI_wl_data_device_manager:
        if (op == REQ_wl_data_device_manager_create_data_source) { wl_make(c, a[0].u, WLI_wl_data_source, o->ver, sizeof(wl_src_t)); break; }
        if (a[1].o->iface != WLI_wl_seat) { wl_err(o, 0, "not a seat"); break; }
        { wl_in_t *d = (wl_in_t *)wl_make(c, a[0].u, WLI_wl_data_device, o->ver, sizeof *d);
          if (d) { link(&s_dds, d); if (s_kf && s_kf->h.c == c) send_selection(c); } }
        break;
    case WLI_wl_data_source: {
        wl_src_t *s = (wl_src_t *)o;
        if (op == REQ_wl_data_source_destroy) wl_destroy(o);
        else if (op == REQ_wl_data_source_offer && s->n < 16 && kstrlen(a[0].s) < 64) kmemcpy(s->mime[s->n++], a[0].s, kstrlen(a[0].s) + 1);
        break;
    }
    case WLI_wl_data_device:
        if (op == REQ_wl_data_device_release) wl_destroy(o);
        else if (op == REQ_wl_data_device_set_selection) set_selection(o, (wl_src_t *)a[0].o);
        else if (a[0].o && a[0].o->iface == WLI_wl_data_source) wl_ev(a[0].o, EV_wl_data_source_cancelled, "");   /* no dragging between programs yet */
        break;
    case WLI_wl_data_offer: {
        wl_offer_t *f = (wl_offer_t *)o;
        if (op == REQ_wl_data_offer_destroy) { wl_destroy(o); break; }
        if (f->drag) { drag_offer_req(f, op, a); break; }
        if (op != REQ_wl_data_offer_receive) break;
        if (f->src && !f->src->h.c->dead) wl_ev(&f->src->h, EV_wl_data_source_send, "sh", a[0].s, a[1].fd);
        else if (s_text && text_type(a[0].s)) wl_ops->clip_give(a[1].fd);
        else wl_ops->fd_drop(a[1].fd);
        break;
    }
    default: break;
    }
}
void wl_seat_end(wl_obj_t *o) {
    switch (o->iface) {
    case WLI_wl_pointer: unlink(&s_ptrs, (wl_in_t *)o); break;
    case WLI_wl_keyboard: unlink(&s_kbds, (wl_in_t *)o); break;
    case WLI_wl_data_device: unlink(&s_dds, (wl_in_t *)o); break;
    case WLI_wl_data_source: src_forget((wl_src_t *)o); break;
    case WLI_wl_data_offer: for (wl_offer_t **p = &s_offers; *p; p = &(*p)->next) if (*p == (wl_offer_t *)o) { *p = (*p)->next; break; } break;
    }
}
void wl_seat_forget(wl_surf_t *s) {
    if (s_pf == s) { s_pf = 0; s_sent = 0; kmemset(&s_cur, 0, sizeof s_cur); }
    if (s_cur.s == s) { s_cur.s = 0; if (s_cur.kind == 2) s_cur.kind = 1; }
    if (s_drag.over == s) { s_drag.over = 0; s_drag.accepted = false; s_drag.action = 0; if (s_drag.landing) s_drag.on = s_drag.landing = false; }
    if (s_kf == s) { s_kf = 0; kmemset(s_keys, 0, sizeof s_keys); }
}
void wl_seat_top_gone(wl_tl_t *t) {
    if (s_pt == t) { s_pt = 0; if (s_pf) pointer_focus(0, 0, 0); }
    if (s_kt == t) { s_kt = 0; keyboard_target(); }
}
void wl_seat_refocus(void) {
    keyboard_target();
    if (!s_down) wl_pointer_move(s_pt ? &s_pt->t : 0, s_x, s_y, s_ms);
}
