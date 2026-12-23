/* CareOS gui/wl/wl_xdg.c -- xdg-shell: windows, menus and where they go,
 * who draws the title bar (CareOS does). */
#include "wl_int.h"

wl_tl_t *wl_tops;
#define POPS_MAX 32
static wl_pop_t *s_pops[POPS_MAX]; static u32 s_npops;       /* shown, bottom first */
static u32 s_ms;                                             /* when a window was drawn last */
static i32 mini(i32 a, i32 b) { return a < b ? a : b; }
static i32 maxi(i32 a, i32 b) { return a > b ? a : b; }

/* ── pictures ─────────────────────────────────────────────────────────────── */
static wl_rect_t geometry(const wl_xs_t *x) {
    const wl_surf_t *s = x->s;
    wl_rect_t g = { 0, 0, s->w, s->h_ };
    if (!x->geo_set) return g;
    i64 x1 = (i64)x->geo.x + x->geo.w, y1 = (i64)x->geo.y + x->geo.h;
    wl_rect_t r = { maxi(x->geo.x, 0), maxi(x->geo.y, 0), 0, 0 };
    r.w = (i32)(x1 < s->w ? x1 : s->w) - r.x; r.h = (i32)(y1 < s->h_ ? y1 : s->h_) - r.y;
    return r.w > 0 && r.h > 0 ? r : g;
}
/* What changed in its surfaces since the last look, in the view's pixels. */
static wl_rect_t fresh_in(wl_xs_t *x, wl_rect_t g, u32 z) {
    wl_rect_t in = { 0, 0, 0, 0 };
    wl_surf_fresh(x->s, -g.x, -g.y, &in);
    if (in.w && z != WL_ONE) {                              /* in pixels, and rather more than less */
        i32 a = wl_at(in.x, z) - 2, b = wl_at(in.y, z) - 2;
        in = (wl_rect_t){ a, b, wl_at(in.x + in.w, z) + 2 - a, wl_at(in.y + in.h, z) + 2 - b };
    }
    return in;
}
static void news(wl_xs_t *x, wl_rect_t r) {
    wl_rect_t *n = &x->news;
    if (!r.w || !r.h) return;
    if (!n->w) { *n = r; return; }
    i32 x1 = maxi(n->x + n->w, r.x + r.w), y1 = maxi(n->y + n->h, r.y + r.h);
    n->x = mini(n->x, r.x); n->y = mini(n->y, r.y); n->w = x1 - n->x; n->h = y1 - n->y;
}
bool wl_xs_view(wl_xs_t *x, wl_view_t *v) {
    kmemset(v, 0, sizeof *v);
    if (!x || !x->s || !x->s->px) return false;
    wl_surf_t *s = x->s; wl_rect_t g = geometry(x);
    const wl_tl_t *tl = wl_xs_top(x, 0, 0);
    /* In the window's pixels once the program draws for them, else in its own: they are enlarged smoothly later. */
    const u32 z = tl && tl->scale > WL_ONE && wl_surf_dense(s) ? tl->scale : WL_ONE;
    v->w = g.w; v->h = g.h;
    const i32 gx = wl_at(g.x, z), gy = wl_at(g.y, z);
    v->pw = wl_at(g.w, z); v->ph = wl_at(g.h, z);
    if (s->nk <= 1 && (z == WL_ONE ? !s->scaled : !((s->sx | s->sy) & 255) && maxi(s->sw / 256 - wl_at(s->w, z), wl_at(s->w, z) - s->sw / 256) <= 1 && maxi(s->sh / 256 - wl_at(s->h_, z), wl_at(s->h_, z) - s->sh / 256) <= 1)) {
        i32 px = (s->sx >> 8) + gx, py = (s->sy >> 8) + gy;
        if (z != WL_ONE) { v->pw = mini(v->pw, s->pw - px); v->ph = mini(v->ph, s->ph - py); }      /* one less by rounding */
        if (px + v->pw <= s->pw && py + v->ph <= s->ph) { v->px = s->px + (u64)(u32)py * (u32)s->pw + (u32)px; v->stride = (u32)s->pw; v->opaque = !s->alpha;
            u64 laid = wl_surf_laid(s, -g.x, -g.y, z) | 1; wl_rect_t in = fresh_in(x, g, z);
            if (laid != x->dlaid) { x->dlaid = laid; x->news_all = true; } else news(x, in);
            x->laid = 0; x->dirty = true;                   /* comp has missed this */
            return true;
        }
    }
    if (x->dlaid) { x->dlaid = 0; x->news_all = true; }
    bool fresh = x->cw != v->pw || x->ch != v->ph || x->cz != z || !x->comp;
    if (fresh) {
        wl_pixels_free(x->h.c, x->comp, x->cw, x->ch); x->cw = x->ch = 0;
        if (!(x->comp = wl_pixels(x->h.c, v->pw, v->ph))) return false;
        x->cw = v->pw; x->ch = v->ph; x->cz = z; x->dirty = true;
    }
    if (x->dirty) {
        wl_rect_t all = { 0, 0, v->pw, v->ph }, in = fresh_in(x, g, z);
        u64 laid = wl_surf_laid(s, -g.x, -g.y, 1);
        if (fresh || laid != x->laid) { in = all; x->news_all = true; }             /* else only what changed */
        else news(x, in);
        i32 x0 = maxi(in.x, 0), x1 = mini(in.x + in.w, v->pw), y1 = mini(in.y + in.h, v->ph);
        for (i32 y = maxi(in.y, 0); y < y1 && x0 < x1; y++) kmemset(x->comp + (u64)(u32)y * (u32)v->pw + (u32)x0, 0, (size_t)(x1 - x0) * 4);
        if (in.w) wl_surf_draw(s, x->comp, v->pw, v->ph, -g.x, -g.y, &in, z);
        x->laid = laid; x->dirty = false;
    }
    v->px = x->comp; v->stride = (u32)x->cw; v->opaque = !s->alpha;
    return true;
}
bool wl_top_view(wl_top_t *t, wl_view_t *v) { return wl_xs_view(TL_OF(t)->xs, v); }
bool wl_top_news(wl_top_t *t, wl_view_t *v, wl_rect_t *r, bool *all) {
    wl_xs_t *x = TL_OF(t)->xs;
    if (!wl_xs_view(x, v)) { *all = true; if (x) x->news_all = true; return false; }
    *all = x->news_all; *r = x->news;
    x->news_all = false; x->news.w = 0;
    return true;
}
void wl_top_scale(wl_top_t *tp, u32 z) {
    wl_tl_t *t = TL_OF(tp);
    if (z < WL_ONE) z = WL_ONE;                              /* smaller: from its picture at 1, that is as sharp */
    if (!t->scale && z == WL_ONE) return;
    if (t->scale != z) { t->scale = z; if (t->xs) t->xs->dirty = true; wl_ops->top_changed(tp, WL_CH_PICTURE); }
    if (t->xs && t->xs->s) wl_surf_scale(t->xs->s, z);
    for (u32 i = 0; i < s_npops; i++) if (s_pops[i]->xs->s && wl_xs_top(s_pops[i]->xs, 0, 0) == t) wl_surf_scale(s_pops[i]->xs->s, z);
}

