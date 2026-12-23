/* CareOS gui/wl/wl_surface.c -- surfaces: pending state and commits, our copy
 * of their pictures, subsurfaces, viewports, drawing.
 *
 * A commit copies what changed out of the program's buffer and gives the
 * buffer back at once, so a program needs only one, and a file it shrinks
 * later cannot hurt. */
#include "wl_int.h"
#include "../par.h"

#define BIG 0x7fffffff
static i32 mini(i32 a, i32 b) { return a < b ? a : b; }
static i32 maxi(i32 a, i32 b) { return a > b ? a : b; }
static i32 sat(i64 v) { return v > BIG ? BIG : v < -BIG ? -BIG : (i32)v; }

/* ── state ────────────────────────────────────────────────────────────────── */
static void rgn_free(wl_client_t *c, wl_rgnd_t *r) { if (r) { wl_unmem(c, sizeof *r + r->cap * sizeof *r->op); if (r->op) kfree(r->op); kfree(r); } }
static void no_damage(wl_st_t *t) { t->bx0 = t->by0 = t->sx0 = t->sy0 = BIG; t->bx1 = t->by1 = t->sx1 = t->sy1 = -BIG; }
static void st_drop(wl_client_t *c, wl_st_t *t) {
    if (t->buf) wl_buf_unref(t->buf);
    rgn_free(c, t->input);
    while (t->cbs) { wl_cb_t *k = t->cbs; t->cbs = k->next; wl_free(&k->h); }
    kmemset(t, 0, sizeof *t);
}
static void release(wl_bufd_t *d) { if (d) { if (d->obj) wl_ev(&d->obj->h, EV_wl_buffer_release, ""); wl_buf_unref(d); } }
/* The newer state goes over the older one; what the older one held is given back. */
static void merge(wl_client_t *c, wl_st_t *to, wl_st_t *from) {
    if (from->has_buf) { release(to->buf); to->buf = from->buf; to->has_buf = true; from->buf = 0; from->has_buf = false; }
    if (from->has_input) { rgn_free(c, to->input); to->input = from->input; to->has_input = true; from->input = 0; from->has_input = false; }
    to->bx0 = mini(to->bx0, from->bx0); to->by0 = mini(to->by0, from->by0); to->bx1 = maxi(to->bx1, from->bx1); to->by1 = maxi(to->by1, from->by1);
    to->sx0 = mini(to->sx0, from->sx0); to->sy0 = mini(to->sy0, from->sy0); to->sx1 = maxi(to->sx1, from->sx1); to->sy1 = maxi(to->sy1, from->sy1);
    no_damage(from);
    wl_cb_t **e = &to->cbs; while (*e) e = &(*e)->next;
    *e = from->cbs; from->cbs = 0;
    to->scale = from->scale; to->vp_src = from->vp_src; to->vp_dst = from->vp_dst;
    to->sx = from->sx; to->sy = from->sy; to->sw = from->sw; to->sh = from->sh; to->dw = from->dw; to->dh = from->dh;
}
void wl_surface_init(wl_surf_t *s) { s->pend.scale = s->cache.scale = 1; no_damage(&s->pend); no_damage(&s->cache); }

/* ── our copy ─────────────────────────────────────────────────────────────── */
static void unshow(wl_surf_t *s) { wl_pixels_free(s->h.c, s->px, s->pw, s->ph); s->px = 0; s->pw = s->ph = s->w = s->h_ = 0; }
static bool load(wl_surf_t *s, wl_st_t *t, wl_rect_t *got) {
    wl_bufd_t *d = t->buf;
    i32 x0 = 0, y0 = 0, x1 = d->w, y1 = d->h;
    *got = (wl_rect_t){ 0, 0, 0, 0 };
    if (s->px && s->pw == d->w && s->ph == d->h && s->alpha == d->alpha) {
        if (!t->vp_src && !t->vp_dst) {                     /* only what it says changed */
            x0 = mini(t->bx0, sat((i64)t->sx0 * t->scale)); y0 = mini(t->by0, sat((i64)t->sy0 * t->scale));
            x1 = maxi(t->bx1, sat((i64)t->sx1 * t->scale)); y1 = maxi(t->by1, sat((i64)t->sy1 * t->scale));
        } else if (t->sx0 >= t->sx1) { x0 = t->bx0; y0 = t->by0; x1 = t->bx1; y1 = t->by1; }
        x0 = maxi(x0, 0); y0 = maxi(y0, 0); x1 = mini(x1, d->w); y1 = mini(y1, d->h);
    } else {
        unshow(s);
        if (!(s->px = wl_pixels(s->h.c, d->w, d->h))) return false;
        s->pw = d->w; s->ph = d->h; s->alpha = d->alpha;
    }
    if (x0 >= x1 || y0 >= y1) return true;
    *got = (wl_rect_t){ x0, y0, x1 - x0, y1 - y0 };
    for (i32 y = y0; y < y1; y++) {
        u32 *row = s->px + (u64)y * (u32)s->pw + x0, n = (u32)(x1 - x0);
        if (!wl_ops->fd_read(d->pool->fd, (u64)d->off + (u64)y * d->stride + (u32)x0 * 4, row, n * 4)) kmemset(row, 0, n * 4);
        else if (!d->alpha) for (u32 i = 0; i < n; i++) row[i] |= 0xff000000u;
    }
    return true;
}

