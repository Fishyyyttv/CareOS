/* gui/scale.c -- smooth scaled copy between 32-bit pixel buffers (pure, SSE2).
 * Built with FP_CFLAGS: the rest of gui/ has no SSE. */
#include "scale.h"
#include "par.h"
#include <emmintrin.h>

/* The two source rows mixed for one destination row, plus a repeat of the last pixel. */
static u32 s_rows[PAR_MAX][SCALE_MAX_W + 4] __attribute__((aligned(16)));
/* s_weight[f]: 256-f for the left pixel's four channels, f for the right one's. */
static __m128i s_weight[256];
static bool s_weight_ready;

/* out = (a*(256-f) + b*f) / 256, rounded, for every channel of n pixels. */
static void mix_rows(u32 *out, const u32 *a, const u32 *b, u32 f, i32 n) {
    const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi16(128);
    const __m128i wa = _mm_set1_epi16((i16)(256u - f)), wb = _mm_set1_epi16((i16)f);
    i32 i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128i pa = _mm_loadu_si128((const __m128i *)(a + i)), pb = _mm_loadu_si128((const __m128i *)(b + i));
        __m128i lo = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(pa, zero), wa),
                                   _mm_mullo_epi16(_mm_unpacklo_epi8(pb, zero), wb));
        __m128i hi = _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(pa, zero), wa),
                                   _mm_mullo_epi16(_mm_unpackhi_epi8(pb, zero), wb));
        lo = _mm_srli_epi16(_mm_add_epi16(lo, half), 8);
        hi = _mm_srli_epi16(_mm_add_epi16(hi, half), 8);
        _mm_storeu_si128((__m128i *)(out + i), _mm_packus_epi16(lo, hi));
    }
    for (; i < n; i++) {
        __m128i p = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((i32)a[i]), zero), wa),
                                  _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((i32)b[i]), zero), wb));
        p = _mm_srli_epi16(_mm_add_epi16(p, half), 8);
        out[i] = (u32)_mm_cvtsi128_si32(_mm_packus_epi16(p, p));
    }
}

/* row[u] and its right neighbour, weighted by u's fraction, in eight 16-bit lanes. */
static inline __m128i weigh(const u32 *row, u32 u) {
    __m128i p = _mm_loadl_epi64((const __m128i *)(row + (u >> 16)));
    return _mm_mullo_epi16(_mm_unpacklo_epi8(p, _mm_setzero_si128()), s_weight[(u >> 8) & 255u]);
}
static inline __m128i sum_pair(__m128i a, __m128i b) {
    __m128i s = _mm_add_epi16(_mm_unpacklo_epi64(a, b), _mm_unpackhi_epi64(a, b));
    return _mm_srli_epi16(_mm_add_epi16(s, _mm_set1_epi16(128)), 8);
}
static void filter_row(u32 *out, const u32 *row, u32 u, u32 du, i32 n) {
    i32 i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128i a = weigh(row, u), b = weigh(row, u + du);
        __m128i c = weigh(row, u + du * 2u), d = weigh(row, u + du * 3u);
        _mm_storeu_si128((__m128i *)(out + i), _mm_packus_epi16(sum_pair(a, b), sum_pair(c, d)));
        u += du * 4u;
    }
    for (; i < n; i++, u += du) {
        __m128i p = weigh(row, u);
        p = sum_pair(p, p);
        out[i] = (u32)_mm_cvtsi128_si32(_mm_packus_epi16(p, p));
    }
}

