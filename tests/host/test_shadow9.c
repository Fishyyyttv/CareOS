/* tests/host/test_shadow9.c -- one shadow tile stretched around any window. */
#include "shadow9.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static shadow9_t t;
static u8 row[4096], prev[4096], part[4096];

int main(void) {
    static const i32 cfg[][2] = { { 12, 20 }, { 12, 40 }, { 0, 9 }, { 18, 60 } };
    for (u32 c = 0; c < 4; c++) {
        i32 r = cfg[c][0], reach = cfg[c][1];
        u16 *s = malloc(shadow9_scratch(r, reach));
        assert(shadow9_make(&t, r, reach, s)); free(s);
        assert(t.reach == reach && t.n <= SHADOW9_MAX);
        /* Grows from nothing at the rim to full in the middle, the same both ways. */
        for (i32 y = 0; y < t.n; y++) for (i32 x = 0; x < t.n; x++) {
            assert(abs((int)t.a[y * t.n + x] - (int)t.a[x * t.n + y]) <= 1);
            if (x) assert(t.a[y * t.n + x] + 1 >= t.a[y * t.n + x - 1]);
        }
        assert(t.a[0] == 0 && t.a[t.n * t.n - 1] >= 253);
        assert(t.a[(t.n - 1) * t.n] < 6);
        i32 edge = t.a[(t.n - 1) * t.n + reach];                  /* half strength at the body's edge */
        assert(edge > 112 && edge < 144);

        i32 w = 600, h = 400;
        for (i32 y = 0; y < h; y++) {
            shadow9_row(&t, w, h, y, 65536, 255, 0, w, row);
            for (i32 x = 0; x < w; x++) {
                assert(row[x] == row[w - 1 - x]);
                i32 i = x < w - 1 - x ? x : w - 1 - x, j = y < h - 1 - y ? y : h - 1 - y;
                if (i >= t.n) i = t.n - 1;
                if (j >= t.n) j = t.n - 1;
                assert(abs((int)row[x] - (int)t.a[j * t.n + i]) <= 1);
            }
            i32 f = shadow9_flat(&t, 65536);
            if (y > f && y < h - f) assert(!memcmp(row, prev, (size_t)w));
            memcpy(prev, row, (size_t)w);
            i32 x0 = rand() % w, x1 = x0 + rand() % (w - x0 + 1);
            memset(part, 7, sizeof part);
            shadow9_row(&t, w, h, y, 65536, 255, x0, x1, part);
            assert(!memcmp(part, row + x0, (size_t)(x1 - x0)) && part[x1 - x0] == 7);
        }
        /* Half size: the same shape. Strength scales it. Tiny windows do not read outside. */
        for (i32 y = 0; y < h / 2; y++) {
            u8 big[4096];
            shadow9_row(&t, w, h, 2 * y, 65536, 255, 0, w, big);
            shadow9_row(&t, w / 2, h / 2, y, 131072, 255, 0, w / 2, row);
            shadow9_row(&t, w / 2, h / 2, y, 131072, 100, 0, w / 2, part);
            for (i32 x = 0; x < w / 2; x++) {
                assert(abs((int)row[x] - (int)big[2 * x]) <= 24);
                assert(abs((int)part[x] - (int)row[x] * 100 / 255) <= 1);
            }
        }
        for (i32 z = 1; z < 30; z++) for (i32 y = 0; y < z; y++) shadow9_row(&t, z, z, y, 1u << 20, 255, 0, z, row);
    }
    u16 dummy;
    assert(!shadow9_make(&t, 12, SHADOW9_MAX, &dummy));
    puts("shadow9 OK");
    return 0;
}
