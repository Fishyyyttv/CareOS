/* gui/frost.c -- the glass look's pixel work (SSE2; built with FP_CFLAGS). */
#include "frost.h"
#include "glass.h"
#include "mip.h"
#include "scale.h"
#include <emmintrin.h>
#ifdef HOST_TEST
#include <stdlib.h>
#define kmalloc malloc
#define kfree free
#else
void *kmalloc(size_t n);
void  kfree(void *p);
#endif

#define FROST_SIGMA 36u          /* blur of the wallpaper at full strength (1000), in screen pixels */

/* x / 255, rounded, for 16-bit lanes up to 255 * 255. */
static inline __m128i div255(__m128i x) {
    x = _mm_add_epi16(x, _mm_set1_epi16(128));
    return _mm_srli_epi16(_mm_add_epi16(x, _mm_srli_epi16(x, 8)), 8);
}
static inline __m128i mul255(__m128i px, __m128i lo, __m128i hi) {       /* bytes of px times lo / hi lanes */
    const __m128i z = _mm_setzero_si128();
    return _mm_packus_epi16(div255(_mm_mullo_epi16(_mm_unpacklo_epi8(px, z), lo)),
                            div255(_mm_mullo_epi16(_mm_unpackhi_epi8(px, z), hi)));
}
static inline __m128i load(const void *p) { return _mm_loadu_si128((const __m128i *)p); }
static inline void store(void *p, __m128i v) { _mm_storeu_si128((__m128i *)p, v); }

/* Run f on whole groups of four and once more on a copy of the last few. */
#define FOURS(n, GROUP, REST) do { u32 i_ = 0; \
    for (; i_ + 4 <= (n); i_ += 4) { GROUP(i_) } \
    if (i_ < (n)) { u32 k_ = (n) - i_; REST(i_, k_) } } while (0)

void frost_key(u32 *px, u32 n, const u32 key[FROST_KEYS], u8 alpha) {
    const __m128i rgb = _mm_set1_epi32(0x00FFFFFF), solid = _mm_set1_epi32((int)0xFF000000u);
    __m128i k[FROST_KEYS], to[FROST_KEYS];
    for (u32 j = 0; j < FROST_KEYS; j++) {
        u32 o = (u32)alpha << 24;
        for (u32 s = 0; s < 24; s += 8) o |= (((key[j] >> s & 255u) * alpha + 127u) / 255u) << s;
        k[j] = _mm_set1_epi32((int)(key[j] & 0xFFFFFFu)); to[j] = _mm_set1_epi32((int)o);
    }
    #define KEY4(p) ({ __m128i c_ = _mm_and_si128(p, rgb), hit_ = _mm_setzero_si128(), out_ = hit_; \
        for (u32 j_ = 0; j_ < FROST_KEYS; j_++) { __m128i m_ = _mm_cmpeq_epi32(c_, k[j_]); \
            hit_ = _mm_or_si128(hit_, m_); out_ = _mm_or_si128(out_, _mm_and_si128(m_, to[j_])); } \
        _mm_or_si128(out_, _mm_andnot_si128(hit_, _mm_or_si128(c_, solid))); })
    #define G(i) store(px + i, KEY4(load(px + i)));
    #define R(i, m) u32 t_[4] = { 0 }; __builtin_memcpy(t_, px + i, m * 4u); store(t_, KEY4(load(t_))); __builtin_memcpy(px + i, t_, m * 4u);
    FOURS(n, G, R);
    #undef G
    #undef R
}

static inline __m128i under4(__m128i p, __m128i u) {
    const __m128i ff = _mm_set1_epi16(255), z = _mm_setzero_si128();
    __m128i a = _mm_srli_epi32(p, 24);                                  /* alpha into all four bytes */
    a = _mm_or_si128(a, _mm_slli_epi32(a, 16)); a = _mm_or_si128(a, _mm_slli_epi32(a, 8));
    return _mm_adds_epu8(p, mul255(u, _mm_sub_epi16(ff, _mm_unpacklo_epi8(a, z)), _mm_sub_epi16(ff, _mm_unpackhi_epi8(a, z))));
}
void frost_under(u32 *px, const u32 *under, u32 n) {
    const __m128i solid = _mm_set1_epi32((int)0xFF000000u);
    #define G(i) __m128i p_ = load(px + i); \
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(p_, solid), solid)) != 0xFFFF) store(px + i, under4(p_, load(under + i)));
    #define R(i, m) u32 t_[4] = { 0 }, v_[4] = { 0 }; __builtin_memcpy(t_, px + i, m * 4u); __builtin_memcpy(v_, under + i, m * 4u); \
        store(t_, under4(load(t_), load(v_))); __builtin_memcpy(px + i, t_, m * 4u);
    FOURS(n, G, R);
    #undef G
    #undef R
}