/* ── configure ────────────────────────────────────────────────────────────── */
static void xs_configure(wl_xs_t *x) { x->last = ++wl_serial; x->configured = true; wl_ev(&x->h, EV_xdg_surface_configure, "u", x->last); }
static void tl_configure(wl_tl_t *t) {
    u32 st[8], n = 0;
    if (t->cst & WL_ST_MAX) st[n++] = 1;
    if (t->cst & WL_ST_FULL) st[n++] = 2;
    if (t->cst & WL_ST_RESIZE) st[n++] = 3;
    if (t->cst & WL_ST_ACTIVE) st[n++] = 4;
    /* CareOS's frame is the only one: "tiled" on every side makes toolkits leave
     * out their own shadow and round corners. */
    if (t->h.ver >= 2) for (u32 k = 5; k <= 8; k++) st[n++] = k;
    wl_ev(&t->h, EV_xdg_toplevel_configure, "uua", (u32)t->cw, (u32)t->ch, st, n);
    xs_configure(t->xs);
}
void wl_top_configure(wl_top_t *tp, i32 w, i32 h, u32 states) {
    wl_tl_t *t = TL_OF(tp);
    if (!t->xs || !t->xs->configured || (!t->asked && t->cw == w && t->ch == h && t->cst == states)) return;
    t->cw = w; t->ch = h; t->cst = states; t->asked = t->settled = false;
    tl_configure(t);
}
bool wl_top_settled(wl_top_t *t) { return TL_OF(t)->settled; }
void wl_top_adopt(wl_top_t *t) { TL_OF(t)->cw = TL_OF(t)->vw; TL_OF(t)->ch = TL_OF(t)->vh; }
void wl_client_ping(wl_client_t *c, u32 ms) {
    if (c->dead || c->pinged) return;
    for (u32 i = 0; i < c->cap; i++) if (c->tab[i] && c->tab[i]->iface == WLI_xdg_wm_base) {
        c->ping = ++wl_serial; c->ping_ms = ms; c->pinged = true;
        wl_ev(c->tab[i], EV_xdg_wm_base_ping, "u", c->ping);
        return;
    }
}
u32 wl_client_silent(const wl_client_t *c, u32 ms) { return !c->pinged ? 0 : ms - c->ping_ms ? ms - c->ping_ms : 1; }
void wl_top_close(wl_top_t *t) { wl_ev(&TL_OF(t)->h, EV_xdg_toplevel_close, ""); }