/* ── the tree ─────────────────────────────────────────────────────────────── */
static bool in_sync(const wl_surf_t *s) { for (; s->sub; s = s->parent) { if (s->sub->sync) return true; if (!s->parent) break; } return false; }
static bool list_add(wl_surf_t ***l, u32 *n, u32 *cap, wl_surf_t *s) {
    if (*n == *cap) {
        u32 c = *cap ? *cap * 2 : 4;
        wl_surf_t **t = c <= 1024 ? (wl_surf_t **)kmalloc(c * sizeof *t) : 0;
        if (!t) return false;
        if (*l) { kmemcpy(t, *l, *n * sizeof *t); kfree(*l); }
        *l = t; *cap = c;
    }
    (*l)[(*n)++] = s;
    return true;
}
static void list_del(wl_surf_t **l, u32 *n, const wl_surf_t *s) {
    for (u32 i = 0; i < *n; i++) if (l[i] == s) { for (; i + 1 < *n; i++) l[i] = l[i + 1]; (*n)--; return; }
}
static void unite(wl_rect_t *u, i64 x0, i64 y0, i64 x1, i64 y1) {
    if (x0 >= x1 || y0 >= y1) return;
    if (u->w) { if (u->x < x0) x0 = u->x; if (u->y < y0) y0 = u->y; if ((i64)u->x + u->w > x1) x1 = (i64)u->x + u->w; if ((i64)u->y + u->h > y1) y1 = (i64)u->y + u->h; }
    *u = (wl_rect_t){ sat(x0), sat(y0), sat(x1 - sat(x0)), sat(y1 - sat(y0)) };
}
/* Pixels g of its picture changed: which of what is shown do they touch? */
static void freshen(wl_surf_t *s, wl_rect_t g) {
    i64 x0 = (i64)g.x * 256 - s->sx, y0 = (i64)g.y * 256 - s->sy, x1 = x0 + (i64)g.w * 256, y1 = y0 + (i64)g.h * 256;
    if (s->scaled) { x0 -= 256; y0 -= 256; x1 += 256; y1 += 256; }      /* a pixel shows in what lies next to it as well */
    if (s->scaled) { x0 = x0 * s->w / s->sw - 2; x1 = x1 * s->w / s->sw + 2; y0 = y0 * s->h_ / s->sh - 2; y1 = y1 * s->h_ / s->sh + 2; }
    else { x0 >>= 8; y0 >>= 8; x1 >>= 8; y1 >>= 8; }
    unite(&s->fresh, x0 < 0 ? 0 : x0, y0 < 0 ? 0 : y0, x1 > s->w ? s->w : x1, y1 > s->h_ ? s->h_ : y1);
}
static void apply(wl_surf_t *s) {
    wl_st_t *t = &s->cache;
    wl_rect_t got = { 0, 0, 0, 0 };
    s->cached = false;
    if (t->has_input) { rgn_free(s->h.c, s->input); s->input = t->input; t->input = 0; t->has_input = false; }
    if (t->has_buf) {
        if (!t->buf) unshow(s);
        else { load(s, t, &got); release(t->buf); t->buf = 0; }
        t->has_buf = false;
    }
    no_damage(t);
    if (s->px) {
        i64 fw = (i64)s->pw * 256 / t->scale, fh = (i64)s->ph * 256 / t->scale;
        s->sx = s->sy = 0; s->sw = (i32)fw; s->sh = (i32)fh;
        if (t->vp_src) {
            if ((i64)t->sx + t->sw > fw || (i64)t->sy + t->sh > fh) { wl_err(s->vp ? &s->vp->h : &s->h, 2, "the source lies outside the buffer"); return; }
            s->sx = t->sx; s->sy = t->sy; s->sw = t->sw; s->sh = t->sh;
            if (!t->vp_dst && ((t->sw | t->sh) & 255)) { wl_err(s->vp ? &s->vp->h : &s->h, 1, "a size that is not whole"); return; }
        }
        s->w = t->vp_dst ? t->dw : maxi(1, s->sw / 256); s->h_ = t->vp_dst ? t->dh : maxi(1, s->sh / 256);
        s->sx *= t->scale; s->sy *= t->scale; s->sw *= t->scale; s->sh *= t->scale;      /* in pixels of the buffer */
        s->scaled = s->sw != s->w * 256 || s->sh != s->h_ * 256 || ((s->sx | s->sy) & 255);
        if (got.w) freshen(s, got);
    }
    wl_cb_t **e = &s->cbs; while (*e) e = &(*e)->next;
    *e = t->cbs; t->cbs = 0;
    if (s->npk) {                                             /* the new order and places of its children */
        s->nk = 0;
        for (u32 i = 0; i < s->npk; i++) if (!list_add(&s->kids, &s->nk, &s->ck, s->pkids[i])) { s->h.c->dead = true; return; }
    }
    for (u32 i = 0; i < s->nk; i++) {
        wl_surf_t *k = s->kids[i];
        if (!k || !k->sub) continue;
        k->sub->x = k->sub->px; k->sub->y = k->sub->py;
        if (k->cached && in_sync(k)) apply(k);
    }
}
wl_surf_t *wl_surf_root(wl_surf_t *s, i32 *ox, i32 *oy) {
    i32 x = 0, y = 0;
    while (s->sub && s->parent) { x = sat((i64)x + s->sub->x); y = sat((i64)y + s->sub->y); s = s->parent; }
    if (ox) *ox = x;
    if (oy) *oy = y;
    return s;
}
static void changed(wl_surf_t *s) {
    wl_surf_t *r = wl_surf_root(s, 0, 0);
    if (r == s) wl_xdg_commit(s); else wl_xdg_dirty(r);
}
static void commit(wl_surf_t *s) {
    merge(s->h.c, &s->cache, &s->pend);
    if (in_sync(s)) { s->cached = true; return; }
    apply(s);
    if (!s->h.c->dead) changed(s);
}

