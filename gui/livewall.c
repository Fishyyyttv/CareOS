/* gui/livewall.c -- see livewall.h (SSE2; built with FP_CFLAGS). */
#include "livewall.h"
#include "scale.h"
#include "theme_defaults.h"
#include <emmintrin.h>
#ifdef HOST_TEST
#include <stdlib.h>
#define kmalloc malloc
#define kfree free
#else
void *kmalloc(size_t n);
void  kfree(void *p);
#endif

#define CELL 4                             /* the coarse grid: one point for this many pixels each way */

const char *livewall_name(u32 s) {
    static const char *const N[LIVE_COUNT] = { "Drift", "Mist", "Fireflies" };
    return N[s < LIVE_COUNT ? s : 0];
}

/* ---- Small maths ------------------------------------------------------------------------ */
static inline float absf(float x) { return x < 0 ? -x : x; }
static inline float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static inline float smooth(float a, float b, float x) { x = clamp01((x - a) / (b - a)); return x * x * (3 - 2 * x); }
static float wave(float turns) {                              /* sin(2 pi turns), within 0.001 */
    turns -= (float)(int)turns; if (turns < 0) turns += 1;
    float x = turns * 2 - 1, y = 4 * x * (1 - absf(x));       /* -1..1 */
    return -(0.225f * (y * absf(y) - y) + y);
}
/* How far t is into a period. Every period divides 2^32 ms, so nothing jumps when the clock starts again. */
static float turn(u32 t, u32 log2_ms) { return (float)(t & ((1u << log2_ms) - 1u)) / (float)(1u << log2_ms); }

static u32 hash(u32 a, u32 b, u32 c) {
    u32 h = a * 0x8DA6B343u ^ b * 0xD8163841u ^ c * 0xCB1AB31Fu;
    h = (h ^ h >> 13) * 0x5BD1E995u;
    return h ^ h >> 15;
}
static float rnd(u32 a, u32 b) { return (float)(hash(a, b, 77) & 0xFFFFu) / 65535.0f; }
/* Value noise 0..1. z runs through `depth` (a power of two) layers and begins again. */
static float noise(float x, float y, float z, u32 depth, u32 seed) {
    x += 64; y += 64;                                         /* only whole positive cells */
    u32 xi = (u32)x, yi = (u32)y, zi = (u32)z;
    float f[3] = { x - (float)xi, y - (float)yi, z - (float)zi }, v = 0;
    for (u32 i = 0; i < 3; i++) f[i] = f[i] * f[i] * f[i] * (f[i] * (f[i] * 6 - 15) + 10);
    for (u32 k = 0; k < 8; k++) {
        float w = (k & 1 ? f[0] : 1 - f[0]) * (k & 2 ? f[1] : 1 - f[1]) * (k & 4 ? f[2] : 1 - f[2]);
        v += w * (float)(hash(xi + (k & 1), yi + (k >> 1 & 1), ((zi + (k >> 2)) & (depth - 1)) + seed * 64) & 0xFFFFu);
    }
    return v / 65535.0f;
}

/* ---- Colours: the theme's ground, its accent and two neighbours of it ----------------------- */
typedef __m128 col_t;                                         /* b, g, r, 0 in 0..255 */
static col_t col(float r, float g, float b) { return _mm_setr_ps(b, g, r, 0); }
static col_t col_of(u32 c) { return col((float)(c >> 16 & 255), (float)(c >> 8 & 255), (float)(c & 255)); }
static inline col_t mix(col_t a, col_t b, float t) { return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), _mm_set1_ps(t))); }
static float light(col_t c) { float v[4]; _mm_storeu_ps(v, c); return v[2] * 0.21f + v[1] * 0.72f + v[0] * 0.07f; }
/* The same hue at a given lightness. */
static col_t at_light(col_t c, float want) {
    float l = light(c);
    return l < 1 ? _mm_set_ps(0, want, want, want) : l >= want ? _mm_mul_ps(c, _mm_set1_ps(want / l)) : mix(c, _mm_set_ps(0, 255, 255, 255), (want - l) / (255 - l));
}
typedef struct { col_t ground, a, b, c, spark; } inks_t;
static inks_t inks(bool dark, u32 accent) {
    float v[4]; col_t ac = col_of(accent); _mm_storeu_ps(v, ac);
    col_t left = mix(ac, col(v[0], v[2], v[1]), 0.45f), right = mix(ac, col(v[1], v[0], v[2]), 0.40f);      /* r g b turned round */
    float l = dark ? 88 : 186;
    inks_t k = { col_of(dark ? CD_DUSK_BG : CD_DAY_BG), at_light(ac, l), at_light(left, l), at_light(right, dark ? 60 : 205), at_light(ac, dark ? 190 : 120) };
    return k;
}

