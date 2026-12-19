#include "pure.h"
#include "scale.h"
#include <assert.h>

/* The plain version the fast one must match bit for bit: vertical then
 * horizontal, 8-bit weights, rounded, source clamped at its edges. */
static u32 ref_px(const u32 *src, i32 sw, i32 sh, u32 st, i64 u, i64 v) {
    i64 umax = (i64)(sw - 1) << 16, vmax = (i64)(sh - 1) << 16;
    if (u < 0) u = 0;
    if (u > umax) u = umax;
    if (v < 0) v = 0;
    if (v > vmax) v = vmax;
    i32 x0 = (i32)(u >> 16), y0 = (i32)(v >> 16);
    i32 x1 = x0 + 1 < sw ? x0 + 1 : x0, y1 = y0 + 1 < sh ? y0 + 1 : y0;
    u32 fx = (u32)(u >> 8) & 255u, fy = (u32)(v >> 8) & 255u, out = 0;
    for (int s = 0; s < 32; s += 8) {
        u32 a = (src[(u32)y0 * st + (u32)x0] >> s) & 255u, b = (src[(u32)y0 * st + (u32)x1] >> s) & 255u;
        u32 c = (src[(u32)y1 * st + (u32)x0] >> s) & 255u, d = (src[(u32)y1 * st + (u32)x1] >> s) & 255u;
        u32 l = (a * (256u - fy) + c * fy + 128u) >> 8, r = (b * (256u - fy) + d * fy + 128u) >> 8;
        out |= ((l * (256u - fx) + r * fx + 128u) >> 8) << s;
    }
    return out;
}
static u32 s_seed = 1;
static u32 rnd(void) { s_seed = s_seed * 1664525u + 1013904223u; return s_seed ^ (s_seed >> 15); }