/* ── menus ────────────────────────────────────────────────────────────────── */
wl_tl_t *wl_xs_top(wl_xs_t *x, i32 *ox, i32 *oy) {
    i64 dx = 0, dy = 0;
    while (x && x->pop) { dx += x->pop->r.x; dy += x->pop->r.y; x = x->pop->parent; }
    if (ox) *ox = (i32)dx;
    if (oy) *oy = (i32)dy;
    return x ? x->tl : 0;
}
static wl_rect_t place(const wl_pos_t *p, u32 anchor, u32 grav, i32 ox, i32 oy) {
#define LEFT(a)  ((a) == 3 || (a) == 5 || (a) == 6)
#define RIGHT(a) ((a) == 4 || (a) == 7 || (a) == 8)
#define UP(a)    ((a) == 1 || (a) == 5 || (a) == 7)
#define DOWN(a)  ((a) == 2 || (a) == 6 || (a) == 8)
    i32 x = p->ax + (LEFT(anchor) ? 0 : RIGHT(anchor) ? p->aw : p->aw / 2), y = p->ay + (UP(anchor) ? 0 : DOWN(anchor) ? p->ah : p->ah / 2);
    x -= LEFT(grav) ? p->w : RIGHT(grav) ? 0 : p->w / 2; y -= UP(grav) ? p->hgt : DOWN(grav) ? 0 : p->hgt / 2;
    return (wl_rect_t){ x + ox, y + oy, p->w, p->hgt };
}
static bool fits(i32 at, i32 len, i32 from, i32 room) { return at >= from && at + len <= from + room; }
static void pop_place(wl_pop_t *p) {
    static const u8 mx[9] = { 0, 1, 2, 4, 3, 7, 8, 5, 6 }, my[9] = { 0, 2, 1, 3, 4, 6, 5, 8, 7 };
    const wl_pos_t *q = &p->pos;
    i32 ox = 0, oy = 0; wl_tl_t *t = p->parent ? wl_xs_top(p->parent, &ox, &oy) : 0;
    wl_rect_t r = place(q, q->anchor, q->grav, q->ox, q->oy), b;
    p->r = r;
    if (!t || !t->mapped) return;
    wl_ops->bounds(&t->t, &b); b.x -= ox; b.y -= oy;
    if (!fits(r.x, r.w, b.x, b.w)) {
        if (q->adj & 4) { wl_rect_t f = place(q, mx[q->anchor], mx[q->grav], -q->ox, q->oy); if (fits(f.x, f.w, b.x, b.w)) r.x = f.x; }
        if ((q->adj & 1) && !fits(r.x, r.w, b.x, b.w)) r.x = maxi(b.x, mini(r.x, b.x + b.w - r.w));
        if ((q->adj & 16) && !fits(r.x, r.w, b.x, b.w)) { i32 e = mini(r.x + r.w, b.x + b.w), s = maxi(r.x, b.x); if (e > s) { r.x = s; r.w = e - s; } }
    }
    if (!fits(r.y, r.h, b.y, b.h)) {
        if (q->adj & 8) { wl_rect_t f = place(q, my[q->anchor], my[q->grav], q->ox, -q->oy); if (fits(f.y, f.h, b.y, b.h)) r.y = f.y; }
        if ((q->adj & 2) && !fits(r.y, r.h, b.y, b.h)) r.y = maxi(b.y, mini(r.y, b.y + b.h - r.h));
        if ((q->adj & 32) && !fits(r.y, r.h, b.y, b.h)) { i32 e = mini(r.y + r.h, b.y + b.h), s = maxi(r.y, b.y); if (e > s) { r.y = s; r.h = e - s; } }
    }
    p->r = r;
}
static void pop_configure(wl_pop_t *p) {
    const wl_tl_t *t = wl_xs_top(p->xs, 0, 0);
    pop_place(p);
    if (t && t->scale && p->xs->s) wl_surf_scale(p->xs->s, t->scale);      /* before it draws its first picture */
    wl_ev(&p->h, EV_xdg_popup_configure, "uuuu", (u32)p->r.x, (u32)p->r.y, (u32)p->r.w, (u32)p->r.h);
    xs_configure(p->xs);
}
static void pops_changed(void) { wl_seat_refocus(); wl_ops->popups_changed(); }
static void pop_hide(wl_pop_t *p) {
    if (!p->shown) return;
    p->shown = false;
    for (u32 i = 0; i < s_npops; i++) if (s_pops[i] == p) { for (; i + 1 < s_npops; i++) s_pops[i] = s_pops[i + 1]; s_npops--; break; }
    pops_changed();
}
/* p and what hangs from it end; the last one first. */
static void pop_done(wl_pop_t *p) {
    for (u32 i = s_npops; i-- > 0;) if (i < s_npops && s_pops[i] != p && s_pops[i]->parent == p->xs) { pop_done(s_pops[i]); i = s_npops; }
    if (!p->over) { p->over = true; wl_ev(&p->h, EV_xdg_popup_popup_done, ""); }
    pop_hide(p);
}
void wl_popup_dismiss(void) { for (u32 i = 0; i < s_npops; i++) if (s_pops[i]->grab) { pop_done(s_pops[i]); i = ~0u; } }
void wl_top_popups_done(wl_top_t *t) { for (u32 i = 0; i < s_npops; i++) if (wl_xs_top(s_pops[i]->xs, 0, 0) == TL_OF(t)) { pop_done(s_pops[i]); i = ~0u; } }
bool wl_popup_grab(void) { return wl_grab_client() != 0; }
wl_client_t *wl_grab_client(void) { for (u32 i = 0; i < s_npops; i++) if (s_pops[i]->grab) return s_pops[i]->h.c; return 0; }
wl_surf_t *wl_pop_focus(wl_tl_t *t) {
    for (u32 i = s_npops; i-- > 0;) if (s_pops[i]->grab && s_pops[i]->xs->s && wl_xs_top(s_pops[i]->xs, 0, 0) == t) return s_pops[i]->xs->s;
    return 0;
}
u32 wl_popup_count(void) { return s_npops; }
wl_top_t *wl_popup_get(u32 i, wl_rect_t *r, wl_view_t *v) {
    kmemset(r, 0, sizeof *r); kmemset(v, 0, sizeof *v);
    if (i >= s_npops) return 0;
    wl_tl_t *t = wl_xs_top(s_pops[i]->xs, &r->x, &r->y);
    if (!t || !wl_xs_view(s_pops[i]->xs, v)) return 0;
    r->w = v->w; r->h = v->h;
    return &t->t;
}

