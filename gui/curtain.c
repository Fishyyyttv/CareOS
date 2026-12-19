/* gui/curtain.c -- see curtain.h. */
#include "curtain.h"

/* When each edge starts: what lies between two of them is how wide a band gets. */
static const u32 START[CURTAIN_EDGES] = { 0, 55, 84, 113 };
#define RUN_MS (CURTAIN_MS - 113u)

/* Slow, fast, slow; Q16. */
static i32 ease(i32 ms) {
    if (ms <= 0) return 0;
    if (ms >= (i32)RUN_MS) return 65536;
    i64 t = ((i64)ms << 16) / (i32)RUN_MS, r = t < 32768 ? t : 65536 - t;
    i64 c = (((r * r) >> 16) * r >> 16) * 4;
    return (i32)(t < 32768 ? c : 65536 - c);
}

void curtain_at(curtain_t *c, u32 ms, i32 w, i32 h) {
    i32 bow = w / 12, p = 0, p0 = 0;
    if (ms > CURTAIN_MS) ms = CURTAIN_MS;
    c->w = w; c->h = h; c->bow = bow * 256;
    for (int k = 0; k < CURTAIN_EDGES; k++) {
        p = ease((i32)ms - (i32)START[k]);
        if (!k) p0 = p;
        c->edge[k] = (i32)(((i64)(w + bow) * 256 * (65536 - p)) >> 16);
    }
    /* The old picture leaves with the first edge, the new one comes in behind the
     * last; neither further than what it covers allows. */
    i32 gone = w - c->edge[0] / 256, left = c->edge[CURTAIN_EDGES - 1] / 256 - bow;
    i32 a = (i32)(((i64)(w / 16) * p0) >> 16), b = (i32)(((i64)(w / 8) * (65536 - p)) >> 16);
    if (a > gone) a = gone;
    if (b > left) b = left;
    c->old_dx = a > 0 ? -a : 0;
    c->new_dx = b > 0 ? b : 0;
}

void curtain_row(const curtain_t *c, i32 y, i32 e[CURTAIN_EDGES]) {
    i64 u = c->h > 1 ? (i64)(2 * y - (c->h - 1)) * 65536 / (c->h - 1) : 0;      /* -1 top, 1 bottom */
    i32 ahead = (i32)(((i64)c->bow * (65536 - ((u * u) >> 16))) >> 16);
    for (int k = 0; k < CURTAIN_EDGES; k++) e[k] = c->edge[k] - ahead;
}

static u32 mix(u32 a, u32 b, u32 t) {                   /* t of 256 parts b */
    u32 rb = ((a & 0xFF00FFu) * (256u - t) + (b & 0xFF00FFu) * t) >> 8 & 0xFF00FFu;      /* not a colour: channel masks */
    u32 g  = ((a & 0x00FF00u) * (256u - t) + (b & 0x00FF00u) * t) >> 8 & 0x00FF00u;      /* not a colour */
    return (a & 0xFF000000u) | rb | g;                                                   /* not a colour */
}

/* Column x (as if going forward) of layer k: 0 the old picture, 1..3 the bands, 4 the new one. */
static u32 layer(const curtain_t *c, int k, i32 x, bool back, const u32 *from, const u32 *to, const u32 *band) {
    if (k > 0 && k < CURTAIN_EDGES) return band[k - 1];
    i32 s = k ? x - c->new_dx : x - c->old_dx;
    if (s < 0) s = 0;
    if (s >= c->w) s = c->w - 1;
    return (k ? to : from)[back ? c->w - 1 - s : s];
}

void curtain_paint(const curtain_t *c, i32 y, i32 x0, i32 x1, bool back,
                   const u32 *from, const u32 *to, const u32 band[CURTAIN_EDGES - 1], u32 *dst) {
    i32 e[CURTAIN_EDGES], at = 0;
    curtain_row(c, y, e);
    for (int k = 0; k <= CURTAIN_EDGES; k++) {
        i32 edge = k < CURTAIN_EDGES ? e[k] : c->w * 256;
        if (edge < 0) edge = 0;
        if (edge > c->w * 256) edge = c->w * 256;
        i32 end = edge >> 8, part = edge & 255;
        i32 a = back ? c->w - end : at, b = back ? c->w - at : end;      /* as columns of the screen */
        if (a < x0) a = x0;
        if (b > x1) b = x1;
        if (k > 0 && k < CURTAIN_EDGES) { for (i32 x = a; x < b; x++) dst[x] = band[k - 1]; }
        else if (b > a) {
            i32 s = k ? c->new_dx : c->old_dx;
            const u32 *src = (k ? to : from) + (back ? s : -s);
            for (i32 x = a; x < b; x++) dst[x] = src[x];
        }
        if (end >= c->w) break;
        if (end > at) at = end;
        if (part) {                                      /* the pixel the edge runs through */
            int n = k + 1;
            while (n < CURTAIN_EDGES && e[n] >> 8 <= end) n++;
            i32 x = back ? c->w - 1 - end : end;
            if (end >= at && x >= x0 && x < x1)
                dst[x] = mix(layer(c, n, end, back, from, to, band), layer(c, k, end, back, from, to, band), (u32)part);
            at = end + 1;
        }
    }
}
