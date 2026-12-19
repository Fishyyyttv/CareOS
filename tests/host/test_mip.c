/* tests/host/test_mip.c -- half, quarter, eighth and sixteenth size copies of a window. */
#include "mip.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static u32 avg(u32 a, u32 b, u32 c, u32 d) {
    u32 o = 0;
    for (int s = 0; s < 32; s += 8) o |= ((((a >> s) & 255) + ((b >> s) & 255) + ((c >> s) & 255) + ((d >> s) & 255) + 2) / 4) << s;
    return o;
}
/* Level n+1 straight from the definition. */
static u32 *half(const u32 *p, i32 w, i32 h, i32 st, i32 *ow, i32 *oh) {
    i32 nw = (w + 1) / 2, nh = (h + 1) / 2; u32 *o = malloc((size_t)nw * nh * 4);
    for (i32 y = 0; y < nh; y++) for (i32 x = 0; x < nw; x++) {
        i32 x0 = 2 * x, x1 = x0 + 1 < w ? x0 + 1 : x0, y0 = 2 * y, y1 = y0 + 1 < h ? y0 + 1 : y0;
        o[y * nw + x] = avg(p[y0 * st + x0], p[y0 * st + x1], p[y1 * st + x0], p[y1 * st + x1]);
    }
    *ow = nw; *oh = nh; return o;
}
static void check(mip_chain_t *m, const u32 *base, i32 w, i32 h, i32 st, u32 level) {
    u32 *ref = NULL; const u32 *p = base; i32 rw = w, rh = h, rs = st;
    for (u32 l = 0; l < level; l++) { i32 nw, nh; u32 *o = half(p, rw, rh, rs, &nw, &nh); free(ref); ref = o; p = o; rw = nw; rh = nh; rs = nw; }
    i32 gw, gh; u32 gs; const u32 *g = mip_level(m, base, w, h, (u32)st, level, &gw, &gh, &gs);
    assert(g && gw == rw && gh == rh);
    for (i32 y = 0; y < rh; y++) assert(!memcmp(g + y * (i32)gs, p + y * rs, (size_t)rw * 4));
    free(ref);
}

int main(void) {
    static const i32 size[][2] = { { 64, 48 }, { 101, 67 }, { 1, 1 }, { 2, 33 }, { 37, 1 }, { 640, 401 } };
    srand(9);
    for (u32 s = 0; s < sizeof size / sizeof *size; s++) {
        i32 w = size[s][0], h = size[s][1], st = w + 5;
        u32 *px = malloc((size_t)st * h * 4);
        for (i32 i = 0; i < st * h; i++) px[i] = (u32)rand() * 2u ^ (u32)rand();
        mip_chain_t m; memset(&m, 0, sizeof m);
        for (u32 l = 0; l <= MIP_LEVELS; l++) check(&m, px, w, h, st, l);
        /* Random edits: only what was named is redone, and every level is right afterwards. */
        for (int n = 0; n < 60; n++) {
            i32 x = rand() % w, y = rand() % h, ew = 1 + rand() % (w - x), eh = 1 + rand() % (h - y);
            for (i32 j = y; j < y + eh; j++) for (i32 i = x; i < x + ew; i++) px[j * st + i] = (u32)rand();
            mip_damage(&m, x, y, ew, eh);
            check(&m, px, w, h, st, (u32)rand() % (MIP_LEVELS + 1));   /* levels not asked for stay marked */
        }
        for (u32 l = 0; l <= MIP_LEVELS; l++) check(&m, px, w, h, st, l);
        mip_free(&m); assert(!mip_bytes(&m)); free(px);
    }
    /* Lazy: nothing is made until asked for, and only the named part is made again. */
    static u32 a[64 * 64]; mip_chain_t m; memset(&m, 0, sizeof m);
    for (u32 i = 0; i < 64 * 64; i++) a[i] = 0x102030;
    i32 w, h; u32 s; assert(!mip_bytes(&m));
    assert(mip_level(&m, a, 64, 64, 64, 0, &w, &h, &s) == a && !mip_bytes(&m));
    const u32 *p = mip_level(&m, a, 64, 64, 64, 1, &w, &h, &s);
    assert(w == 32 && p[0] == 0x102030);
    for (u32 i = 0; i < 64 * 64; i++) a[i] = 0x405060;
    mip_damage(&m, 0, 0, 8, 8);
    p = mip_level(&m, a, 64, 64, 64, 1, &w, &h, &s);
    assert(p[0] == 0x405060 && p[3 * s + 3] == 0x405060 && p[4] == 0x102030 && p[20 * s + 20] == 0x102030);
    static u32 big[90 * 40];                                /* another size starts over */
    p = mip_level(&m, big, 90, 40, 90, 2, &w, &h, &s);
    assert(w == 23 && h == 10 && p[0] == 0);
    mip_free(&m);
    return 0;
}