static bool in_region(const wl_rgnd_t *r, i32 x, i32 y) {
    for (u32 i = r->n; i-- > 0;) { const wl_rop_t *o = &r->op[i]; if (x >= o->x0 && x < o->x1 && y >= o->y0 && y < o->y1) return o->add; }
    return false;
}
wl_surf_t *wl_surf_hit(wl_surf_t *s, i32 x, i32 y, i32 *lx, i32 *ly) {
    for (u32 i = s->nk ? s->nk : 1; i-- > 0;) {
        wl_surf_t *k = s->nk ? s->kids[i] : 0;
        if (k) { wl_surf_t *h = k->sub ? wl_surf_hit(k, sat((i64)x - k->sub->x), sat((i64)y - k->sub->y), lx, ly) : 0; if (h) return h; }
        else if (s->px && x >= 0 && y >= 0 && x < s->w && y < s->h_ && (!s->input || in_region(s->input, x, y))) { *lx = x; *ly = y; return s; }
    }
    return 0;
}
void wl_surf_frame(wl_surf_t *s, u32 ms) {
    wl_run_cbs(&s->cbs, ms);
    for (u32 i = 0; i < s->nk; i++) if (s->kids[i]) wl_surf_frame(s->kids[i], ms);
}

#ifdef HOST_TEST
u64 wl_drawn;                               /* pixels looked at */
#endif
#define HALVES (1u << 23 | 1u << 7)         /* one half in both channels, for rounding */
static inline u32 over(u32 d, u32 s) {
    u32 a = 255 - (s >> 24);
    if (!a) return s;
    u32 rb = (d & 0xff00ff) * a + HALVES, ag = (d >> 8 & 0xff00ff) * a + HALVES;
    rb = (rb + (rb >> 8 & 0xff00ff)) >> 8 & 0xff00ff; ag = (ag + (ag >> 8 & 0xff00ff)) & 0xff00ff00;
    rb += s & 0xff00ff; ag = (ag >> 8) + (s >> 8 & 0xff00ff);
    /* a program may send colours above their alpha: no carry into the neighbour */
    u32 c = rb & 0x1000100, e = ag & 0x1000100;
    if (c | e) { rb |= c - (c >> 8); ag |= e - (e >> 8); }
    return (rb & 0xff00ff) | (ag & 0xff00ff) << 8;
}
static inline void put(u32 *d, u32 p) { if (p >= 0xff000000u) *d = p; else if (p) *d = over(*d, p); }
i32 wl_at(i32 v, u32 z) {
    if (z == WL_ONE) return v;
    i64 n = (i64)v * z * 2 + WL_ONE, d = 2 * WL_ONE, q = n / d;
    return sat(n % d < 0 ? q - 1 : q);
}
/* Between four pixels: for a picture that has fewer than it covers. u, v 24.8, at a pixel's middle. */
static inline u32 mix(u32 a, u32 b, u32 t) {
    return (((a & 0xff00ff) * (256 - t) + (b & 0xff00ff) * t) >> 8 & 0xff00ff) | (((a >> 8 & 0xff00ff) * (256 - t) + (b >> 8 & 0xff00ff) * t) & 0xff00ff00);
}
static void draw_soft(const wl_surf_t *s, u32 *to, i32 w, i32 x0, i32 y0, i32 x1, i32 y1, i32 x, i32 y, i32 sw, i32 sh) {
    const i32 l = s->sx >> 8, t = s->sy >> 8, r = mini((s->sx + s->sw + 255) >> 8, s->pw) - 1, b = mini((s->sy + s->sh + 255) >> 8, s->ph) - 1;
    for (i32 j = y0; j < y1; j++) {
        i64 v = s->sy + ((i64)(j - y) * 2 + 1) * s->sh / (2 * (i64)sh) - 128;
        i32 v0 = maxi((i32)(v >> 8), t), v1 = mini(maxi((i32)(v >> 8) + 1, t), b); u32 fv = (u32)(v & 255);
        if (v0 > b) v0 = b;
        const u32 *p = s->px + (i64)v0 * s->pw, *q = s->px + (i64)v1 * s->pw; u32 *d = to + (i64)j * w;
        for (i32 i = x0; i < x1; i++) {
            i64 u = s->sx + ((i64)(i - x) * 2 + 1) * s->sw / (2 * (i64)sw) - 128;
            i32 u0 = mini(maxi((i32)(u >> 8), l), r), u1 = mini(maxi((i32)(u >> 8) + 1, l), r); u32 fu = (u32)(u & 255);
            put(&d[i], mix(mix(p[u0], p[u1], fu), mix(q[u0], q[u1], fu), fv));
        }
    }
}
typedef struct { const wl_surf_t *s; u32 *to; i32 w, x, y, x0, x1, sw, sh; bool scaled; } lay_t;
static void lay_rows(void *arg, i32 y0, i32 y1) {
    const lay_t *l = arg; const wl_surf_t *s = l->s;
    const i32 x = l->x, y = l->y, x0 = l->x0, x1 = l->x1, sw = l->sw, sh = l->sh; const bool scaled = l->scaled;
    const i64 den = 2 * (i64)sw, first = ((i64)(x0 - x) * 2 + 1) * s->sw, dq = 2 * (i64)s->sw / den, dr = 2 * (i64)s->sw % den;
    for (i32 r = y0; r < y1; r++) {
        i64 v = !scaled ? (s->sy >> 8) + (r - y) : (s->sy + ((i64)(r - y) * 2 + 1) * s->sh / (2 * (i64)sh)) >> 8;
        if (v < 0 || v >= s->ph) continue;
        const u32 *src = s->px + v * s->pw; u32 *d = l->to + (i64)r * l->w;
        if (!scaled) {
            src += (s->sx >> 8) - x;
            if (!s->alpha) kmemcpy(d + x0, src + x0, (size_t)(x1 - x0) * 4);
            else for (i32 c = x0; c < x1; c++) put(&d[c], src[c]);
            continue;
        }
        i64 q = first / den, m = first % den;               /* (2 (c - x) + 1) sw / 2 w, a step at a time */
        for (i32 c = x0; c < x1; c++) {
            i64 u = (s->sx + q) >> 8;
            if (u >= 0 && u < s->pw) put(&d[c], src[u]);
            q += dq; m += dr;
            if (m >= den) { m -= den; q++; }
        }
    }
}
static void draw_one(const wl_surf_t *s, u32 *to, i32 w, i32 h, i32 lx, i32 ly, const wl_rect_t *in, u32 z) {
    const i32 x = wl_at(lx, z), y = wl_at(ly, z);
    i32 sw = wl_at(sat((i64)lx + s->w), z) - x, sh = wl_at(sat((i64)ly + s->h_), z) - y;     /* the pixels it covers */
    bool scaled = s->scaled;
    if (z != WL_ONE) {                                       /* drawn for this size, give or take a rounding: as it is */
        i64 dw = (i64)s->sw - (i64)sw * 256, dh = (i64)s->sh - (i64)sh * 256;
        scaled = dw < -256 || dw > 256 || dh < -256 || dh > 256 || ((s->sx | s->sy) & 255);
        if (!scaled) { sw = s->sw >> 8; sh = s->sh >> 8; }
    }
    i32 x0 = maxi(maxi(x, 0), in->x), y0 = maxi(maxi(y, 0), in->y), x1 = mini(mini(sat((i64)x + sw), w), sat((i64)in->x + in->w)), y1 = mini(mini(sat((i64)y + sh), h), sat((i64)in->y + in->h));
    if (!scaled) { i64 e = (i64)x + s->pw - (s->sx >> 8); if (e < x1) x1 = sat(e); }     /* no further than its picture */
    if (x0 >= x1) return;
    if (scaled && (z != WL_ONE || s->sw < sw * 256 || s->sh < sh * 256)) {  /* larger than it was drawn: smooth, not blocks */
#ifdef HOST_TEST
        if (y1 > y0) wl_drawn += (u64)(x1 - x0) * (u64)(y1 - y0);
#endif
        draw_soft(s, to, w, x0, y0, x1, y1, x, y, sw, sh);
        return;
    }
#ifdef HOST_TEST
    if (x1 > x0 && y1 > y0) wl_drawn += (u64)(x1 - x0) * (u64)(y1 - y0);
#endif
    lay_t l = { s, to, w, x, y, x0, x1, sw, sh, scaled };
    par_rows(y0, y1, scaled || s->alpha ? x1 - x0 : (x1 - x0) / 4, lay_rows, &l);
}
bool wl_surf_dense(const wl_surf_t *s) {
    if (!s->nk) return s->px && s->sw > s->w * 256 + 128;
    for (u32 i = 0; i < s->nk; i++) {
        const wl_surf_t *k = s->kids[i];
        if (k ? k->sub && wl_surf_dense(k) : s->px && s->sw > s->w * 256 + 128) return true;
    }
    return false;
}
void wl_surf_draw(wl_surf_t *s, u32 *to, i32 w, i32 h, i32 x, i32 y, const wl_rect_t *in, u32 z) {
    for (u32 i = 0; i < (s->nk ? s->nk : 1); i++) {
        wl_surf_t *k = s->nk ? s->kids[i] : 0;
        if (k) { if (k->sub) wl_surf_draw(k, to, w, h, sat((i64)x + k->sub->x), sat((i64)y + k->sub->y), in, z); }
        else if (s->px) draw_one(s, to, w, h, x, y, in, z);
    }
}
u64 wl_surf_laid(const wl_surf_t *s, i32 x, i32 y, u64 h) {
    for (u32 i = 0; i < (s->nk ? s->nk : 1); i++) {
        const wl_surf_t *k = s->nk ? s->kids[i] : 0;
        if (k) { if (k->sub) h = wl_surf_laid(k, sat((i64)x + k->sub->x), sat((i64)y + k->sub->y), h); continue; }
        if (!s->px) continue;
        const u64 v[] = { (u64)(uintptr_t)s, (u32)x, (u32)y, (u32)s->w, (u32)s->h_, (u32)s->sx, (u32)s->sy, (u32)s->sw, (u32)s->sh, (u32)s->pw, (u32)s->ph, s->alpha };
        for (u32 n = 0; n < sizeof v / sizeof *v; n++) { h = (h ^ v[n]) * 0x9E3779B97F4A7C15ULL; h ^= h >> 32; }
    }
    return h;
}
void wl_surf_fresh(wl_surf_t *s, i32 x, i32 y, wl_rect_t *u) {
    wl_rect_t f = s->fresh; s->fresh.w = 0;
    if (f.w && s->px) unite(u, (i64)x + f.x, (i64)y + f.y, (i64)x + f.x + f.w, (i64)y + f.y + f.h);
    for (u32 i = 0; i < s->nk; i++) if (s->kids[i] && s->kids[i]->sub) wl_surf_fresh(s->kids[i], sat((i64)x + s->kids[i]->sub->x), sat((i64)y + s->kids[i]->sub->y), u);
}