/* ---- The soft part ------------------------------------------------------------------------ */
typedef struct { float x, y, r2, k; col_t c; } blob_t;
static void blobs(blob_t b[5], const inks_t *k, float aspect, u32 t) {
    static const struct { u8 px, py, ink; float fx, fy, sx, sy, r; } B[5] = {
        { 16, 17, 0, .10f, .30f, .34f, .30f, .78f }, { 17, 16, 1, .55f, .05f, .38f, .34f, .70f }, { 17, 17, 2, .80f, .60f, .30f, .36f, .84f },
        { 16, 16, 0, .35f, .85f, .40f, .26f, .52f }, { 17, 17, 1, .95f, .45f, .30f, .40f, .60f } };
    for (u32 i = 0; i < 5; i++) {
        b[i].x = aspect * (0.5f + B[i].sx * wave(turn(t, B[i].px) + B[i].fx)); b[i].y = 0.5f + B[i].sy * wave(turn(t, B[i].py) + B[i].fy);
        b[i].r2 = 1 / (B[i].r * B[i].r); b[i].k = 0.62f; b[i].c = B[i].ink == 0 ? k->a : B[i].ink == 1 ? k->b : k->c;
    }
}
static col_t field(u32 style, const inks_t *k, const blob_t *b, float x, float y, float aspect, u32 t) {
    col_t c = k->ground;
    if (style == LIVE_DRIFT) {
        for (u32 i = 0; i < 5; i++) {
            float dx = x - b[i].x, dy = y - b[i].y, w = 1 - (dx * dx + dy * dy) * b[i].r2;
            if (w > 0) c = mix(c, b[i].c, w * w * b[i].k);
        }
    } else if (style == LIVE_MIST) {
        float z = turn(t, 18) * 16, across = wave(turn(t, 17)) * 0.35f;
        float bend = noise(x * 1.3f + across, y * 1.3f, z, 16, 1) - 0.5f;
        float n = noise(x * 1.5f + bend * 1.8f - across, y * 2.4f + bend, z, 16, 2) * 0.68f + noise(x * 3.3f + across, y * 4.6f + bend * 2, z, 16, 3) * 0.32f;
        float m = noise(x * 0.9f + 9 + bend, y * 1.1f - across, z, 16, 4);
        c = mix(c, mix(k->a, k->b, smooth(0.3f, 0.7f, m)), smooth(0.22f, 0.92f, n) * 0.9f);
        c = mix(c, k->c, smooth(0.55f, 0.9f, m) * 0.35f);
    } else {                                                  /* a glow low down that breathes */
        float dx = (x - aspect * (0.5f + 0.2f * wave(turn(t, 17)))) / aspect, dy = (1.15f - y), w = 1 - (dx * dx * 2.6f + dy * dy * 1.1f);
        if (w > 0) c = mix(c, k->a, w * w * (0.42f + 0.06f * wave(turn(t, 14))));
    }
    return c;
}

