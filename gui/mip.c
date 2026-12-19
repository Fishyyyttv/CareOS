/* gui/mip.c -- smaller copies of a window's picture (SSE2; built with FP_CFLAGS). */
#include "mip.h"
#include <emmintrin.h>
#ifdef HOST_TEST
#include <stdlib.h>
#define kmalloc malloc
#define kfree free
#else
void *kmalloc(size_t n);
void  kfree(void *p);
#endif

static inline i32 half(i32 v) { return (v + 1) / 2; }

static u32 mean4(u32 a, u32 b, u32 c, u32 d) {
    u32 rb = (a & 0xFF00FFu) + (b & 0xFF00FFu) + (c & 0xFF00FFu) + (d & 0xFF00FFu) + 0x20002u;
    a >>= 8; b >>= 8; c >>= 8; d >>= 8;
    u32 ag = (a & 0xFF00FFu) + (b & 0xFF00FFu) + (c & 0xFF00FFu) + (d & 0xFF00FFu) + 0x20002u;
    return (rb >> 2 & 0xFF00FFu) | ((ag >> 2 & 0xFF00FFu) << 8);
}

/* out[x0..x1) of one row from the two source rows a and b, sw pixels wide. */
static void halve_row(u32 *out, const u32 *a, const u32 *b, i32 sw, i32 x0, i32 x1) {
    const __m128i zero = _mm_setzero_si128(), two = _mm_set1_epi16(2);
    i32 x = x0, pairs = sw / 2;                          /* an odd last column has no right neighbour */
    for (; x + 2 <= x1 && x + 2 <= pairs; x += 2) {
        __m128i p = _mm_loadu_si128((const __m128i *)(a + 2 * x)), q = _mm_loadu_si128((const __m128i *)(b + 2 * x));
        __m128i l = _mm_add_epi16(_mm_unpacklo_epi8(p, zero), _mm_unpacklo_epi8(q, zero));
        __m128i h = _mm_add_epi16(_mm_unpackhi_epi8(p, zero), _mm_unpackhi_epi8(q, zero));
        __m128i s = _mm_add_epi16(_mm_unpacklo_epi64(l, h), _mm_unpackhi_epi64(l, h));
        s = _mm_srli_epi16(_mm_add_epi16(s, two), 2);
        _mm_storel_epi64((__m128i *)(out + x), _mm_packus_epi16(s, s));
    }
    for (; x < x1; x++) {
        i32 l = 2 * x, r = l + 1 < sw ? l + 1 : l;
        out[x] = mean4(a[l], a[r], b[l], b[r]);
    }
}

static void grow(blit_box_t *d, blit_box_t b) {
    if (d->x0 >= d->x1 || d->y0 >= d->y1) { *d = b; return; }
    if (b.x0 < d->x0) d->x0 = b.x0;
    if (b.y0 < d->y0) d->y0 = b.y0;
    if (b.x1 > d->x1) d->x1 = b.x1;
    if (b.y1 > d->y1) d->y1 = b.y1;
}

void mip_damage(mip_chain_t *m, i32 x, i32 y, i32 w, i32 h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > m->bw) w = m->bw - x;
    if (y + h > m->bh) h = m->bh - y;
    if (w <= 0 || h <= 0) return;
    blit_box_t b = { x, y, x + w, y + h };
    for (u32 l = 0; l < MIP_LEVELS; l++) {
        b.x0 /= 2; b.y0 /= 2; b.x1 = half(b.x1); b.y1 = half(b.y1);
        if (m->px[l]) grow(&m->dirty[l], b);
    }
}

const u32 *mip_level(mip_chain_t *m, const u32 *base, i32 w, i32 h, u32 stride, u32 level,
                     i32 *lw, i32 *lh, u32 *lstride) {
    if (!base || w <= 0 || h <= 0 || level > MIP_LEVELS) return 0;
    if (level && (m->bw != w || m->bh != h)) { mip_free(m); m->bw = w; m->bh = h; }
    const u32 *src = base; i32 sw = w, sh = h; u32 st = stride;
    for (u32 l = 0; l < level; l++) {
        i32 nw = half(sw), nh = half(sh);
        if (!m->px[l]) {
            m->px[l] = (u32 *)kmalloc((size_t)nw * (size_t)nh * 4u);
            if (!m->px[l]) return 0;
            m->dirty[l] = (blit_box_t){ 0, 0, nw, nh };
        }
        blit_box_t d = m->dirty[l];
        for (i32 y = d.y0; y < d.y1; y++) {
            const u32 *a = src + (u64)(u32)(2 * y) * st, *b = 2 * y + 1 < sh ? a + st : a;
            halve_row(m->px[l] + (u64)(u32)y * (u32)nw, a, b, sw, d.x0, d.x1);
        }
        m->dirty[l] = (blit_box_t){ 0, 0, 0, 0 };
        src = m->px[l]; sw = nw; sh = nh; st = (u32)nw;
    }
    if (lw) *lw = sw;
    if (lh) *lh = sh;
    if (lstride) *lstride = st;
    return src;
}

void mip_free(mip_chain_t *m) {
    for (u32 l = 0; l < MIP_LEVELS; l++) {
        if (m->px[l]) kfree(m->px[l]);
        m->px[l] = 0; m->dirty[l] = (blit_box_t){ 0, 0, 0, 0 };
    }
    m->bw = m->bh = 0;
}
size_t mip_bytes(const mip_chain_t *m) {
    size_t n = 0; i32 w = m->bw, h = m->bh;
    for (u32 l = 0; l < MIP_LEVELS; l++) { w = half(w); h = half(h); if (m->px[l]) n += (size_t)w * (size_t)h * 4u; }
    return n;
}