/* ── requests ─────────────────────────────────────────────────────────────── */
bool wl_role(wl_surf_t *s, u8 role, wl_obj_t *err, u32 code) {
    if (s->role != ROLE_NONE && s->role != role) { wl_err(err, code, "the surface is something else already"); return false; }
    s->role = role;
    return true;
}
static void damage(i32 *x0, i32 *y0, i32 *x1, i32 *y1, const wl_arg_t *a) {
    i32 x = (i32)a[0].u, y = (i32)a[1].u, w = (i32)a[2].u, h = (i32)a[3].u;
    if (w <= 0 || h <= 0) return;
    *x0 = mini(*x0, x); *y0 = mini(*y0, y); *x1 = maxi(*x1, sat((i64)x + w)); *y1 = maxi(*y1, sat((i64)y + h));
}
void wl_surface_req(wl_surf_t *s, u32 op, wl_arg_t *a) {
    wl_st_t *p = &s->pend;
    switch (op) {
    case REQ_wl_surface_destroy: wl_destroy(&s->h); break;
    case REQ_wl_surface_attach:
        if (a[0].o && a[0].o->iface != WLI_wl_buffer) { wl_err(&s->h, 0, "not a buffer"); break; }
        if (s->h.ver >= 5 && (a[1].u | a[2].u)) { wl_err(&s->h, 3, "an offset belongs into its own request"); break; }
        if (p->buf) wl_buf_unref(p->buf);
        p->buf = a[0].o ? ((wl_buf_t *)a[0].o)->d : 0; p->has_buf = true;
        if (p->buf) p->buf->refs++;
        break;
    case REQ_wl_surface_damage: damage(&p->sx0, &p->sy0, &p->sx1, &p->sy1, a); break;
    case REQ_wl_surface_damage_buffer: damage(&p->bx0, &p->by0, &p->bx1, &p->by1, a); break;
    case REQ_wl_surface_frame: {
        wl_cb_t *k = (wl_cb_t *)wl_make(s->h.c, a[0].u, WLI_wl_callback, 1, sizeof *k), **e = &p->cbs;
        while (*e) e = &(*e)->next;
        if (k) *e = k;
        break;
    }
    case REQ_wl_surface_set_input_region: {
        if (a[0].o && a[0].o->iface != WLI_wl_region) { wl_err(&s->h, 0, "not a region"); break; }
        rgn_free(s->h.c, p->input); p->input = 0; p->has_input = true;
        if (!a[0].o) break;
        const wl_rgnd_t *r = &((wl_rgn_t *)a[0].o)->r;
        wl_rgnd_t *n = wl_mem(s->h.c, sizeof *n + r->n * sizeof *r->op) ? (wl_rgnd_t *)kmalloc(sizeof *n) : 0;
        wl_rop_t *op = n && r->n ? (wl_rop_t *)kmalloc(r->n * sizeof *op) : 0;
        if (!n || (r->n && !op)) { if (n) kfree(n); wl_err(&s->h, 2, "out of memory"); break; }
        if (op) kmemcpy(op, r->op, r->n * sizeof *op);
        *n = (wl_rgnd_t){ r->n, r->n, op };
        p->input = n;
        break;
    }
    case REQ_wl_surface_commit: commit(s); break;
    case REQ_wl_surface_set_buffer_transform: if (a[0].u > 7) wl_err(&s->h, 1, "no such transform"); break;   /* never asked for: not turned */
    case REQ_wl_surface_set_buffer_scale:
        if ((i32)a[0].u < 1 || a[0].u > 64) wl_err(&s->h, 0, "no such scale"); else p->scale = (i32)a[0].u;
        break;
    default: break;                                           /* set_opaque_region, offset: nothing to do */
    }
}
void wl_surface_end(wl_surf_t *s) {
    wl_surf_t *root = wl_surf_root(s, 0, 0);
    wl_seat_forget(s);
    if (s->xs) { wl_xs_t *x = s->xs; wl_xdg_unmap(x); x->s = 0; s->xs = 0; }
    unshow(s);
    if (s->vp) s->vp->s = 0;
    if (s->frac) s->frac->s = 0;
    if (s->sub) s->sub->s = 0;
    if (s->parent) { list_del(s->parent->kids, &s->parent->nk, s); list_del(s->parent->pkids, &s->parent->npk, s); }
    for (u32 i = 0; i < s->npk; i++) if (s->pkids[i]) s->pkids[i]->parent = 0;
    for (u32 i = 0; i < s->nk; i++) if (s->kids[i]) s->kids[i]->parent = 0;
    if (s->kids) kfree(s->kids);
    if (s->pkids) kfree(s->pkids);
    st_drop(s->h.c, &s->pend); st_drop(s->h.c, &s->cache); rgn_free(s->h.c, s->input);
    while (s->cbs) { wl_cb_t *k = s->cbs; s->cbs = k->next; wl_free(&k->h); }
    if (root != s) wl_xdg_dirty(root);
}

