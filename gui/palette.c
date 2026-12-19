/* gui/palette.c -- colours taken from a picture (see palette.h). Built with
 * SSE2 like the other gui/ files that calculate; callers see only integers. */
#include <emmintrin.h>
#include "palette.h"

typedef struct { float L, a, b; } lab_t;

static float root2(float x) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x))); }
static float root3(float x) {
    if (x <= 0) return 0;
    float y = root2(root2(x));                             /* x^(1/4): near enough to start from */
    for (int i = 0; i < 6; i++) y = (2 * y + x / (y * y)) / 3;
    return y;
}
static float root5(float x) {
    if (x <= 0) return 0;
    float y = root2(root2(x));
    for (int i = 0; i < 8; i++) { float q = y * y * y * y; y = (4 * y + x / q) / 5; }
    return y;
}

/* sRGB value to light and back: the standard curve. */
static float s_lin[256];
static float to_linear(u32 v) {
    if (!s_lin[255]) for (u32 i = 1; i < 256; i++) {
        float x = (float)i / 255.0f, y = (x + 0.055f) / 1.055f, f = root5(y);
        s_lin[i] = x <= 0.04045f ? x / 12.92f : y * y * f * f;        /* y^2.4 */
    }
    return s_lin[v & 255];
}
static u32 from_linear(float x) {
    if (x <= 0) return 0;
    if (x >= 1) return 255;
    float t = root3(root2(root2(x)));                                 /* x^(1/12) */
    float s = x <= 0.0031308f ? x * 12.92f : 1.055f * t * t * t * t * t - 0.055f;
    return (u32)(s * 255.0f + 0.5f);
}