/* The surface of t, or of its menus, at x, y of its geometry. */
static wl_surf_t *pop_at(wl_tl_t *t, i32 x, i32 y, i32 *lx, i32 *ly) {
    for (u32 i = s_npops; i-- > 0;) {
        i32 ox, oy; wl_xs_t *q = s_pops[i]->xs;
        if (!q->s || wl_xs_top(q, &ox, &oy) != t) continue;
        wl_rect_t g = geometry(q);
        wl_surf_t *h = wl_surf_hit(q->s, x - ox + g.x, y - oy + g.y, lx, ly);
        if (h) return h;
    }
    return 0;
}
wl_surf_t *wl_xdg_hit(wl_tl_t *t, i32 x, i32 y, i32 *lx, i32 *ly) {
    wl_surf_t *h = pop_at(t, x, y, lx, ly);
    if (h || !t->mapped || !t->xs || !t->xs->s) return h;
    wl_rect_t g = geometry(t->xs);
    if (x < 0 || y < 0 || x >= g.w || y >= g.h) return 0;       /* its own shadow is not shown */
    return wl_surf_hit(t->xs->s, x + g.x, y + g.y, lx, ly);
}
bool wl_popup_hit(wl_top_t *t, i32 x, i32 y) { i32 a, b; return pop_at(TL_OF(t), x, y, &a, &b) != 0; }

void wl_top_frame(wl_top_t *tp, u32 ms) {
    wl_tl_t *t = TL_OF(tp);
    s_ms = ms;
    if (t->xs && t->xs->s) wl_surf_frame(t->xs->s, ms);
    for (u32 i = 0; i < s_npops; i++) if (s_pops[i]->xs->s && wl_xs_top(s_pops[i]->xs, 0, 0) == t) wl_surf_frame(s_pops[i]->xs->s, ms);
    wl_cursor_frame(t->h.c, ms);
}

