/* gui/shadow9.c -- one soft shadow, stretched around any window (see shadow9.h). */
#include "shadow9.h"

static i32 quarter(i32 r, i32 reach) { return r + 2 * reach; }
size_t shadow9_scratch(i32 r, i32 reach) {
    size_t s = 2u * (size_t)quarter(r, reach);
    return (s * s + s) * sizeof(u16);
}

/* Box blur of n values, d apart, nothing outside them; line holds n. */
static void box(u16 *p, i32 n, i32 d, i32 rad, u16 *line) {
    u32 sum = 0, size = 2u * (u32)rad + 1u;
    for (i32 i = 0; i < n; i++) line[i] = p[i * d];
    for (i32 i = 0; i < rad && i < n; i++) sum += line[i];
    for (i32 i = 0; i < n; i++) {
        if (i + rad < n) sum += line[i + rad];
        if (i - rad - 1 >= 0) sum -= line[i - rad - 1];
        p[i * d] = (u16)((sum + size / 2u) / size);
    }
}

bool shadow9_make(shadow9_t *t, i32 r, i32 reach, u16 *scratch) {
    i32 n = quarter(r, reach), s = 2 * n;
    if (r < 0 || reach < 1 || n > SHADOW9_MAX || !scratch) return false;
    u16 *line = scratch + (size_t)s * (size_t)s;
    for (i32 y = 0; y < s; y++) for (i32 x = 0; x < s; x++) {        /* the body, 255 * 256 strong */
        i32 i = (x < s - 1 - x ? x : s - 1 - x) - reach, j = (y < s - 1 - y ? y : s - 1 - y) - reach;
        bool in = i >= 0 && j >= 0;
        if (in && i < r && j < r) { i32 dx = 2 * (r - i) - 1, dy = 2 * (r - j) - 1; in = dx * dx + dy * dy <= 4 * r * r; }
        scratch[y * s + x] = in ? 65280u : 0u;
    }
    i32 rad = reach / 3;                                             /* three boxes reach this far: ~Gaussian */
    for (i32 pass = 0; pass < 3 && rad > 0; pass++) {
        for (i32 y = 0; y < s; y++) box(scratch + y * s, s, 1, rad, line);
        for (i32 x = 0; x < s; x++) box(scratch + x, s, s, rad, line);
    }
    t->n = n; t->reach = reach;
    for (i32 y = 0; y < n; y++) for (i32 x = 0; x < n; x++) t->a[y * n + x] = (u8)((scratch[y * s + x] + 128u) >> 8);
    return true;
}

/* Where a pixel d from the rim samples the tile, Q16. */
static i32 at(const shadow9_t *t, i32 d, u32 step) {
    i64 p = (i64)d * step + (step >> 1) - 32768, last = (i64)(t->n - 1) << 16;
    return (i32)(p < 0 ? 0 : p > last ? last : p);
}
i32 shadow9_flat(const shadow9_t *t, u32 step) {
    i64 need = ((i64)(t->n - 1) << 16) + 32768 - (step >> 1);
    return need <= 0 ? 0 : (i32)((need + step - 1) / step);
}

void shadow9_row(const shadow9_t *t, i32 w, i32 h, i32 row, u32 step, u8 strength, i32 x0, i32 x1, u8 *out) {
    i32 v = at(t, row < h - 1 - row ? row : h - 1 - row, step), flat = shadow9_flat(t, step);
    u32 f = (u32)v & 0xFFFFu, n = (u32)t->n, j = (u32)v >> 16;
    const u8 *a = t->a + j * n, *b = j + 1 < n ? a + n : a;
    u32 mid = 0; bool have = false;
    for (i32 x = x0; x < x1; x++) {
        i32 d = x < w - 1 - x ? x : w - 1 - x;
        if (d >= flat && have) {                                     /* the stretched part */
            i32 end = w - flat < x1 ? w - flat : x1;
            for (; x < end; x++) out[x - x0] = (u8)mid;
            x--; have = false;
            continue;
        }
        u32 u = (u32)at(t, d, step), i = u >> 16, g = (u & 0xFFFFu) >> 8, fy = f >> 8, i1 = i + 1 < n ? i + 1 : i;
        u32 p = (a[i] * (256u - g) + a[i1] * g) * (256u - fy) + (b[i] * (256u - g) + b[i1] * g) * fy;   /* Q16 */
        mid = ((p >> 8) * strength + 32640u) / 65280u;
        out[x - x0] = (u8)mid;
        have = d >= flat;
    }
}