void frost_fill(u32 *px, const u32 *under, u32 n, u32 tint, u8 alpha) {
    const __m128i z = _mm_setzero_si128(), inv = _mm_set1_epi16((short)(255 - alpha));
    const __m128i t = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_set1_epi32((int)tint), z), _mm_set1_epi16(alpha));
    #define FILL4(u) ({ __m128i u_ = u; _mm_packus_epi16( \
        div255(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(u_, z), inv), t)), \
        div255(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(u_, z), inv), t))); })
    #define G(i) store(px + i, FILL4(load(under + i)));
    #define R(i, m) u32 v_[4] = { 0 }; __builtin_memcpy(v_, under + i, m * 4u); store(v_, FILL4(load(v_))); __builtin_memcpy(px + i, v_, m * 4u);
    FOURS(n, G, R);
    #undef G
    #undef R
}

void frost_darken(u32 *px, const u8 *a, u32 n) {
    const __m128i z = _mm_setzero_si128(), ff = _mm_set1_epi16(255);
    #define DARK4(p, av) ({ __m128i a_ = _mm_cvtsi32_si128((int)(av)); a_ = _mm_unpacklo_epi8(a_, a_); a_ = _mm_unpacklo_epi16(a_, a_); \
        mul255(p, _mm_sub_epi16(ff, _mm_unpacklo_epi8(a_, z)), _mm_sub_epi16(ff, _mm_unpackhi_epi8(a_, z))); })
    #define G(i) u32 v_; __builtin_memcpy(&v_, a + i, 4); if (v_) store(px + i, DARK4(load(px + i), v_));
    #define R(i, m) u32 v_ = 0, t_[4] = { 0 }; __builtin_memcpy(&v_, a + i, m); __builtin_memcpy(t_, px + i, m * 4u); \
        store(t_, DARK4(load(t_), v_)); __builtin_memcpy(px + i, t_, m * 4u);
    FOURS(n, G, R);
    #undef G
    #undef R
}

/* Bring a pixel's brightness into lo..hi: darker keeps the hue, lighter goes towards white. */
static u32 tame(u32 p, u32 lo, u32 hi) {
    u32 l = frost_luma(p), o = p & 0xFF000000u;
    if (l >= lo && l <= hi) return p;
    for (u32 s = 0; s < 24; s += 8) {
        u32 c = p >> s & 255u;
        c = l > hi ? c * hi / l : c + (255u - c) * (lo - l) / (255u - l);
        o |= c << s;
    }
    return o;
}

bool frost_blur(u32 *dst, const u32 *src, i32 w, i32 h, u8 lo, u8 hi, u32 strength) {
    u32 sigma = (FROST_SIGMA / 4u * (strength > 1000 ? 1000 : strength) + 500u) / 1000u;
    if (!sigma) {                                           /* no blur: the picture itself, as sharp as it is */
        for (i32 i = 0; i < w * h; i++) dst[i] = tame(src[i], lo, hi);
        return true;
    }
    mip_chain_t m;
    __builtin_memset(&m, 0, sizeof m);
    i32 qw = 0, qh = 0; u32 qs = 0; bool ok = false;
    const u32 *q = mip_level(&m, src, w, h, (u32)w, 2, &qw, &qh, &qs);       /* a quarter of the size */
    u32 *soft = q ? (u32 *)kmalloc((size_t)qw * (size_t)qh * 4u) : 0;
    u32 *scratch = soft ? (u32 *)kmalloc((size_t)glass_scratch_words((u32)qw, (u32)qh) * 4u) : 0;
    if (scratch) {
        glass_blur(q, qs, (u32)qw, (u32)qh, sigma, soft, scratch);
        for (i32 i = 0; i < qw * qh; i++) soft[i] = tame(soft[i], lo, hi);
        ok = scale_bilinear(dst, (u32)w, (blit_box_t){ 0, 0, w, h }, soft, qw, qh, (u32)qw, -24576, -24576, 16384, 16384);
    }
    if (scratch) kfree(scratch);
    if (soft) kfree(soft);
    mip_free(&m);
    return ok;
}

void frost_mix(u32 *px, const u32 *below, u32 n, u8 alpha) {
    const __m128i z = _mm_setzero_si128(), a = _mm_set1_epi16(alpha), b = _mm_set1_epi16((short)(255 - alpha));
    #define MIX4(p, u) ({ __m128i p_ = p, u_ = u; _mm_packus_epi16( \
        div255(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(p_, z), a), _mm_mullo_epi16(_mm_unpacklo_epi8(u_, z), b))), \
        div255(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(p_, z), a), _mm_mullo_epi16(_mm_unpackhi_epi8(u_, z), b)))); })
    #define G(i) store(px + i, MIX4(load(px + i), load(below + i)));
    #define R(i, m) u32 t_[4] = { 0 }, v_[4] = { 0 }; __builtin_memcpy(t_, px + i, m * 4u); __builtin_memcpy(v_, below + i, m * 4u); \
        store(t_, MIX4(load(t_), load(v_))); __builtin_memcpy(px + i, t_, m * 4u);
    FOURS(n, G, R);
    #undef G
    #undef R
}
