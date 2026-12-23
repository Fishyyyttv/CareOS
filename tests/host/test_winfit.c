#include "pure.h"
#include "winfit.h"
#include <assert.h>

static bool in(fit_t r, fit_t o) { return r.x >= o.x && r.y >= o.y && r.x + r.w <= o.x + o.w && r.y + r.h <= o.y + o.h; }
static bool same(fit_t a, fit_t b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

int main(void) {
    fit_t big = { 68, 64, 1852, 944 }, small = { 68, 64, 1212, 584 };
    fit_t r = { 300, 200, 900, 500 };
    assert(same(fit_inside(r, big), r));                                    /* what fits is left alone */
    for (i32 x = -3000; x <= 3000; x += 333) for (i32 y = -2000; y <= 2000; y += 222) for (i32 w = 100; w < 2600; w += 499) {
        fit_t a = { x, y, w, w * 2 / 3 };
        assert(in(fit_inside(a, big), big) && in(fit_inside(a, small), small));
        fit_t b = fit_reachable(a, big, 40, 120);
        assert(b.w == a.w && b.h == a.h);                                   /* never resized */
        assert(b.y >= big.y && b.y + 40 <= big.y + big.h);                  /* the title bar can be seen */
        i32 l = b.x > big.x ? b.x : big.x, e = b.x + b.w < big.x + big.w ? b.x + b.w : big.x + big.w;
        assert(e - l >= (w < 120 ? w : 120));                               /* and taken hold of */
        assert(same(fit_reachable(b, big, 40, 120), b));
        assert(in(fit_moved(a, big, small), small));
    }
    assert(same(fit_reachable(r, big, 40, 120), r));
    /* A glide always arrives, however fast the frames come and from wherever. */
    for (i32 share = 1; share <= 256; share += 5) for (i32 from = -40; from <= 1900; from += 7) {
        i32 at = from, n = 0; while (at != 0 && n++ < 6000) at += fit_glide(-at, share);
        assert(at == 0);
    }
    assert(fit_glide(6, 40) > 0 && fit_glide(-6, 40) < 0 && fit_glide(0, 40) == 0 && fit_glide(1000, 128) == 500);
    /* A smaller screen and back: where it was, if it fitted. */
    fit_t s = { 100, 100, 700, 400 };
    assert(same(fit_moved(fit_moved(s, big, small), small, big), s));
    return 0;
}
