/* gui/cscale.c -- see cscale.h. */
#include "cscale.h"

u32 cscale_get(u32 s) { return s ? s : CSCALE_ONE; }

i32 cscale_logical(i32 len, u32 s) {
    i64 l = (i64)len * CSCALE_ONE / cscale_get(s);
    return l < 1 ? 1 : (i32)l;
}

i32 cscale_to_content(i32 origin, i32 p, u32 s) {
    i64 d = (i64)(p - origin) * CSCALE_ONE;
    i64 q = d / cscale_get(s);
    if (d < 0 && q * cscale_get(s) != d) q--;            /* round towards minus: a pixel left of the edge stays outside */
    return origin + (i32)q;
}

u32 cscale_step(u32 s) { return (u32)(((((u64)cscale_get(s) * 120 + 32768) >> 16) * 65536 + 60) / 120); }

u32 cscale_after_resize(u32 s0, i32 w0, i32 w1, bool stretch) {
    u32 s = cscale_get(s0);
    if (!stretch || w0 <= 0 || w1 <= 0) return s;
    u64 n = (u64)s * (u64)w1 / (u64)w0;
    if (n < CSCALE_MIN) n = CSCALE_MIN;
    if (n > CSCALE_MAX) n = CSCALE_MAX;
    if (n > CSCALE_ONE - CSCALE_ONE / 64u && n < CSCALE_ONE + CSCALE_ONE / 64u) n = CSCALE_ONE;   /* home: crisp again */
    return (u32)n;
}