/* ── commits ──────────────────────────────────────────────────────────────── */
void wl_xdg_unmap(wl_xs_t *x) {
    x->configured = x->acked = false;
    if (x->pop) pop_done(x->pop);
    wl_tl_t *t = x->tl;
    if (!t || !t->mapped) return;
    wl_top_popups_done(&t->t);
    t->mapped = false; t->cw = t->ch = 0; t->cst = 0; t->vw = t->vh = 0;
    wl_seat_top_gone(t);
    wl_ops->top_gone(&t->t);
}
static void tl_picture(wl_tl_t *t) {
    wl_rect_t g = geometry(t->xs);
    u32 ch = WL_CH_PICTURE;
    if (g.w != t->vw || g.h != t->vh) { t->vw = g.w; t->vh = g.h; ch |= WL_CH_SIZE; }
    wl_ops->top_changed(&t->t, ch);
}
void wl_xdg_dirty(wl_surf_t *root) {
    wl_xs_t *x = root->xs;
    if (!x) return;
    x->dirty = true;
    if (x->tl && x->tl->mapped) tl_picture(x->tl);
    else if (x->pop && x->pop->shown) wl_ops->popups_changed();
}
void wl_xdg_commit(wl_surf_t *s) {
    wl_xs_t *x = s->xs;
    if (!x || (!x->tl && !x->pop)) return;
    if (x->pgeo_set) { x->geo = x->pgeo; x->geo_set = true; x->pgeo_set = false; }
    x->dirty = true;
    wl_tl_t *t = x->tl;
    if (t && t->lim_set) {
        t->lim_set = false;
        t->t.min_w = t->lim[0]; t->t.min_h = t->lim[1]; t->t.max_w = t->lim[2]; t->t.max_h = t->lim[3];
        if (t->mapped) wl_ops->top_changed(&t->t, WL_CH_LIMITS);
    }
    if (!s->px) {
        if (t ? t->mapped : x->pop->shown) { wl_xdg_unmap(x); return; }
        if (x->configured) return;
        if (x->pop) { if (!x->pop->over) pop_configure(x->pop); return; }
        wl_rect_t b; wl_ops->bounds(&t->t, &b);
        if (t->want & WL_CH_MAX) { t->cw = b.w; t->ch = b.h; t->cst = WL_ST_MAX | WL_ST_ACTIVE; }        /* it goes on from there */
        if (t->h.ver >= 4) wl_ev(&t->h, EV_xdg_toplevel_configure_bounds, "uu", (u32)b.w, (u32)b.h);
        if (t->h.ver >= 5) { static const u32 can[] = { 2, 3, 4 }; wl_ev(&t->h, EV_xdg_toplevel_wm_capabilities, "a", can, 3u); }
        tl_configure(t);
        return;
    }
    if (!x->acked) { wl_err(&x->h, 3, "a picture before the first configure was answered"); return; }
    if (x->pop) {
        wl_pop_t *p = x->pop;
        if (p->over || p->shown) { if (p->shown) wl_ops->popups_changed(); return; }
        if (!wl_xs_top(x, 0, 0) || !wl_xs_top(x, 0, 0)->mapped || s_npops == POPS_MAX) { pop_done(p); return; }
        p->shown = true; s_pops[s_npops++] = p;
        pops_changed();
        return;
    }
    t->settled = x->ack == x->last;
    if (!t->mapped) {
        wl_rect_t g = geometry(x);
        if (g.w == 1 && g.h == 1) {                         /* a dot to hold the place (Firefox): the window comes with its picture */
            wl_surf_frame(s, s_ms);
            if (!t->cw) {                                   /* it waits to be told a size */
                wl_rect_t b; wl_ops->bounds(&t->t, &b);
                t->cw = maxi(mini(b.w, 1200), t->t.min_w); t->ch = maxi(mini(b.h, 800), t->t.min_h);
                tl_configure(t);
            }
            return;
        }
        t->mapped = true; t->vw = g.w; t->vh = g.h;
        wl_client_t *c = s->h.c;
        for (u32 i = 0; i < c->cap; i++) if (c->tab[i] && c->tab[i]->iface == WLI_wl_output) wl_ev(&s->h, EV_wl_surface_enter, "u", i);
        wl_ops->top_new(&t->t);
        if (t->want) { u32 w = t->want; t->want = 0; wl_ops->top_changed(&t->t, w); }
        return;
    }
    tl_picture(t);
}