/* ── subsurfaces ──────────────────────────────────────────────────────────── */
static u32 height(const wl_surf_t *s, u32 limit) {
    u32 h = 1;
    for (u32 i = 0; limit && i < s->npk; i++) if (s->pkids[i]) { u32 k = 1 + height(s->pkids[i], limit - 1); if (k > h) h = k; }
    return h;
}
void wl_subs_new(wl_obj_t *mgr, wl_arg_t *a) {
    if (a[1].o->iface != WLI_wl_surface || a[2].o->iface != WLI_wl_surface) { wl_err(mgr, 0, "not a surface"); return; }
    wl_surf_t *s = (wl_surf_t *)a[1].o, *p = (wl_surf_t *)a[2].o;
    u32 depth = 0;
    for (wl_surf_t *q = p; q; q = q->parent, depth++) if (q == s) { wl_err(mgr, 1, "a surface within itself"); return; }
    if (s->sub || s->parent || depth + height(s, WL_DEPTH) > WL_DEPTH) { wl_err(mgr, 0, s->sub ? "it is a subsurface already" : "too deep"); return; }
    if (!wl_role(s, ROLE_SUB, mgr, 0)) return;
    if ((!p->npk && !list_add(&p->pkids, &p->npk, &p->cpk, 0)) || !list_add(&p->pkids, &p->npk, &p->cpk, s)) { wl_err(mgr, 0, "too many subsurfaces"); return; }
    wl_subs_t *u = (wl_subs_t *)wl_make(mgr->c, a[0].u, WLI_wl_subsurface, 1, sizeof *u);
    if (!u) { list_del(p->pkids, &p->npk, s); return; }
    u->s = s; u->sync = true; s->sub = u; s->parent = p;
}
void wl_subs_end(wl_subs_t *u) {
    wl_surf_t *s = u->s;
    if (!s) return;
    wl_surf_t *root = wl_surf_root(s, 0, 0);
    if (s->parent) { list_del(s->parent->kids, &s->parent->nk, s); list_del(s->parent->pkids, &s->parent->npk, s); }
    s->parent = 0; s->sub = 0;
    if (root != s) wl_xdg_dirty(root);
}
void wl_subs_req(wl_subs_t *u, u32 op, wl_arg_t *a) {
    wl_surf_t *s = u->s, *p = s ? s->parent : 0;
    switch (op) {
    case REQ_wl_subsurface_destroy: wl_destroy(&u->h); break;
    case REQ_wl_subsurface_set_position: u->px = (i32)a[0].u; u->py = (i32)a[1].u; break;
    case REQ_wl_subsurface_place_above: case REQ_wl_subsurface_place_below: {
        if (!p) break;
        wl_surf_t *o = a[0].o->iface == WLI_wl_surface ? (wl_surf_t *)a[0].o : 0;
        if (!o || o == s || (o != p && o->parent != p)) { wl_err(&u->h, 0, "not a neighbour"); break; }
        list_del(p->pkids, &p->npk, s);
        u32 at = 0;
        while (at < p->npk && p->pkids[at] != (o == p ? 0 : o)) at++;
        if (op == REQ_wl_subsurface_place_above && at < p->npk) at++;
        for (u32 i = p->npk; i > at; i--) p->pkids[i] = p->pkids[i - 1];     /* there is room: s was in it */
        p->pkids[at] = s; p->npk++;
        break;
    }
    case REQ_wl_subsurface_set_sync: u->sync = true; break;
    case REQ_wl_subsurface_set_desync:
        u->sync = false;
        if (s && s->cached && !in_sync(s)) { apply(s); if (!s->h.c->dead) changed(s); }
        break;
    }
}

