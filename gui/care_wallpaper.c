/* gui/care_wallpaper.c -- procedural CareOS Next backgrounds (Arc, Dunes, Plain).
 *
 * Flat shapes are filled per row with anti-aliased ends. The accent glow is a
 * CSS radial gradient (two linear stops), so it is one lookup per pixel: d^2 -> coverage through a table, which keeps
 * sqrt out of the loop. Channels accumulate at 8.8 fixed point and an ordered
 * dither on the way out stops the long gradients from banding. */
#include "care_wallpaper.h"
#include "livewall.h"
#include "theme_defaults.h"

#define ART_W 1440
#define ART_H 900
#define MAX_W 4096
#define LUT_N 2048


/* ---- CareOS Next wallpapers -------------------------------------------------
 * "Arc", "Dunes" and "Plain" from the Next prototype: the ground colour, one
 * or two flat shapes a step lighter (dark) or darker (light) than the ground,
 * and a soft glow in the Flow accent at 10 % in the top-right corner. Geometry
 * is in 1440x900 artboard units. */
typedef struct { i32 cx, cy, rx, ry; } ell_t;

/* Arc: a 1040 px disc at (-360, 380) and a 1300 px ring, 130 px wide, at (520, 150). */
static const ell_t ARC_DISC = { 160, 900, 520, 520 };
#define RING_CX 1170
#define RING_CY 800
#define RING_R0 520
#define RING_R1 650
/* Dunes: two wide ellipses rising from the bottom edge. */
static const ell_t DUNE_A = { 600, 970, 1100, 450 };
static const ell_t DUNE_B = { 1200, 1040, 900, 400 };
/* Glow: a 720 px box at right -220 / top -340, its radial gradient scaled 1.5. */
#define GLOW_CX 1300
#define GLOW_CY 20
#define GLOW_R  540

/* -- Colours ----------------------------------------------------------------------- */
const char *care_wallpaper_name(u32 s) {
    static const char *const N[CARE_WALL_COLORS] = { "Arc", "Dunes", "Plain" };
    return s < CARE_WALL_COLORS ? N[s] : s < CARE_WALL_LIVE ? CD_WALLS[s - CARE_WALL_COLORS].name : s < CARE_WALL_COUNT ? livewall_name(s - CARE_WALL_LIVE) : N[0];
}
u32 care_wallpaper_style(u32 setting) {
    return setting >= WALLPAPER_CARE && setting - WALLPAPER_CARE < CARE_WALL_COUNT ? setting - WALLPAPER_CARE : CARE_WALL_ARC;
}
u32 care_wallpaper_color(u32 s) { return s >= CARE_WALL_COLORS && s < CARE_WALL_LIVE ? CD_WALLS[s - CARE_WALL_COLORS].color : 0; }

static u32 mix256(u32 a, u32 b, u32 t) {
    u32 out = 0;
    for (u32 k = 0; k < 24; k += 8) out |= (((a >> k & 255u) * (256u - t) + (b >> k & 255u) * t) >> 8) << k;
    return out;
}

static const u8 BAYER[4][4] = {
    {   8, 136,  40, 168 }, { 200,  72, 232, 104 },
    {  56, 184,  24, 152 }, { 248, 120, 216,  88 },
};