/* ---- Specks of light, each on its own way upwards -------------------------------------------- */
#define SPECKS 64u
static void specks(u32 *px, i32 w, i32 h, const inks_t *k, float aspect, u32 t) {
    for (u32 i = 0; i < SPECKS; i++) {
        float p = turn(t + (u32)(rnd(i, 1) * 65535.0f) * 2u, 15 + (i & 1)), way = p;
        float x = rnd(i, 2) * aspect + 0.05f * wave(p + rnd(i, 3)) + 0.015f * wave(p * 5 + rnd(i, 4));
        float y = 1.05f - way * (0.5f + 0.6f * rnd(i, 5));
        float a = smooth(0, 0.15f, p) * (1 - smooth(0.7f, 1, p)) * (0.55f + 0.45f * wave(p * 9 + rnd(i, 6)));
        float r = (0.006f + 0.012f * rnd(i, 7) * rnd(i, 8)) * (float)h;
        if (r < 0.8f) r = 0.8f;
        float cx = x * (float)h, cy = y * (float)h, r2 = 1 / (r * r);
        i32 x0 = (i32)(cx - r), x1 = (i32)(cx + r) + 1, y0 = (i32)(cy - r), y1 = (i32)(cy + r) + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        for (i32 yy = y0; yy < y1; yy++) for (i32 xx = x0; xx < x1; xx++) {
            float dx = (float)xx + 0.5f - cx, dy = (float)yy + 0.5f - cy, q = 1 - (dx * dx + dy * dy) * r2;
            if (q <= 0) continue;
            col_t c = mix(col_of(px[yy * w + xx]), k->spark, q * q * a * 0.8f);
            __m128i n = _mm_cvtps_epi32(c); n = _mm_packs_epi32(n, n); n = _mm_packus_epi16(n, n);
            px[yy * w + xx] = (u32)_mm_cvtsi128_si32(n) & 0xFFFFFFu;
        }
    }
}

/* The four weights of a cubic B-spline: smooth across every grid line. */
static void spline(float f, float w[4]) {
    float g = 1 - f;
    w[0] = g * g * g / 6; w[3] = f * f * f / 6;
    w[1] = (3 * f * f * f - 6 * f * f + 4) / 6; w[2] = 1 - w[0] - w[1] - w[3];
}

