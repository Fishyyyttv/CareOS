/* gui/surface.c -- window surfaces (see surface.h). */
#include "surface.h"
#include "par.h"

typedef struct { u32 *px; i32 w, h; u32 stride; size_t cap; } sbuf_t;   /* cap in pixels */
typedef struct {
    u32 id;                      /* 0 = free slot */
    i32 w, h;                    /* size of the next picture */
    u8  front;                   /* which buffer is on show */
    bool shown;                  /* something was committed */
    surface_format_t fmt;
    damage_rect_t stale;         /* where the back buffer lags behind the front; w == 0: nowhere */
    sbuf_t b[2];
} surface_t;

static surface_t s_pool[SURFACE_MAX];
static u32 s_gen;

static surface_t *find(u32 id) {
    if (!id) return NULL;
    surface_t *s = &s_pool[(id - 1) % SURFACE_MAX];
    return s->id == id ? s : NULL;
}

static bool size_ok(i32 w, i32 h) { return w > 0 && h > 0 && w <= 16384 && h <= 16384; }

u32 surface_create(i32 w, i32 h, surface_format_t fmt) {
    if (!size_ok(w, h)) return 0;
    for (u32 i = 0; i < SURFACE_MAX; i++) {
        surface_t *s = &s_pool[i];
        if (s->id) continue;
        kmemset(s, 0, sizeof *s);
        /* The slot comes back with a different id, so an old one stays dead. */
        if (++s_gen > 0x00FFFFFFu) s_gen = 1;
        s->id = s_gen * SURFACE_MAX + i + 1;
        s->w = w; s->h = h; s->fmt = fmt;
        return s->id;
    }
    return 0;
}

void surface_destroy(u32 id) {
    surface_t *s = find(id);
    if (!s) return;
    s->id = 0;                   /* first: nobody may pick up a freed buffer */
    s->shown = false;
    for (int i = 0; i < 2; i++) if (s->b[i].px) { kfree(s->b[i].px); s->b[i].px = NULL; s->b[i].cap = 0; }
}

bool surface_resize(u32 id, i32 w, i32 h) {
    surface_t *s = find(id);
    if (!s || !size_ok(w, h)) return false;
    s->w = w; s->h = h;
    return true;
}

static damage_rect_t whole(const surface_t *s) { return (damage_rect_t){ 0, 0, s->w, s->h }; }

typedef struct { const sbuf_t *a; sbuf_t *b; i32 x, w; } catch_t;
static void catch_rows(void *arg, i32 y0, i32 y1) {
    const catch_t *c = arg;
    for (i32 y = y0; y < y1; y++) kmemcpy(c->b->px + (size_t)y * c->b->stride + c->x, c->a->px + (size_t)y * c->a->stride + c->x, (size_t)c->w * 4u);
}
static void catch_up(surface_t *s) {
    const sbuf_t *f = &s->b[s->front]; sbuf_t *k = &s->b[s->front ^ 1];
    catch_t c = { f, k, s->stale.x, s->stale.w };
    if (c.w) par_rows(s->stale.y, s->stale.y + s->stale.h, c.w / 4, catch_rows, &c);
    s->stale.w = 0;
}

u32 *surface_map(u32 id, bool keep, u32 *stride) {
    surface_t *s = find(id);
    if (!s) return NULL;
    sbuf_t *k = &s->b[s->front ^ 1];
    if (!k->px || k->w != s->w || k->h != s->h) {
        u32 st = ((u32)s->w + 15u) & ~15u;              /* rows start on 64 bytes when the heap does */
        size_t need = (size_t)st * (size_t)s->h;
        if (!k->px || k->cap < need || k->cap > need * 2) {
            /* Room to grow, so that dragging an edge does not allocate every frame. */
            size_t cap = k->px && k->cap < need ? need + need / 4 : need;
            if (k->px) { u32 *old = k->px; k->px = NULL; kfree(old); }
            k->px = (u32 *)kmalloc(cap * 4u);
            k->cap = k->px ? cap : 0;
            if (!k->px) return NULL;
        }
        k->w = s->w; k->h = s->h; k->stride = st;
        s->stale = whole(s);
    }
    const sbuf_t *f = &s->b[s->front];
    if (keep && s->shown && f->w == s->w && f->h == s->h) catch_up(s);
    if (stride) *stride = k->stride;
    return k->px;
}