/* ── scale ────────────────────────────────────────────────────────────────── */
static void tell(wl_surf_t *s, u32 z) {
    if (s->told == z) return;
    s->told = z;
    if (s->frac) wl_ev(&s->frac->h, EV_wp_fractional_scale_v1_preferred_scale, "u", z);
    if (s->h.ver >= 6) wl_ev(&s->h, EV_wl_surface_preferred_buffer_scale, "u", (z + WL_ONE - 1) / WL_ONE);
}
void wl_surf_scale(wl_surf_t *s, u32 z) {
    tell(s, z);
    for (u32 i = 0; i < s->npk; i++) if (s->pkids[i]) wl_surf_scale(s->pkids[i], z);
}
void wl_frac_new(wl_obj_t *mgr, wl_arg_t *a) {
    wl_surf_t *s = a[1].o->iface == WLI_wl_surface ? (wl_surf_t *)a[1].o : 0;
    if (!s || s->frac) { wl_err(mgr, 0, "it has a scale already"); return; }
    wl_frac_t *f = (wl_frac_t *)wl_make(mgr->c, a[0].u, WLI_wp_fractional_scale_v1, 1, sizeof *f);
    if (!f) return;
    f->s = s; s->frac = f;
    wl_ev(&f->h, EV_wp_fractional_scale_v1_preferred_scale, "u", s->told ? s->told : WL_ONE);
}
void wl_frac_end(wl_frac_t *f) { if (f->s) f->s->frac = 0; }

