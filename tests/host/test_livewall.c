/* Backgrounds that move (gui/livewall.c). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "livewall.h"
#define W 480
#define H 270
static u32 a[W * H], b[W * H];
static int luma(u32 p) { return (int)(((p >> 16 & 255) * 54 + (p >> 8 & 255) * 183 + (p & 255) * 19) >> 8); }
static int ch(u32 p, int s) { return (int)(p >> s & 255); }
static double diff(const u32 *p, const u32 *q) {
    double d = 0; for (int i = 0; i < W * H; i++) for (int s = 0; s < 24; s += 8) d += abs(ch(p[i], s) - ch(q[i], s));
    return d / (W * H * 3);
}
int main(void) {
    static const u32 AC[] = { 0x7C8CFF, 0xFF6B4A, 0x2BD9A0, 0xFFFFFF, 0x000000 };
    for (u32 st = 0; st < LIVE_COUNT; st++) {
        assert(livewall_name(st)[0]);
        for (u32 d = 0; d < 2; d++) for (u32 k = 0; k < 5; k++) {
            assert(livewall_draw(a, W, H, st, d, AC[k], 1234567));
            assert(livewall_draw(b, W, H, st, d, AC[k], 1234567));
            assert(!memcmp(a, b, sizeof a));                                   /* the time alone decides */
            /* Text on it can be read: dark is dark, light is light, but for a few bright specks. */
            int out = 0, lo = 255, hi = 0;
            for (int i = 0; i < W * H; i++) { int l = luma(a[i]); out += d ? l > 100 : l < 150; if (l < lo) lo = l; if (l > hi) hi = l; assert(!(a[i] >> 24)); }
            assert(out < W * H / 50);
            if (k < 3) assert(hi - lo > 8);                                    /* there is something to see */
            /* Soft: no steps between neighbours, fireflies aside. */
            if (st != LIVE_FIREFLIES)
                for (int y = 0; y < H; y++) for (int x = 1; x < W; x++) for (int s = 0; s < 24; s += 8) assert(abs(ch(a[y * W + x], s) - ch(a[y * W + x - 1], s)) <= 6);
        }
        /* It moves, slowly: little from one picture to the next, a lot within seconds. Also across the clock's end. */
        static const u32 T[] = { 0, LIVE_T0, 5000000, 0xFFFFFFFFu - 400000u };
        for (u32 i = 0; i < 4; i++) {
            livewall_draw(a, W, H, st, true, AC[0], T[i]); livewall_draw(b, W, H, st, true, AC[0], T[i] + 32);
            double step = diff(a, b); livewall_draw(b, W, H, st, true, AC[0], T[i] + 9000); double far_ = diff(a, b);
            assert(step < 0.6 && far_ > step * 4 && far_ > 0.15);
        }
    }
    /* Any size, nothing written outside. The large still is the moving picture, enlarged. */
    static const int S[][2] = { { 1, 1 }, { 7, 3 }, { 132, 64 }, { 64, 64 }, { 1366, 768 }, { 1920, 1080 } };
    for (u32 i = 0; i < 6; i++) for (u32 st = 0; st < LIVE_COUNT; st++) {
        int w = S[i][0], h = S[i][1]; u32 *p = malloc((size_t)(w * h + 2) * 4); p[0] = p[w * h + 1] = 0xDEADBEEF;
        assert(livewall_still(p + 1, w, h, st, i & 1, AC[0], LIVE_T0));
        assert(p[0] == 0xDEADBEEF && p[w * h + 1] == 0xDEADBEEF);
        if (w == 1920) {
            livewall_draw(a, W, H, st, i & 1, AC[0], LIVE_T0);
            for (int y = 2; y < H - 2; y += 7) for (int x = 2; x < W - 2; x += 5) {
                u32 q = p[1 + (y * 4 + 2) * 1920 + x * 4 + 2];
                int mn = 255, mx = 0; for (int v = 0; v < 2; v++) for (int u = 0; u < 2; u++) { int l = luma(a[(y + v) * W + x + u]); if (l < mn) mn = l; if (l > mx) mx = l; }
                assert(luma(q) >= mn - 2 && luma(q) <= mx + 2);
            }
        }
        free(p);
    }
    assert(!livewall_draw(a, 0, 5, 0, true, 0, 0) && livewall_draw(a, W, H, 99, true, AC[0], 0));

    /* The pace follows the machine, and does not flicker between two. */
    assert(livewall_pace(5000, 32) == 32 && livewall_pace(20000, 32) == 64 && livewall_pace(40000, 64) == 128 && livewall_pace(90000, 32) == 0);
    assert(livewall_pace(11000, 64) == 64 && livewall_pace(8000, 64) == 32 && livewall_pace(24000, 128) == 128 && livewall_pace(15000, 128) == 64);
    assert(livewall_pace(1000, 0) == 0);                                       /* given up stays given up */

    for (u32 st = 0; st < LIVE_COUNT; st++) {
        clock_t t0 = clock(); for (u32 i = 0; i < 100; i++) livewall_draw(a, W, H, st, true, AC[0], i * 32);
        printf("  %s: %.2f ms\n", livewall_name(st), (double)(clock() - t0) * 10.0 / CLOCKS_PER_SEC);
    }
    puts("test_livewall: ok");
    return 0;
}