static lab_t lab_of(u32 c) {
    float r = to_linear(c >> 16), g = to_linear(c >> 8), b = to_linear(c);
    float l = root3(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    float m = root3(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    float s = root3(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    return (lab_t){ 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
                    1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
                    0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s };
}
static bool try_rgb(lab_t c, u32 *out) {
    float l = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    float m = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    float s = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;
    l = l * l * l; m = m * m * m; s = s * s * s;
    float r =  4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    float g = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    float b = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
    *out = from_linear(r) << 16 | from_linear(g) << 8 | from_linear(b);
    const float e = 0.0015f;
    return r > -e && g > -e && b > -e && r < 1 + e && g < 1 + e && b < 1 + e;
}
/* The nearest colour a screen can show: same lightness and hue, less colourful. */
static u32 rgb_of(lab_t c) {
    u32 out;
    if (c.L <= 0) return 0;
    if (c.L >= 1) return ~0u >> 8;
    if (try_rgb(c, &out)) return out;
    float lo = 0, hi = 1;
    for (int i = 0; i < 12; i++) {
        float k = (lo + hi) / 2; u32 t;
        if (try_rgb((lab_t){ c.L, c.a * k, c.b * k }, &t)) lo = k; else hi = k;
    }
    try_rgb((lab_t){ c.L, c.a * lo, c.b * lo }, &out);
    return out;
}
static float chroma(lab_t c) { return root2(c.a * c.a + c.b * c.b); }
static lab_t with_chroma(lab_t c, float to) {
    float is = chroma(c), k = is > 1e-6f ? to / is : 0;
    return (lab_t){ c.L, c.a * k, c.b * k };
}

static float light_of(u32 c) { return 0.2126f * to_linear(c >> 16) + 0.7152f * to_linear(c >> 8) + 0.0722f * to_linear(c); }
u32 palette_contrast(u32 a, u32 b) {
    float x = light_of(a) + 0.05f, y = light_of(b) + 0.05f;
    return (u32)((x > y ? x / y : y / x) * 100.0f + 0.001f);          /* never rounded up to a pass */
}
u32 palette_lightness(u32 c) { float l = lab_of(c).L; return l <= 0 ? 0 : l >= 0.9995f ? 1000 : (u32)(l * 1000.0f + 0.5f); }
u32 palette_mix(u32 a, u32 b, u8 t) {
    if (!t || a == b) return a;
    if (t == 255) return b;
    lab_t x = lab_of(a), y = lab_of(b); float k = (float)t / 255.0f;
    return rgb_of((lab_t){ x.L + (y.L - x.L) * k, x.a + (y.a - x.a) * k, x.b + (y.b - x.b) * k });
}

u32 palette_readable(u32 fg, u32 bg, u32 ratio) {
    if (palette_contrast(fg, bg) >= ratio) return fg;
    lab_t c = lab_of(fg); float back = light_of(bg), from = c.L;
    /* Away from the background, or the other way where there is no room. */
    bool up = light_of(fg) >= back;
    if (palette_contrast(up ? ~0u >> 8 : 0, bg) < ratio) up = !up;
    for (u32 i = 1; i <= 100; i++) {
        c.L = up ? from + (1 - from) * (float)i / 100.0f : from * (1 - (float)i / 100.0f);
        u32 t = rgb_of(c);
        if (palette_contrast(t, bg) >= ratio && (light_of(t) >= back) == up) return t;
    }
    return up ? ~0u >> 8 : 0;
}

void palette_shrink(const u32 *px, u32 w, u32 h, u32 stride, u32 *out) {
    for (u32 y = 0; y < PALETTE_SIDE; y++) {
        u32 y0 = (u32)((u64)y * h / PALETTE_SIDE), y1 = (u32)((u64)(y + 1) * h / PALETTE_SIDE);
        if (y1 <= y0) y1 = y0 + 1;
        for (u32 x = 0; x < PALETTE_SIDE; x++) {
            u32 x0 = (u32)((u64)x * w / PALETTE_SIDE), x1 = (u32)((u64)(x + 1) * w / PALETTE_SIDE), r = 0, g = 0, b = 0;
            if (x1 <= x0) x1 = x0 + 1;
            u32 sy = (y1 - y0 + 7) / 8, sx = (x1 - x0 + 7) / 8, n = 0;         /* at most 8 x 8 samples, for speed */
            if (!(sx & 1) && sx > 1) sx++;                                      /* odd steps: no two-pixel pattern fools it */
            if (!(sy & 1) && sy > 1) sy++;
            for (u32 v = y0; v < y1; v += sy) for (u32 u = x0; u < x1; u += sx) {
                u32 p = px[(size_t)v * stride + u];
                r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; n++;
            }
            out[y * PALETTE_SIDE + x] = r / n << 16 | g / n << 8 | b / n;
        }
    }
}

/* Lightness counts for less than hue: a shaded red is the same red. */
static float apart(const lab_t *p, const lab_t *q) {
    float l = (p->L - q->L) * 0.5f, a = p->a - q->a, b = p->b - q->b;
    return l * l + a * a + b * b;
}

bool palette_extract(const u32 *px, u32 n, palette_t *out) {
    static lab_t pt[PALETTE_SIDE * PALETTE_SIDE]; static u8 in[PALETTE_SIDE * PALETTE_SIDE];
    __builtin_memset(out, 0, sizeof *out);
    if (!n || n > PALETTE_SIDE * PALETTE_SIDE) return false;
    lab_t sum = { 0, 0, 0 }, k[PALETTE_K]; u32 size[PALETTE_K];
    for (u32 i = 0; i < n; i++) { pt[i] = lab_of(px[i]); sum.L += pt[i].L; sum.a += pt[i].a; sum.b += pt[i].b; }
    /* Start from the average, then each time from the point farthest from all so far. */
    k[0] = (lab_t){ sum.L / (float)n, sum.a / (float)n, sum.b / (float)n };
    out->light = (u32)(k[0].L * 1000.0f + 0.5f); out->dark = out->light < 600;
    for (u32 c = 1; c < PALETTE_K; c++) {
        float best = -1; u32 at = 0;
        for (u32 i = 0; i < n; i++) {
            float d = apart(&pt[i], &k[0]);
            for (u32 j = 1; j < c; j++) { float e = apart(&pt[i], &k[j]); if (e < d) d = e; }
            if (d > best) { best = d; at = i; }
        }
        k[c] = pt[at];
    }
    for (u32 round = 0; round < 16; round++) {
        lab_t s[PALETTE_K]; bool moved = false;
        __builtin_memset(s, 0, sizeof s); __builtin_memset(size, 0, sizeof size);
        for (u32 i = 0; i < n; i++) {
            u32 b = 0; float d = apart(&pt[i], &k[0]);
            for (u32 c = 1; c < PALETTE_K; c++) { float e = apart(&pt[i], &k[c]); if (e < d) { d = e; b = c; } }
            if (!round || in[i] != b) { moved = true; in[i] = (u8)b; }
            s[b].L += pt[i].L; s[b].a += pt[i].a; s[b].b += pt[i].b; size[b]++;
        }
        if (!moved) break;
        for (u32 c = 0; c < PALETTE_K; c++) if (size[c]) k[c] = (lab_t){ s[c].L / (float)size[c], s[c].a / (float)size[c], s[c].b / (float)size[c] };
    }
    for (u32 i = 0; i < PALETTE_K; i++) for (u32 j = i + 1; j < PALETTE_K; j++) if (size[j] > size[i]) {
        u32 t = size[i]; size[i] = size[j]; size[j] = t; lab_t l = k[i]; k[i] = k[j]; k[j] = l;
    }
    float best = 0; i32 win = -1;
    for (u32 c = 0; c < PALETTE_K && size[c]; c++) {
        out->cluster[c] = rgb_of(k[c]); out->share[c] = size[c] * 1000u / n;
        float ch = chroma(k[c]), score = root2((float)size[c] / (float)n) * ch;
        if (ch < 0.03f || out->share[c] < 8) continue;                /* a gray, or a few stray pixels */
        if (k[c].L < 0.2f || k[c].L > 0.97f) score *= 0.3f;             /* too dark or bright to show its colour */
        if (score > best) { best = score; win = (i32)c; }
    }
    out->ground = out->cluster[0]; out->gray = win < 0;
    out->accent = win < 0 ? out->cluster[0] : out->cluster[win];
    return true;
}

u32 palette_tint(u32 designed, const palette_t *p) {
    lab_t c = lab_of(designed), hue = lab_of(p->ground);
    float ch = p->gray ? 0 : chroma(hue) * 0.5f;
    /* Enough to see, never enough to shout. Near white there is little room, so
     * white paper gives up a hair of its lightness. */
    float most = c.L > 0.85f ? 0.035f : 0.030f;
    if (ch > most) ch = most;
    if (ch < 0.004f) ch = 0;
    hue = with_chroma(hue, ch); hue.L = c.L;
    if (ch > 0 && hue.L > 0.988f) hue.L = 0.988f;
    return rgb_of(hue);
}

palette_accent_t palette_accent(const palette_t *p, bool dark, u32 surface) {
    lab_t c = lab_of(p->accent); float ch = chroma(c) * 1.25f;
    ch = p->gray ? 0 : ch < 0.10f ? 0.10f : ch > 0.17f ? 0.17f : ch;
    palette_accent_t a;
    lab_t f = with_chroma(c, ch); f.L = dark ? 0.76f : 0.55f;
    a.ac = palette_readable(rgb_of(f), surface, dark ? 450 : 460);
    /* Text on the fill: nearly black in the dark theme, paper in the light one. */
    if (dark) { lab_t i = with_chroma(c, p->gray ? 0 : 0.04f); i.L = 0.22f; a.ink = palette_readable(rgb_of(i), a.ac, 450); }
    else a.ink = palette_readable(~0u >> 8, a.ac, 450);
    lab_t t = with_chroma(c, ch * 0.8f); t.L = dark ? 0.83f : 0.48f;
    a.tx = palette_readable(rgb_of(t), surface, 450);
    return a;
}