bool livewall_draw(u32 *px, i32 w, i32 h, u32 style, bool dark, u32 accent, u32 t) {
    if (!px || w < 1 || h < 1) return false;
    if (style >= LIVE_COUNT) style = 0;
    /* Grid point i lies at pixel (i - 1.5) * CELL: two more than needed on each side. */
    i32 gw = w / CELL + 5, gh = h / CELL + 5;
    char *raw = (char *)kmalloc((size_t)(gw * gh + gw) * sizeof(col_t) + 16);
    if (!raw) return false;
    col_t *grid = (col_t *)(((uintptr_t)raw + 15) & ~(uintptr_t)15), *row = grid + gw * gh;
    float aspect = (float)w / (float)h, one = 1 / (float)h;
    inks_t k = inks(dark, accent); blob_t b[5]; blobs(b, &k, aspect, t);
    for (i32 y = 0; y < gh; y++) for (i32 x = 0; x < gw; x++)
        grid[y * gw + x] = field(style, &k, b, ((float)x - 1.5f) * CELL * one, ((float)y - 1.5f) * CELL * one, aspect, t);

    /* What falls between two colours is spread as even, patternless grain (void and cluster):
     * a regular grid would show as stripes once the picture is enlarged. */
    static const u8 GRAIN[256] = {
        231, 29, 134, 177, 217, 147, 246, 189, 83, 112, 253, 17, 98, 34, 205, 169,
        101, 158, 254, 88, 62, 165, 35, 58, 206, 157, 37, 187, 214, 116, 55, 19,
        197, 74, 39, 192, 7, 96, 223, 120, 0, 234, 89, 141, 67, 174, 242, 127,
        2, 150, 215, 108, 238, 132, 185, 73, 170, 136, 51, 219, 11, 156, 82, 222,
        180, 59, 122, 23, 160, 49, 18, 251, 103, 27, 198, 109, 249, 32, 104, 48,
        247, 85, 232, 184, 78, 208, 148, 195, 61, 228, 176, 76, 129, 190, 211, 142,
        166, 21, 135, 38, 224, 115, 92, 36, 126, 152, 6, 43, 161, 63, 8, 113,
        69, 207, 100, 155, 64, 4, 243, 181, 80, 237, 97, 203, 226, 93, 241, 40,
        225, 186, 10, 250, 202, 164, 130, 20, 200, 50, 168, 119, 26, 146, 175, 123,
        90, 139, 57, 121, 94, 44, 72, 229, 106, 144, 16, 255, 79, 52, 199, 15,
        46, 239, 171, 28, 188, 218, 151, 173, 33, 216, 65, 182, 209, 107, 235, 159,
        191, 110, 81, 227, 138, 13, 86, 56, 244, 124, 87, 140, 9, 133, 30, 71,
        145, 1, 204, 41, 105, 252, 117, 201, 3, 163, 194, 45, 245, 167, 91, 221,
        24, 248, 154, 66, 162, 31, 178, 143, 70, 102, 25, 220, 111, 60, 196, 118,
        183, 95, 125, 193, 233, 77, 210, 47, 236, 212, 149, 75, 179, 5, 240, 42,
        68, 213, 53, 12, 114, 22, 99, 131, 14, 172, 54, 128, 230, 153, 84, 137 };
    __m128 wx[CELL][4], soft[256];
    i32 skip[CELL];
    for (i32 i = 0; i < CELL; i++) {
        float at = ((float)i + 0.5f) / CELL + 1.5f, f[4];      /* in grid points */
        skip[i] = (i32)at - 1; spline(at - (float)(i32)at, f);
        for (u32 j = 0; j < 4; j++) wx[i][j] = _mm_set1_ps(f[j]);
    }
    for (u32 i = 0; i < 256; i++) soft[i] = _mm_set1_ps(((float)GRAIN[i] + 0.5f) / 256);
    for (i32 y = 0; y < h; y++) {
        const __m128 *v = wx[y % CELL]; const col_t *g = grid + (y / CELL + skip[y % CELL]) * gw;
        for (i32 x = 0; x < gw; x++)
            row[x] = _mm_add_ps(_mm_add_ps(_mm_mul_ps(g[x], v[0]), _mm_mul_ps(g[x + gw], v[1])), _mm_add_ps(_mm_mul_ps(g[x + 2 * gw], v[2]), _mm_mul_ps(g[x + 3 * gw], v[3])));
        for (i32 x = 0; x < w; x++) {
            const __m128 *m = wx[x % CELL]; const col_t *r = row + x / CELL + skip[x % CELL];
            __m128 c = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r[0], m[0]), _mm_mul_ps(r[1], m[1])), _mm_add_ps(_mm_mul_ps(r[2], m[2]), _mm_mul_ps(r[3], m[3])));
            __m128i n = _mm_cvttps_epi32(_mm_add_ps(c, soft[(y & 15) << 4 | (x & 15)]));
            n = _mm_packs_epi32(n, n); n = _mm_packus_epi16(n, n);
            px[y * w + x] = (u32)_mm_cvtsi128_si32(n) & 0xFFFFFFu;
        }
    }
    kfree(raw);
    if (style == LIVE_FIREFLIES) specks(px, w, h, &k, aspect, t);
    return true;
}

bool livewall_still(u32 *px, i32 w, i32 h, u32 style, bool dark, u32 accent, u32 t) {
    if (w <= 640) return livewall_draw(px, w, h, style, dark, accent, t);
    i32 qw = (w + 3) / 4, qh = (h + 3) / 4;
    u32 *q = (u32 *)kmalloc((size_t)qw * (size_t)qh * 4u);
    bool ok = q && livewall_draw(q, qw, qh, style, dark, accent, t) &&
              scale_bilinear(px, (u32)w, (blit_box_t){ 0, 0, w, h }, q, qw, qh, (u32)qw, -24576, -24576, 16384, 16384);
    if (q) kfree(q);
    return ok;
}

u32 livewall_pace(u32 us, u32 now) {
    if (!now) return 0;
    static const struct { u32 ms, us; } P[3] = { { 32, 12000 }, { 64, 26000 }, { 128, 55000 } };
    for (u32 i = 0; i < 3; i++) if (us <= (P[i].ms < now ? P[i].us * 3 / 4 : P[i].us)) return P[i].ms;
    return 0;
}