bool scale_bilinear(u32 *dst, u32 dst_stride, blit_box_t b, const u32 *src, i32 sw, i32 sh,
                    u32 src_stride, i64 u0, i64 v0, u32 du, u32 dv) {
    if (b.x1 <= b.x0 || b.y1 <= b.y0 || sw <= 0 || sh <= 0 || sw > SCALE_MAX_W || !du) return false;
    if (!s_weight_ready) {
        for (i32 f = 0; f < 256; f++) {
            i16 l = (i16)(256 - f), r = (i16)f;
            s_weight[f] = _mm_set_epi16(r, r, r, r, l, l, l, l);
        }
        __asm__ volatile ("" ::: "memory");
        s_weight_ready = true;
    }
    u32 *s_row = s_rows[par_me()];
    /* The box splits into pixels left of the source, across it, and right of it. */
    i64 u = u0 + (i64)b.x0 * du, umax = (i64)(sw - 1) << 16, vmax = (i64)(sh - 1) << 16;
    i32 n = b.x1 - b.x0, left = 0, mid = 0;
    if (u < 0) { i64 k = (-u + du - 1) / du; left = k < n ? (i32)k : n; u += (i64)left * du; }
    if (left < n && u <= umax) { i64 k = (umax - u) / du + 1; mid = k < n - left ? (i32)k : n - left; }
    i32 right = n - left - mid;
    /* Source columns the middle part reads, and whether it lands on whole pixels. */
    i32 c0 = mid ? (i32)(u >> 16) : 0, c1 = mid ? (i32)((u + (i64)(mid - 1) * du) >> 16) + 1 : 0;
    if (c1 > sw - 1) c1 = sw - 1;
    bool whole = du == 65536u && ((u >> 8) & 255) == 0;

    for (i32 y = b.y0; y < b.y1; y++) {
        i64 v = v0 + (i64)y * dv;
        if (v < 0) v = 0;
        if (v > vmax) v = vmax;
        i32 y0 = (i32)(v >> 16);
        u32 fy = (u32)(v >> 8) & 255u;
        const u32 *a = src + (u64)(u32)y0 * src_stride;
        const u32 *r2 = y0 + 1 < sh ? a + src_stride : a;
        u32 *out = dst + (u64)(u32)y * dst_stride + (u32)b.x0;
        if (left || right) {
            u32 e;
            mix_rows(&e, a, r2, fy, 1);
            for (i32 i = 0; i < left; i++) out[i] = e;
            mix_rows(&e, a + sw - 1, r2 + sw - 1, fy, 1);
            for (i32 i = 0; i < right; i++) out[left + mid + i] = e;
        }
        if (!mid) continue;
        if (whole && !fy) { kmemcpy(out + left, a + c0, (size_t)mid * 4u); continue; }
        if (fy) mix_rows(s_row + c0, a + c0, r2 + c0, fy, c1 - c0 + 1);
        else kmemcpy(s_row + c0, a + c0, (size_t)(c1 - c0 + 1) * 4u);
        if (whole) { kmemcpy(out + left, s_row + c0, (size_t)mid * 4u); continue; }
        s_row[c1 + 1] = s_row[c1];
        filter_row(out + left, s_row, (u32)u, du, mid);
    }
    return true;
}

bool scale_smooth(u32 *dst, u32 dst_stride, blit_box_t b, const u32 *src, i32 sw, i32 sh,
                  u32 src_stride, i64 u0, i64 v0, u32 du, u32 dv) {
    static u32 s_twices[PAR_MAX][2][SCALE_MAX_W] __attribute__((aligned(16)));
    u32 (*s_twice)[SCALE_MAX_W] = s_twices[par_me()];
    const __m128i zero = _mm_setzero_si128(), two = _mm_set1_epi16(2);
    i32 w = b.x1 - b.x0;
    if (w <= 0 || b.y1 <= b.y0 || w > SCALE_MAX_W / 2 || du < 2) return false;
    blit_box_t t = { 0, 0, w * 2, 2 };
    i64 u = u0 + (i64)b.x0 * du - du / 4u;
    for (i32 y = b.y0; y < b.y1; y++) {
        if (!scale_bilinear(s_twice[0], SCALE_MAX_W, t, src, sw, sh, src_stride, u,
                            v0 + (i64)y * dv - dv / 4u, du / 2u, dv / 2u)) return false;
        u32 *out = dst + (u64)(u32)y * dst_stride + (u32)b.x0;
        for (i32 x = 0; x < w; x++) {
            __m128i p = _mm_loadl_epi64((const __m128i *)(s_twice[0] + 2 * x));
            __m128i q = _mm_loadl_epi64((const __m128i *)(s_twice[1] + 2 * x));
            __m128i s = _mm_add_epi16(_mm_unpacklo_epi8(p, zero), _mm_unpacklo_epi8(q, zero));
            s = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(s, _mm_unpackhi_epi64(s, s)), two), 2);
            out[x] = (u32)_mm_cvtsi128_si32(_mm_packus_epi16(s, s));
        }
    }
    return true;
}