static u64 isqrt64(u64 v) {
    u64 r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

static u32 acc_r[MAX_W], acc_g[MAX_W], acc_b[MAX_W];

static inline void mix_px(u32 x, u32 color, u32 a16) {
    i64 a = (i64)a16;
    acc_r[x] = (u32)((i64)acc_r[x] + ((((i64)((color >> 16) & 0xFF) << 8) - (i64)acc_r[x]) * a >> 16));
    acc_g[x] = (u32)((i64)acc_g[x] + ((((i64)((color >>  8) & 0xFF) << 8) - (i64)acc_g[x]) * a >> 16));
    acc_b[x] = (u32)((i64)acc_b[x] + ((((i64)( color        & 0xFF) << 8) - (i64)acc_b[x]) * a >> 16));
}

typedef struct {
    i32 cx, cy;
    u32 in2, out2, shift;   /* coverage is 1 below in2, 0 above out2 */
    u16 table[LUT_N + 1];
} glow_px_t;

/* Scaled glow plus its d^2 -> alpha table. The canvas's .glow is a
 * radial-gradient(closest-side, ac 22 %, ac 9 % at 45 %, transparent) on a
 * 720 px box scaled 1.5: alpha falls linearly .22 -> .09 over the inner 45 %
 * of a 540 px radius, then .09 -> 0 at the edge. */
static void glow_prepare(glow_px_t *b, u32 sx, u32 sy, u32 sr) {
    b->cx = (i32)(((i64)GLOW_CX * sx) >> 16);
    b->cy = (i32)(((i64)GLOW_CY * sy) >> 16);
    i32 R = (i32)(((i64)GLOW_R * sr) >> 16);
    if (R < 2) R = 2;
    b->in2 = 0;
    b->out2 = (u32)(R * R);
    u32 shift = 0;
    while ((b->out2 >> shift) > LUT_N) shift++;
    b->shift = shift;
    for (u32 k = 0; k <= LUT_N; k++) {
        u32 d2 = k << shift;
        i64 t = (i64)isqrt64((u64)d2 << 16) * 1000 / ((i64)R * 256);   /* d / R, per mille */
        i64 a;
        if (t < 450) a = 2200 - 1300 * t / 450;
        else if (t < 1000) a = 900 * (1000 - t) / 550;
        else a = 0;
        b->table[k] = (u16)(a * 65535 / 10000);
    }
}

static glow_px_t g_glow;

/* One row of a flat ellipse, with 1 px anti-aliased ends. */
static void ellipse_row(const ell_t *e, u32 sx, u32 sy, u32 sr, u32 y, u32 w, u32 color, u32 alpha) {
    i64 cx = ((i64)e->cx * sx) >> 16, cy = ((i64)e->cy * sy) >> 16;
    i64 rx = ((i64)e->rx * sr) >> 16, ry = ((i64)e->ry * sr) >> 16;
    i64 dy = (i64)y - cy;
    if (rx < 1 || ry < 1 || dy <= -ry || dy >= ry) return;
    /* half-width in 1/256 px: rx * sqrt(1 - (dy/ry)^2) */
    i64 half = ((i64)isqrt64((u64)(ry * ry - dy * dy) << 16) * rx) / ry;
    i64 l = cx * 256 - half, r = cx * 256 + half;
    i64 x0 = l >> 8, x1 = r >> 8;
    for (i64 x = x0; x <= x1; x++) {
        if (x < 0 || x >= (i64)w) continue;
        u32 a = alpha;
        if (x == x0)      a = (u32)(((u64)alpha * (u32)(256 - (l & 255))) >> 8);
        else if (x == x1) a = (u32)(((u64)alpha * (u32)(r & 255)) >> 8);
        mix_px((u32)x, color, a);
    }
}

void care_wallpaper_render(u32 *dst, u32 w, u32 h, u32 stride, bool dark, u32 accent, u32 style) {
    if (!dst || w == 0 || h == 0) return;
    if (style >= CARE_WALL_LIVE && style < CARE_WALL_COUNT) {
        if (stride == w && livewall_still(dst, (i32)w, (i32)h, style - CARE_WALL_LIVE, dark, accent, LIVE_T0)) return;
        style = CARE_WALL_PLAIN;
    }
    if (w > MAX_W) w = MAX_W;
    u32 sx = (u32)(((u64)w << 16) / ART_W);
    u32 sy = (u32)(((u64)h << 16) / ART_H);
    u32 sr = (sx + sy) / 2;

    u32 ground = dark ? CD_DUSK_BG : CD_DAY_BG;       /* --bg    */
    u32 wb     = dark ? CD_DUSK_WB : CD_DAY_WB;       /* --wb    */
    u32 wring_a = dark ? 2294u : 36044u;             /* --wring: white at 3.5 % / 55 % */

    /* A colour: the Arc shapes in steps of it, deeper in Dusk. */
    u32 color = care_wallpaper_color(style);
    if (color) {
        ground = dark ? mix256(color, CD_DUSK_BG, 60) : color;
        wb = mix256(ground, CD_WHITE, dark ? 18 : 34);
        wring_a = dark ? 3900u : 9200u;
        accent = mix256(color, CD_WHITE, 150);
        style = CARE_WALL_ARC;
    }

    glow_prepare(&g_glow, sx, sy, sr);
    i32 rcx = (i32)(((i64)RING_CX * sx) >> 16), rcy = (i32)(((i64)RING_CY * sy) >> 16);
    i32 r0 = (i32)(((i64)RING_R0 * sr) >> 16), r1 = (i32)(((i64)RING_R1 * sr) >> 16);
    u32 r0lo = (u32)((r0 - 1) * (r0 - 1)), r0hi = (u32)((r0 + 1) * (r0 + 1));
    u32 r1lo = (u32)((r1 - 1) * (r1 - 1)), r1hi = (u32)((r1 + 1) * (r1 + 1));

    for (u32 y = 0; y < h; y++) {
        for (u32 x = 0; x < w; x++) {
            acc_r[x] = ((ground >> 16) & 0xFF) << 8;
            acc_g[x] = ((ground >>  8) & 0xFF) << 8;
            acc_b[x] = ( ground        & 0xFF) << 8;
        }

        if (style == CARE_WALL_ARC) {
            ellipse_row(&ARC_DISC, sx, sy, sr, y, w, wb, 65535);
            /* Ring: flat inside the band, 1 px anti-aliased edges. */
            i32 dy = (i32)y - rcy;
            u32 dy2 = (u32)(dy * dy);
            if (dy2 < r1hi) {
                i32 half = (i32)isqrt64(r1hi - dy2) + 1;
                i32 x0 = rcx - half, x1 = rcx + half;
                if (x0 < 0) x0 = 0;
                if (x1 > (i32)w) x1 = (i32)w;
                for (i32 x = x0; x < x1; x++) {
                    i32 dx = x - rcx;
                    u32 d2 = (u32)(dx * dx) + dy2;
                    if (d2 < r0lo || d2 >= r1hi) continue;
                    u32 a = wring_a;
                    if (d2 < r0hi || d2 >= r1lo) {
                        i32 d256 = (i32)isqrt64((u64)d2 << 16);
                        i32 c0 = d256 - (r0 * 256 - 128);
                        i32 c1 = (r1 * 256 + 128) - d256;
                        i32 c = c0 < c1 ? c0 : c1;
                        if (c <= 0) continue;
                        if (c < 256) a = (u32)(wring_a * (u32)c) >> 8;
                    }
                    mix_px((u32)x, CD_WHITE, a);
                }
            }
        } else if (style == CARE_WALL_DUNES) {
            ellipse_row(&DUNE_A, sx, sy, sr, y, w, wb, 65535);
            ellipse_row(&DUNE_B, sx, sy, sr, y, w, CD_WHITE, wring_a);
        }

        /* Accent glow, over the shapes. */
        {
            const glow_px_t *b = &g_glow;
            i32 dy = (i32)y - b->cy;
            u32 dy2 = (u32)(dy * dy);
            if (dy2 < b->out2) {
                i32 half = (i32)isqrt64(b->out2 - dy2) + 1;
                i32 x0 = b->cx - half, x1 = b->cx + half;
                if (x0 < 0) x0 = 0;
                if (x1 > (i32)w) x1 = (i32)w;
                for (i32 x = x0; x < x1; x++) {
                    i32 dx = x - b->cx;
                    u32 d2 = (u32)(dx * dx) + dy2;
                    if (d2 >= b->out2) continue;
                    mix_px((u32)x, accent, b->table[(d2 - b->in2) >> b->shift]);
                }
            }
        }

        u32 *row = dst + (u64)y * stride;
        const u8 *bay = BAYER[y & 3];
        for (u32 x = 0; x < w; x++) {
            u32 t = bay[x & 3];
            u32 r = (acc_r[x] + t) >> 8, g = (acc_g[x] + t) >> 8, b = (acc_b[x] + t) >> 8;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            row[x] = (r << 16) | (g << 8) | b;
        }
    }
}
