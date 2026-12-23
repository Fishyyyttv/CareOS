/* gui/flowmap.c -- see flowmap.h. */
#include "flowmap.h"

/* Rows no wider than `limit`; a row is as tall as its tallest box. */
static void rows(flowmap_box_t *b, u32 n, i32 gap, i32 limit, i32 *w, i32 *h) {
    i32 x = 0, y = 0, tall = 0;
    *w = *h = 0;
    for (u32 i = 0; i < n; i++) {
        if (x && x + b[i].w > limit) { x = 0; y += tall + gap; tall = 0; }
        b[i].x = x; b[i].y = y;
        if (x + b[i].w > *w) *w = x + b[i].w;
        if (y + b[i].h > *h) *h = y + b[i].h;
        if (b[i].h > tall) tall = b[i].h;
        x += b[i].w + gap;
    }
}

void flowmap_tidy(flowmap_box_t *b, u32 n, i32 gap, i32 aw, i32 ah, i32 *w, i32 *h) {
    i32 limit = 0, all = 0, best = 0; i64 cost = 0;
    *w = *h = 0;
    if (!n) return;
    for (u32 i = 0; i < n; i++) { if (b[i].w > limit) limit = b[i].w; all += b[i].w + gap; }
    /* The widest row that needs the least of the screen when all of it is in view. */
    for (i32 l = limit; ; l += 40) {
        rows(b, n, gap, l, w, h);
        i64 a = (i64)*w * ah, c = (i64)*h * aw, need = a > c ? a : c;
        if (!best || need < cost) { best = l; cost = need; }
        if (l >= all) break;
    }
    rows(b, n, gap, best, w, h);
}