/* ── requests ─────────────────────────────────────────────────────────────── */
static void copy_text(char *to, u32 cap, const char *from) {         /* cut between characters */
    u32 n = 0;
    while (from[n] && n < cap - 1) n++;
    if (from[n]) while (n && ((u8)from[n] & 0xC0) == 0x80) n--;
    kmemcpy(to, from, n); to[n] = 0;
}
static void ask(wl_tl_t *t, u32 what) {
    if (what & ~WL_CH_MIN) t->asked = true;                    /* it gets a configure even if nothing changes */
    if (t->mapped) { wl_ops->top_changed(&t->t, what); return; }
    if (what & (WL_CH_MAX | WL_CH_UNMAX)) t->want &= ~(WL_CH_MAX | WL_CH_UNMAX);
    if (what & (WL_CH_FULL | WL_CH_UNFULL)) t->want &= ~(WL_CH_FULL | WL_CH_UNFULL);
    if (what & (WL_CH_MAX | WL_CH_UNMAX | WL_CH_FULL | WL_CH_UNFULL | WL_CH_MIN)) t->want |= what;
}
static void top_req(wl_tl_t *t, u32 op, wl_arg_t *a) {
    switch (op) {
    case REQ_xdg_toplevel_destroy: wl_destroy(&t->h); break;
    case REQ_xdg_toplevel_set_parent: {
        if (a[0].o && a[0].o->iface != WLI_xdg_toplevel) { wl_err(&t->h, 1, "not a window"); break; }
        wl_tl_t *p = (wl_tl_t *)a[0].o;
        for (wl_top_t *q = p ? &p->t : 0; q; q = q->parent) if (q == &t->t) { wl_err(&t->h, 1, "its own parent"); return; }
        t->t.parent = p ? &p->t : 0;
        break;
    }
    case REQ_xdg_toplevel_set_title: copy_text(t->t.title, sizeof t->t.title, a[0].s); if (t->mapped) wl_ops->top_changed(&t->t, WL_CH_TITLE); break;
    case REQ_xdg_toplevel_set_app_id: copy_text(t->t.app_id, sizeof t->t.app_id, a[0].s); if (t->mapped) wl_ops->top_changed(&t->t, WL_CH_TITLE); break;
    case REQ_xdg_toplevel_move: if (wl_seat_drags(t->h.c) && t->mapped) { wl_seat_drag_taken(); wl_ops->top_changed(&t->t, WL_CH_MOVE); } break;
    case REQ_xdg_toplevel_resize:
        if (a[2].u > 10 || (a[2].u & 3) == 3) { wl_err(&t->h, 0, "no such edge"); break; }
        if (wl_seat_drags(t->h.c) && t->mapped) { wl_seat_drag_taken(); t->t.edges = a[2].u; wl_ops->top_changed(&t->t, WL_CH_RESIZE); }
        break;
    case REQ_xdg_toplevel_set_max_size: case REQ_xdg_toplevel_set_min_size: {
        i32 w = (i32)a[0].u, h = (i32)a[1].u; u32 k = op == REQ_xdg_toplevel_set_max_size ? 2 : 0;
        if (w < 0 || h < 0) { wl_err(&t->h, 2, "no such size"); break; }
        if (!t->lim_set) { t->lim[0] = t->t.min_w; t->lim[1] = t->t.min_h; t->lim[2] = t->t.max_w; t->lim[3] = t->t.max_h; }
        t->lim[k] = w; t->lim[k + 1] = h; t->lim_set = true;
        break;
    }
    case REQ_xdg_toplevel_set_maximized: ask(t, WL_CH_MAX); break;
    case REQ_xdg_toplevel_unset_maximized: ask(t, WL_CH_UNMAX); break;
    case REQ_xdg_toplevel_set_fullscreen: ask(t, WL_CH_FULL); break;
    case REQ_xdg_toplevel_unset_fullscreen: ask(t, WL_CH_UNFULL); break;
    case REQ_xdg_toplevel_set_minimized: ask(t, WL_CH_MIN); break;
    default: break;                                          /* show_window_menu: CareOS's is on the title bar */
    }
}
static bool pos_ok(const wl_obj_t *o) { return o->iface == WLI_xdg_positioner && ((const wl_pos_t *)o)->w > 0 && ((const wl_pos_t *)o)->aw >= 0; }
static void xs_req(wl_xs_t *x, u32 op, wl_arg_t *a) {
    wl_client_t *c = x->h.c;
    switch (op) {
    case REQ_xdg_surface_destroy:
        if (x->tl || x->pop) { wl_err(&x->h, 6, "its window goes first"); break; }
        wl_destroy(&x->h);
        break;
    case REQ_xdg_surface_get_toplevel: {
        if (!x->s || x->tl || x->pop || !wl_role(x->s, ROLE_TOP, &x->h, 2)) { wl_err(&x->h, 2, "it is something already"); break; }
        wl_tl_t *t = (wl_tl_t *)wl_make(c, a[0].u, WLI_xdg_toplevel, x->h.ver, sizeof *t);
        if (!t) break;
        t->xs = x; x->tl = t; t->t.client = c; t->next = wl_tops; wl_tops = t;
        break;
    }
    case REQ_xdg_surface_get_popup: {
        wl_xs_t *p = (wl_xs_t *)a[1].o;
        if (p && p->h.iface != WLI_xdg_surface) { wl_err(&x->h, 1, "not a window"); break; }
        if (!pos_ok(a[2].o)) { wl_err(&x->h, 1, "a place without a size"); break; }
        u32 depth = 0;
        for (wl_xs_t *q = p; q; q = q->pop ? q->pop->parent : 0) if (q == x || ++depth > POPS_MAX) { wl_err(&x->h, 2, "a menu within itself"); return; }
        if (!x->s || x->tl || x->pop || !wl_role(x->s, ROLE_POPUP, &x->h, 2)) { wl_err(&x->h, 2, "it is something already"); break; }
        wl_pop_t *o = (wl_pop_t *)wl_make(c, a[0].u, WLI_xdg_popup, x->h.ver, sizeof *o);
        if (!o) break;
        o->xs = x; o->parent = p; o->pos = *(wl_pos_t *)a[2].o; x->pop = o;
        break;
    }
    case REQ_xdg_surface_set_window_geometry:
        if ((i32)a[2].u <= 0 || (i32)a[3].u <= 0) { wl_err(&x->h, 5, "no such size"); break; }
        x->pgeo = (wl_rect_t){ (i32)a[0].u, (i32)a[1].u, (i32)a[2].u, (i32)a[3].u }; x->pgeo_set = true;
        break;
    case REQ_xdg_surface_ack_configure:
        if (!x->configured || (i32)(a[0].u - x->last) > 0) { wl_err(&x->h, 4, "no such configure"); break; }
        x->acked = true; x->ack = a[0].u;
        break;
    }
}
static void pos_req(wl_pos_t *p, u32 op, wl_arg_t *a) {
#define SIZE_OK(v) ((i32)(v) >= 0 && (v) <= 1u << 20)
#define AT_OK(v)   ((i32)(v) >= -(1 << 20) && (i32)(v) <= 1 << 20)
    bool ok = true;
    switch (op) {
    case REQ_xdg_positioner_destroy: wl_destroy(&p->h); return;
    case REQ_xdg_positioner_set_size: ok = a[0].u && a[1].u && SIZE_OK(a[0].u) && SIZE_OK(a[1].u); if (ok) { p->w = (i32)a[0].u; p->hgt = (i32)a[1].u; } break;
    case REQ_xdg_positioner_set_anchor_rect: ok = AT_OK(a[0].u) && AT_OK(a[1].u) && SIZE_OK(a[2].u) && SIZE_OK(a[3].u); if (ok) { p->ax = (i32)a[0].u; p->ay = (i32)a[1].u; p->aw = (i32)a[2].u; p->ah = (i32)a[3].u; } break;
    case REQ_xdg_positioner_set_anchor: ok = a[0].u <= 8; if (ok) p->anchor = a[0].u; break;
    case REQ_xdg_positioner_set_gravity: ok = a[0].u <= 8; if (ok) p->grav = a[0].u; break;
    case REQ_xdg_positioner_set_constraint_adjustment: p->adj = a[0].u; break;
    case REQ_xdg_positioner_set_offset: ok = AT_OK(a[0].u) && AT_OK(a[1].u); if (ok) { p->ox = (i32)a[0].u; p->oy = (i32)a[1].u; } break;
    default: break;
    }
    if (!ok) wl_err(&p->h, 0, "no such place");
}
static void pop_req(wl_pop_t *p, u32 op, wl_arg_t *a) {
    switch (op) {
    case REQ_xdg_popup_destroy: wl_destroy(&p->h); break;
    case REQ_xdg_popup_grab: if (p->shown) wl_err(&p->h, 0, "it is shown already"); else p->grab = true; break;
    case REQ_xdg_popup_reposition:
        if (!pos_ok(a[0].o)) { wl_err(&p->h, 0, "a place without a size"); break; }
        p->pos = *(wl_pos_t *)a[0].o;
        if (!p->xs || p->over) break;
        wl_ev(&p->h, EV_xdg_popup_repositioned, "u", a[1].u);
        pop_configure(p);
        if (p->shown) wl_ops->popups_changed();
        break;
    }
}
void wl_xdg_req(wl_obj_t *o, u32 op, wl_arg_t *a) {
    wl_client_t *c = o->c;
    switch (o->iface) {
    case WLI_xdg_wm_base:
        if (op == REQ_xdg_wm_base_destroy) wl_destroy(o);
        else if (op == REQ_xdg_wm_base_pong) { if (a[0].u == c->ping) c->pinged = false; }
        else if (op == REQ_xdg_wm_base_create_positioner) wl_make(c, a[0].u, WLI_xdg_positioner, o->ver, sizeof(wl_pos_t));
        else if (op == REQ_xdg_wm_base_get_xdg_surface) {
            wl_surf_t *s = a[1].o->iface == WLI_wl_surface ? (wl_surf_t *)a[1].o : 0;
            if (!s || s->xs || (s->role != ROLE_NONE && s->role != ROLE_TOP && s->role != ROLE_POPUP)) { wl_err(o, 0, "the surface is something else already"); break; }
            wl_xs_t *x = (wl_xs_t *)wl_make(c, a[0].u, WLI_xdg_surface, o->ver, sizeof *x);
            if (x) { x->s = s; s->xs = x; }
        }
        break;
    case WLI_xdg_positioner: pos_req((wl_pos_t *)o, op, a); break;
    case WLI_xdg_surface: xs_req((wl_xs_t *)o, op, a); break;
    case WLI_xdg_toplevel: top_req((wl_tl_t *)o, op, a); break;
    case WLI_xdg_popup: pop_req((wl_pop_t *)o, op, a); break;
    /* Title bars: CareOS draws them, whatever is asked for. */
    case WLI_zxdg_decoration_manager_v1:
        if (!op) { wl_destroy(o); break; }
        if (a[1].o->iface != WLI_xdg_toplevel) { wl_err(o, 0, "not a window"); break; }
        if ((o = (wl_obj_t *)wl_make(c, a[0].u, WLI_zxdg_toplevel_decoration_v1, 1, sizeof *o)) != 0) wl_ev(o, 0, "u", 2u);
        break;
    case WLI_zxdg_toplevel_decoration_v1: if (!op) wl_destroy(o); else wl_ev(o, 0, "u", 2u); break;
    case WLI_org_kde_kwin_server_decoration_manager:
        if ((o = (wl_obj_t *)wl_make(c, a[0].u, WLI_org_kde_kwin_server_decoration, 1, sizeof *o)) != 0) wl_ev(o, 0, "u", 2u);
        break;
    case WLI_org_kde_kwin_server_decoration: if (!op) wl_destroy(o); else wl_ev(o, 0, "u", a[0].u <= 2 ? a[0].u : 2u); break;
    }
}
void wl_xdg_end(wl_obj_t *o) {
    if (o->iface == WLI_xdg_toplevel) {
        wl_tl_t *t = (wl_tl_t *)o;
        if (t->xs) { wl_xdg_unmap(t->xs); t->xs->tl = 0; }
        for (wl_tl_t **p = &wl_tops; *p; ) if (*p == t) *p = t->next; else { if ((*p)->t.parent == &t->t) (*p)->t.parent = 0; p = &(*p)->next; }
    } else if (o->iface == WLI_xdg_popup) {
        wl_pop_t *p = (wl_pop_t *)o;
        p->over = true;                                       /* it knows */
        if (p->xs) { pop_done(p); p->xs->pop = 0; }
    } else {
        wl_xs_t *x = (wl_xs_t *)o;
        if (x->tl || x->pop) wl_xdg_unmap(x);
        if (x->tl) x->tl->xs = 0;
        if (x->pop) x->pop->xs = 0;
        for (u32 i = 0; i < x->h.c->cap; i++) { wl_obj_t *q = x->h.c->tab[i]; if (q && q->iface == WLI_xdg_popup && ((wl_pop_t *)q)->parent == x) { if (((wl_pop_t *)q)->xs) pop_done((wl_pop_t *)q); ((wl_pop_t *)q)->parent = 0; } }
        wl_pixels_free(x->h.c, x->comp, x->cw, x->ch);
        if (x->s) x->s->xs = 0;
    }
}