/* The exact box in which two pictures of the same size differ, as far as `in` reaches. */
typedef struct { const sbuf_t *a, *b; i32 x, w; struct { i32 x0, y0, x1, y1; } __attribute__((aligned(64))) got[PAR_MAX]; } cmp_t;
static void cmp_rows(void *arg, i32 top, i32 end) {
    cmp_t *c = arg; const sbuf_t *a = c->a, *b = c->b;
    const i32 w = c->w; i32 y0 = -1, y1 = -1, x0 = w, x1 = -1;
    for (i32 y = top; y < end; y++) {
        const u32 *p = a->px + (size_t)y * a->stride + c->x, *q = b->px + (size_t)y * b->stride + c->x;
        i32 l = 0, r = w;
        while (l + 2 <= w) {                            /* two pixels at a time */
            u64 u, v;
            __builtin_memcpy(&u, p + l, 8); __builtin_memcpy(&v, q + l, 8);
            if (u != v) break;
            l += 2;
        }
        while (l < w && p[l] == q[l]) l++;
        if (l == w) continue;
        while (p[r - 1] == q[r - 1]) r--;
        if (y0 < 0) y0 = y;
        y1 = y;
        if (l < x0) x0 = l;
        if (r - 1 > x1) x1 = r - 1;
    }
    if (y0 < 0) return;
    __typeof__(&c->got[0]) g = &c->got[par_me()];
    if (g->x1 < 0) { g->x0 = x0; g->y0 = y0; g->x1 = x1; g->y1 = y1; return; }
    if (x0 < g->x0) g->x0 = x0;
    if (y0 < g->y0) g->y0 = y0;
    if (x1 > g->x1) g->x1 = x1;
    if (y1 > g->y1) g->y1 = y1;
}
static bool compare(const sbuf_t *a, const sbuf_t *b, damage_rect_t in, damage_rect_t *d) {
    cmp_t c; c.a = a; c.b = b; c.x = in.x; c.w = in.w;
    for (u32 i = 0; i < PAR_MAX; i++) c.got[i].x1 = -1;
    par_rows(in.y, in.y + in.h, in.w / 2, cmp_rows, &c);
    i32 x0 = in.w, y0 = in.y + in.h, x1 = -1, y1 = -1;
    for (u32 i = 0; i < PAR_MAX; i++) {
        if (c.got[i].x1 < 0) continue;
        if (c.got[i].x0 < x0) x0 = c.got[i].x0;
        if (c.got[i].y0 < y0) y0 = c.got[i].y0;
        if (c.got[i].x1 > x1) x1 = c.got[i].x1;
        if (c.got[i].y1 > y1) y1 = c.got[i].y1;
    }
    if (x1 < 0) return false;
    *d = (damage_rect_t){ in.x + x0, y0, x1 - x0 + 1, y1 - y0 + 1 };
    return true;
}

static bool named(const surface_t *s, const damage_rect_t *r, u32 n, damage_rect_t *d) {
    i32 x0 = s->w, y0 = s->h, x1 = 0, y1 = 0;
    for (u32 i = 0; i < n; i++) {
        i32 a = r[i].x < 0 ? 0 : r[i].x, b = r[i].y < 0 ? 0 : r[i].y;
        i32 c = r[i].x + r[i].w > s->w ? s->w : r[i].x + r[i].w, e = r[i].y + r[i].h > s->h ? s->h : r[i].y + r[i].h;
        if (a >= c || b >= e) continue;
        if (a < x0) x0 = a;
        if (b < y0) y0 = b;
        if (c > x1) x1 = c;
        if (e > y1) y1 = e;
    }
    if (x0 >= x1 || y0 >= y1) return false;
    *d = (damage_rect_t){ x0, y0, x1 - x0, y1 - y0 };
    return true;
}

bool surface_commit(u32 id, const damage_rect_t *rects, u32 n, damage_rect_t *out) {
    surface_t *s = find(id);
    if (!s) return false;
    const sbuf_t *f = &s->b[s->front], *k = &s->b[s->front ^ 1];
    if (!k->px || k->w != s->w || k->h != s->h) return false;         /* never mapped at this size */
    damage_rect_t d = whole(s);
    if (s->shown && f->w == s->w && f->h == s->h && !(n ? named(s, rects, n, &d) : compare(f, k, d, &d))) {
        s->stale.w = 0;                                 /* the two are equal */
        return false;
    }
    s->front ^= 1;                                      /* one store: the compositor sees old or new */
    s->shown = true;
    s->stale = d;
    if (out) *out = d;
    return true;
}

bool surface_commit_in(u32 id, const damage_rect_t *boxes, u32 n, damage_rect_t *out) {
    surface_t *s = find(id);
    if (!s || !s->shown) return false;
    const sbuf_t *f = &s->b[s->front], *k = &s->b[s->front ^ 1];
    if (!k->px || k->w != s->w || k->h != s->h || f->w != s->w || f->h != s->h) return false;
    damage_rect_t got[8]; u32 m = 0;
    for (u32 i = 0; i < n && m < 8; i++) {
        damage_rect_t b;
        if (named(s, &boxes[i], 1, &b) && compare(f, k, b, &b)) got[m++] = b;
    }
    if (m) return surface_commit(id, got, m, out);
    s->stale.w = 0;
    return false;
}

const u32 *surface_front(u32 id, i32 *w, i32 *h, u32 *stride) {
    const surface_t *s = find(id);
    if (!s || !s->shown) return NULL;
    const sbuf_t *f = &s->b[s->front];
    if (w) *w = f->w;
    if (h) *h = f->h;
    if (stride) *stride = f->stride;
    return f->px;
}

size_t surface_bytes(void) {
    size_t n = 0;
    for (u32 i = 0; i < SURFACE_MAX; i++)
        if (s_pool[i].id) n += (s_pool[i].b[0].cap + s_pool[i].b[1].cap) * 4u;
    return n;
}
