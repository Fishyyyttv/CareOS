/* gui/aa.c -- anti-aliased corner coverage (pure; host-tested). */
#include "aa.h"

static u32 isqrt32(u32 v) {
    u32 r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

u8 aa_disc_cov(i32 r8, i32 dx2, i32 dy2) {
    /* d in Q8 = sqrt(dx^2 + dy^2) * 256 = sqrt(dx2^2 + dy2^2) * 128 */
    u32 q = (u32)(dx2 * dx2 + dy2 * dy2);
    i32 d8 = (i32)isqrt32(q * 16384u);
    i32 c = r8 - d8 + 128;                     /* clamp(r - d + 0.5) in Q8 */
    if (c <= 0) return 0;
    if (c >= 256) return 255;
    return (u8)(c * 255 / 256);
}

void aa_corner_fill(i32 r, u8 *out) {
    if (r <= 0) return;
    for (i32 j = 0; j < r; j++)
        for (i32 i = 0; i < r; i++)
            out[j * r + i] = aa_disc_cov(r * 256, 2 * r - 2 * i - 1, 2 * r - 2 * j - 1);
}

void aa_ring_fill(i32 r, u8 *out) {
    if (r <= 0) return;
    for (i32 j = 0; j < r; j++)
        for (i32 i = 0; i < r; i++) {
            i32 dx2 = 2 * r - 2 * i - 1, dy2 = 2 * r - 2 * j - 1;
            i32 o = aa_disc_cov(r * 256, dx2, dy2), n = aa_disc_cov((r - 1) * 256, dx2, dy2);
            out[j * r + i] = (u8)(o > n ? o - n : 0);
        }
}
