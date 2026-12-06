/* gui/damage.c -- damage rectangles for partial frames (pure; host-tested). */
#include "damage.h"

damage_t g_damage;

void damage_reset(damage_t *d) { d->n = 0; d->full = false; }

void damage_mark_full(damage_t *d) { d->full = true; }

void damage_add(damage_t *d, i32 x, i32 y, i32 w, i32 h) {
    if (d->full || w <= 0 || h <= 0) return;
    if (d->n >= DAMAGE_MAX) {               /* fold everything into one box */
        damage_rect_t b = d->r[0];
        for (u32 i = 1; i < d->n; i++) {
            damage_rect_t *r = &d->r[i];
            i32 x1 = b.x + b.w > r->x + r->w ? b.x + b.w : r->x + r->w;
            i32 y1 = b.y + b.h > r->y + r->h ? b.y + b.h : r->y + r->h;
            if (r->x < b.x) b.x = r->x;
            if (r->y < b.y) b.y = r->y;
            b.w = x1 - b.x; b.h = y1 - b.y;
        }
        d->r[0] = b; d->n = 1;
    }
    d->r[d->n++] = (damage_rect_t){ x, y, w, h };
}

bool damage_box(const damage_t *d, i32 screen_w, i32 screen_h, u32 max_permille, damage_rect_t *out) {
    if (d->full || d->n == 0 || screen_w <= 0 || screen_h <= 0) return false;
    i32 x0 = 0x7FFFFFFF, y0 = 0x7FFFFFFF, x1 = -0x7FFFFFFF, y1 = -0x7FFFFFFF;
    for (u32 i = 0; i < d->n; i++) {
        const damage_rect_t *r = &d->r[i];
        if (r->x < x0) x0 = r->x;
        if (r->y < y0) y0 = r->y;
        if (r->x + r->w > x1) x1 = r->x + r->w;
        if (r->y + r->h > y1) y1 = r->y + r->h;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > screen_w) x1 = screen_w;
    if (y1 > screen_h) y1 = screen_h;
    if (x0 >= x1 || y0 >= y1) return false;
    u64 area = (u64)(x1 - x0) * (u64)(y1 - y0), screen = (u64)screen_w * (u64)screen_h;
    if (area * 1000u > screen * max_permille) return false;
    out->x = x0; out->y = y0; out->w = x1 - x0; out->h = y1 - y0;
    return true;
}

static u64 rarea(const damage_rect_t *r) { return (u64)r->w * (u64)r->h; }
static damage_rect_t runion(const damage_rect_t *a, const damage_rect_t *b) {
    i32 x0 = a->x < b->x ? a->x : b->x, y0 = a->y < b->y ? a->y : b->y;
    i32 x1 = a->x + a->w > b->x + b->w ? a->x + a->w : b->x + b->w;
    i32 y1 = a->y + a->h > b->y + b->h ? a->y + a->h : b->y + b->h;
    return (damage_rect_t){ x0, y0, x1 - x0, y1 - y0 };
}
/* Merging pays when the union is barely bigger than the two parts: one
 * compose pass costs about as much as 64 x 64 pixels of extra area. */
static bool worth_merging(const damage_rect_t *a, const damage_rect_t *b) {
    damage_rect_t u = runion(a, b);
    return rarea(&u) <= rarea(a) + rarea(b) + 4096u;
}

u32 damage_boxes(const damage_t *d, i32 screen_w, i32 screen_h, u32 max_permille,
                 damage_rect_t *out, u32 max_out) {
    if (d->full || d->n == 0 || screen_w <= 0 || screen_h <= 0 || max_out == 0) return 0;
    damage_rect_t b[DAMAGE_MAX];
    u32 n = 0;
    for (u32 i = 0; i < d->n; i++) {                 /* clamp, drop what is off screen */
        i32 x0 = d->r[i].x, y0 = d->r[i].y, x1 = x0 + d->r[i].w, y1 = y0 + d->r[i].h;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > screen_w) x1 = screen_w;
        if (y1 > screen_h) y1 = screen_h;
        if (x0 < x1 && y0 < y1) b[n++] = (damage_rect_t){ x0, y0, x1 - x0, y1 - y0 };
    }
    if (!n) return 0;
    bool merged = true;
    while (merged) {                                 /* merge overlapping or near pairs */
        merged = false;
        for (u32 i = 0; i < n && !merged; i++)
            for (u32 j = i + 1; j < n && !merged; j++)
                if (worth_merging(&b[i], &b[j])) { b[i] = runion(&b[i], &b[j]); b[j] = b[--n]; merged = true; }
    }
    while (n > max_out) {                            /* too many: merge the cheapest pair */
        u32 bi = 0, bj = 1; u64 best = ~(u64)0;
        for (u32 i = 0; i < n; i++)
            for (u32 j = i + 1; j < n; j++) {
                damage_rect_t u = runion(&b[i], &b[j]);
                u64 grow = rarea(&u) - rarea(&b[i]) - rarea(&b[j]);
                if (rarea(&u) < rarea(&b[i]) + rarea(&b[j])) grow = 0;
                if (grow < best) { best = grow; bi = i; bj = j; }
            }
        b[bi] = runion(&b[bi], &b[bj]); b[bj] = b[--n];
    }
    u64 total = 0;
    for (u32 i = 0; i < n; i++) total += rarea(&b[i]);
    if (total * 1000u > (u64)screen_w * (u64)screen_h * max_permille) return 0;
    for (u32 i = 0; i < n; i++) out[i] = b[i];
    return n;
}
