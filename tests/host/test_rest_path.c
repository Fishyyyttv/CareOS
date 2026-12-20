/* The rest screen's clock path and fade (gui/rest_path.c). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "rest_path.h"

int main(void) {
    const i32 W = 1920, H = 1080, BW = 700, BH = 260;
    i32 x0, y0, px, py, minx = W, maxx = 0, miny = H, maxy = 0;
    rest_place(0, W, H, BW, BH, false, &x0, &y0);
    /* It starts near the middle. */
    assert(abs(x0 + BW / 2 - W / 2) < W / 8 && abs(y0 + BH / 2 - H / 2) < H / 8);
    px = x0; py = y0;
    for (u32 ms = 0; ms < 3600000u; ms += 33) {
        i32 x, y; rest_place(ms, W, H, BW, BH, false, &x, &y);
        assert(x >= 0 && y >= 0 && x + BW <= W && y + BH <= H);            /* always whole on the screen */
        assert(abs(x - px) <= 2 && abs(y - py) <= 2);                      /* slow: under 2 px a frame */
        if (x < minx) minx = x; if (x > maxx) maxx = x;
        if (y < miny) miny = y; if (y > maxy) maxy = y;
        px = x; py = y;
    }
    assert(maxx - minx > W / 5 && maxy - miny > H / 6);                    /* it does wander */
    /* Still: the same place for a minute, then a small step. */
    i32 a, b, c, d;
    rest_place(1000, W, H, BW, BH, true, &a, &b);
    rest_place(59000, W, H, BW, BH, true, &c, &d);
    assert(a == c && b == d);
    rest_place(61000, W, H, BW, BH, true, &c, &d);
    assert((a != c || b != d) && abs(a - c) < 80 && abs(b - d) < 80);
    for (u32 m = 0; m < 600; m++) { rest_place(m * 60000u, W, H, BW, BH, true, &c, &d); assert(c >= 0 && d >= 0 && c + BW <= W && d + BH <= H); }
    /* A box larger than the screen: pinned to the corner, never negative. */
    rest_place(5000, 300, 200, BW, BH, false, &c, &d);
    assert(c == 0 && d == 0);
    /* The fade. */
    assert(rest_fade(0, false) == 0 && rest_fade(REST_FADE_MS, false) == 255 && rest_fade(999999, false) == 255);
    u32 last = 0;
    for (u32 ms = 0; ms <= REST_FADE_MS; ms += 10) { u32 f = rest_fade(ms, false); assert(f >= last && f <= 255); last = f; }
    assert(rest_fade(REST_FADE_MS / 2, false) > 60 && rest_fade(REST_FADE_MS / 2, false) < 200);
    assert(rest_fade(0, true) == 255);                                     /* Reduce motion: no fade */
    puts("test_rest_path: ok");
    return 0;
}