/* ── viewports ────────────────────────────────────────────────────────────── */
void wl_vp_new(wl_obj_t *mgr, wl_arg_t *a) {
    wl_surf_t *s = a[1].o->iface == WLI_wl_surface ? (wl_surf_t *)a[1].o : 0;
    if (!s || s->vp) { wl_err(mgr, 0, "it has a viewport already"); return; }
    wl_vp_t *v = (wl_vp_t *)wl_make(mgr->c, a[0].u, WLI_wp_viewport, 1, sizeof *v);
    if (v) { v->s = s; s->vp = v; }
}
void wl_vp_end(wl_vp_t *v) { if (v->s) { v->s->vp = 0; v->s->pend.vp_src = v->s->pend.vp_dst = false; } }
void wl_vp_req(wl_vp_t *v, u32 op, wl_arg_t *a) {
    if (op == REQ_wp_viewport_destroy) { wl_destroy(&v->h); return; }
    if (!v->s) { wl_err(&v->h, 3, "its surface is gone"); return; }
    wl_st_t *p = &v->s->pend;
    if (op == REQ_wp_viewport_set_destination) {
        i32 w = (i32)a[0].u, h = (i32)a[1].u;
        if (w == -1 && h == -1) { p->vp_dst = false; return; }
        if (w <= 0 || h <= 0 || w > WL_DIM_MAX || h > WL_DIM_MAX) { wl_err(&v->h, 0, "no such size"); return; }
        p->vp_dst = true; p->dw = w; p->dh = h;
        return;
    }
    i32 x = (i32)a[0].u, y = (i32)a[1].u, w = (i32)a[2].u, h = (i32)a[3].u;
    if (x == -256 && y == -256 && w == -256 && h == -256) { p->vp_src = false; return; }
    if (x < 0 || y < 0 || w <= 0 || h <= 0) { wl_err(&v->h, 0, "no such part"); return; }
    p->vp_src = true; p->sx = x; p->sy = y; p->sw = w; p->sh = h;
}