static void check(i32 sw, i32 sh, u32 st, blit_box_t b, i64 u0, i64 v0, u32 du, u32 dv) {
    /* Exact-size heap buffers: the sanitizer catches any read past the source. */
    size_t n = (size_t)st * (size_t)(sh - 1) + (size_t)sw;
    u32 *src = malloc(n * 4);
    for (size_t i = 0; i < n; i++) src[i] = rnd() * 2654435761u;
    u32 ds = (u32)b.x1 + 3u;
    size_t dn = (size_t)ds * (size_t)(b.y1 + 1);
    u32 *dst = malloc(dn * 4);
    for (size_t i = 0; i < dn; i++) dst[i] = 0xDEADBEEFu;
    scale_bilinear(dst, ds, b, src, sw, sh, st, u0, v0, du, dv);
    for (i32 y = 0; y <= b.y1; y++)
        for (i32 x = 0; x < (i32)ds; x++) {
            u32 got = dst[(u32)y * ds + (u32)x], want = 0xDEADBEEFu;
            if (x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1)
                want = ref_px(src, sw, sh, st, u0 + (i64)x * du, v0 + (i64)y * dv);
            if (got != want) {
                printf("%dx%d at %d,%d: got %08x want %08x\n", sw, sh, x, y, got, want);
                assert(0);
            }
        }
    free(src); free(dst);
}
static void test_one_to_one_is_a_copy(void) {
    check(40, 20, 40, (blit_box_t){0, 0, 40, 20}, 0, 0, 65536, 65536);
    check(40, 20, 40, (blit_box_t){5, 3, 30, 17}, -(5 << 16), -(3 << 16), 65536, 65536);
}
static void test_zoomed_out_and_in(void) {
    check(64, 48, 64, (blit_box_t){0, 0, 48, 36}, 10923, 10923, 87381, 87381);     /* 0.75 */
    check(64, 48, 70, (blit_box_t){2, 1, 100, 70}, -9000, -7000, 40000, 40000);    /* enlarged, padded rows */
}
static void test_clamps_past_every_edge(void) {
    check(16, 16, 16, (blit_box_t){0, 0, 40, 40}, -(10 << 16) + 77, -(9 << 16) + 99, 60000, 61000);
}
static void test_tiny_sources(void) {
    check(1, 1, 1, (blit_box_t){0, 0, 9, 9}, 500, 500, 30000, 30000);
    check(1, 7, 3, (blit_box_t){0, 0, 5, 9}, 0, 0, 50000, 50000);
    check(7, 1, 7, (blit_box_t){0, 0, 9, 3}, 0, 0, 50000, 50000);
}
static void test_random(void) {
    for (int i = 0; i < 400; i++) {
        i32 sw = 1 + (i32)(rnd() % 90), sh = 1 + (i32)(rnd() % 60);
        blit_box_t b; b.x0 = (i32)(rnd() % 9); b.y0 = (i32)(rnd() % 9);
        b.x1 = b.x0 + 1 + (i32)(rnd() % 70); b.y1 = b.y0 + 1 + (i32)(rnd() % 40);
        check(sw, sh, (u32)sw + rnd() % 5, b, (i64)(rnd() % 4000000) - 1000000, (i64)(rnd() % 4000000) - 1000000,
              8192 + rnd() % 200000, 8192 + rnd() % 200000);
    }
}
static void test_empty_box_writes_nothing(void) {
    u32 s = 5, d = 7;
    scale_bilinear(&d, 1, (blit_box_t){0, 0, 0, 1}, &s, 1, 1, 1, 0, 0, 65536, 65536);
    scale_bilinear(&d, 1, (blit_box_t){0, 0, 1, 1}, &s, 0, 1, 1, 0, 0, 65536, 65536);
    assert(d == 7);
}
/* One source row is mixed in a fixed buffer, so the width it accepts is capped. */
static void test_too_wide_is_refused(void) {
    u32 d = 7; static u32 s[SCALE_MAX_W + 1];
    assert(!scale_bilinear(&d, 1, (blit_box_t){0, 0, 1, 1}, s, SCALE_MAX_W + 1, 1, SCALE_MAX_W + 1, 0, 0, 65536, 65536));
    assert(d == 7);
}
/* The settled-canvas quality: the mean of four filtered samples inside each pixel. */
static void test_smooth(void) {
    for (int i = 0; i < 200; i++) {
        i32 sw = 2 + (i32)(rnd() % 80), sh = 2 + (i32)(rnd() % 60), w = 1 + (i32)(rnd() % 60), h = 1 + (i32)(rnd() % 40);
        u32 *s = malloc((size_t)sw * sh * 4), *d = calloc((size_t)(w + 3) * (h + 2), 4), *t = malloc((size_t)w * h * 16);
        for (i32 k = 0; k < sw * sh; k++) s[k] = rnd();
        u32 du = (40000 + rnd() % 90000) & ~3u, dv = (40000 + rnd() % 90000) & ~3u;
        i64 u0 = (i64)(rnd() % 900000) - 400000, v0 = (i64)(rnd() % 900000) - 400000;
        blit_box_t b = { 3, 2, 3 + w, 2 + h };
        assert(scale_smooth(d, (u32)w + 3, b, s, sw, sh, (u32)sw, u0, v0, du, dv));
        assert(scale_bilinear(t, (u32)w * 2, (blit_box_t){0, 0, w * 2, h * 2}, s, sw, sh, (u32)sw,
                              u0 + 3 * (i64)du - du / 4, v0 + 2 * (i64)dv - dv / 4, du / 2, dv / 2));
        for (i32 y = 0; y < h; y++) for (i32 x = 0; x < w; x++) for (int c = 0; c < 32; c += 8) {
            u32 *q = t + (y * 2) * (w * 2) + x * 2, sum = 2;
            sum += (q[0] >> c & 255) + (q[1] >> c & 255) + (q[w * 2] >> c & 255) + (q[w * 2 + 1] >> c & 255);
            assert((d[(y + 2) * (w + 3) + x + 3] >> c & 255) == sum / 4);
        }
        for (i32 k = 0; k < 2 * (w + 3) + 3; k++) assert(!d[k]);        /* nothing outside the box */
        free(s); free(d); free(t);
    }
    u32 one = 1, out = 7;
    assert(!scale_smooth(&out, 1, (blit_box_t){0, 0, SCALE_MAX_W, 1}, &one, 1, 1, 1, 0, 0, 65536, 65536) && out == 7);
}
int main(void) {
    test_one_to_one_is_a_copy(); test_zoomed_out_and_in(); test_clamps_past_every_edge();
    test_tiny_sources(); test_random(); test_empty_box_writes_nothing(); test_too_wide_is_refused();
    test_smooth();
    puts("scale OK"); return 0;
}
