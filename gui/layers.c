/* gui/layers.c -- see layers.h. */
#include "layers.h"

/* One direction: where a thing of `size` (0: all there is) goes in 0..full. */
static void along(i32 full, bool lo, bool hi, i32 mlo, i32 mhi, i32 size, i32 *at, i32 *len) {
    i32 a = lo ? mlo : 0, b = full - (hi ? mhi : 0);
    if (b < a) b = a;
    i32 n = size > 0 && size < b - a ? size : b - a;
    *len = n;
    if (lo == hi) *at = a + (b - a - n) / 2;
    else          *at = lo ? a : b - n;
}

layer_rect_t layer_place(const layer_t *l, i32 sw, i32 sh) {
    layer_rect_t r;
    along(sw, l->anchor & LAYER_AT_LEFT, l->anchor & LAYER_AT_RIGHT, l->ml, l->mr, l->w, &r.x, &r.w);
    along(sh, l->anchor & LAYER_AT_TOP, l->anchor & LAYER_AT_BOTTOM, l->mt, l->mb, l->h, &r.y, &r.h);
    return r;
}

/* The edge a layer sits on: the one it holds without its opposite. */
static u8 own_edge(u8 a) {
    u8 v = a & (LAYER_AT_TOP | LAYER_AT_BOTTOM), h = a & (LAYER_AT_LEFT | LAYER_AT_RIGHT);
    if (v == LAYER_AT_TOP || v == LAYER_AT_BOTTOM) return v;
    return h == LAYER_AT_LEFT || h == LAYER_AT_RIGHT ? h : 0;
}

layer_rect_t layers_free(const layer_t *l, u32 n, i32 sw, i32 sh) {
    i32 t = 0, b = 0, lf = 0, r = 0;
    for (u32 i = 0; i < n; i++) {
        if (!l[i].on || l[i].exclusive <= 0) continue;
        i32 *side, e = l[i].exclusive;
        switch (own_edge(l[i].anchor)) {
        case LAYER_AT_TOP:    side = &t; break;
        case LAYER_AT_BOTTOM: side = &b; break;
        case LAYER_AT_LEFT:   side = &lf; break;
        case LAYER_AT_RIGHT:  side = &r; break;
        default: continue;
        }
        if (e > *side) *side = e;
    }
    return (layer_rect_t){ lf, t, sw - lf - r, sh - t - b };
}

u32 layers_stack(const layer_t *l, u32 n, u8 *out) {
    u32 k = 0;
    for (u8 role = LAYER_BACKGROUND; role <= LAYER_OVERLAY; role++)
        for (u32 i = 0; i < n; i++) if (l[i].on && l[i].role == role) out[k++] = (u8)i;
    return k;
}

int layer_at(const layer_t *l, u32 n, i32 sw, i32 sh, i32 x, i32 y) {
    u8 o[LAYER_MAX];
    if (n > LAYER_MAX) n = LAYER_MAX;
    for (u32 k = layers_stack(l, n, o); k-- > 0;) {
        if (!l[o[k]].input) continue;
        layer_rect_t r = layer_place(&l[o[k]], sw, sh);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return o[k];
    }
    return -1;
}
