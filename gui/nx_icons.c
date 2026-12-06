/* gui/nx_icons.c -- CareOS Next app icons from baked browser renders.
 *
 * tools/nx-bake/bake.js renders every NxIcon tile with Chromium at the sizes
 * in NX_ICON_SIZES and stores them QOI-compressed (gui/nx_icon_data.c). A
 * request at a baked size decodes that render; any other size is an area
 * (box) resample of the next larger render, which is what a browser's
 * downscale of the same art looks like. The Calendar tile gets today's
 * weekday and day number composed on top from the baked label renders. */
#include "nx_icons.h"
#include "nx_icon_data.h"
#include "image_qoi.h"

static const nx_icon_blob_t *find(u32 kind, u32 key, u32 size) {
    for (u32 i = 0; i < NX_ICON_BLOB_COUNT; i++) {
        const nx_icon_blob_t *b = &NX_ICON_BLOBS[i];
        if (b->kind == kind && b->key == key && b->size == size) return b;
    }
    return NULL;
}

static bool baked(u32 size) {
    for (u32 i = 0; i < NX_ICON_SIZE_COUNT; i++) if (NX_ICON_SIZES[i] == size) return true;
    return false;
}

static u32 next_baked(u32 size) {
    for (u32 i = 0; i < NX_ICON_SIZE_COUNT; i++) if (NX_ICON_SIZES[i] >= size) return NX_ICON_SIZES[i];
    return NX_ICON_SIZES[NX_ICON_SIZE_COUNT - 1];
}

/* Straight-alpha "src over dst" for two ARGB pixels. */
static u32 over(u32 d, u32 s) {
    u32 sa = s >> 24;
    if (sa == 0) return d;
    if (sa == 255) return s;
    u32 da = d >> 24;
    u32 oa = sa + da * (255 - sa) / 255;
    if (!oa) return 0;
    u32 o = oa << 24;
    for (u32 sh = 0; sh <= 16; sh += 8) {
        u32 sc = (s >> sh) & 255, dc = (d >> sh) & 255;
        u32 c = (sc * sa + dc * da * (255 - sa) / 255) / oa;
        o |= (c > 255 ? 255 : c) << sh;
    }
    return o;
}

/* Decode a label blob and draw it into the tile at its baked offset. */
static void compose(u32 *tile, u32 size, const nx_icon_blob_t *b) {
    if (!b) return;
    u32 n = (u32)b->w * b->h;
    u32 *tmp = (u32 *)kmalloc(n * 4u);
    if (!tmp) return;
    u32 w, h;
    if (qoi_decode_argb(b->qoi, b->len, tmp, n * 4u, &w, &h) == 0) {
        for (u32 y = 0; y < h && b->dy + y < size; y++)
            for (u32 x = 0; x < w && b->dx + x < size; x++) {
                u32 *d = &tile[(b->dy + y) * size + b->dx + x];
                *d = over(*d, tmp[y * w + x]);
            }
    }
    kfree(tmp);
}

static bool raster_baked(u32 icon, u32 size, u32 *argb, u32 wday, u32 mday) {
    const nx_icon_blob_t *b = find(0, icon, size);
    if (!b) return false;
    u32 w, h;
    if (qoi_decode_argb(b->qoi, b->len, argb, size * size * 4u, &w, &h) != 0 || w != size || h != size)
        return false;
    if (icon == NX_ICON_CAL) {
        if (wday < 7) compose(argb, size, find(1, wday, size));
        if (mday >= 1 && mday <= 31) compose(argb, size, find(2, mday, size));
    }
    return true;
}

/* Area resample src (ss*ss) to dst (ds*ds), ds < ss, premultiplying so that
 * transparent edge pixels do not darken the colour. Fixed point, 8 sub-bits. */
static void box_down(const u32 *src, u32 ss, u32 *dst, u32 ds) {
    u32 scale = (ss << 8) / ds;                           /* source px per dest px, Q8 */
    for (u32 dy = 0; dy < ds; dy++) {
        u32 y0 = dy * scale, y1 = y0 + scale;
        for (u32 dx = 0; dx < ds; dx++) {
            u32 x0 = dx * scale, x1 = x0 + scale;
            u64 acc[4] = {0, 0, 0, 0}, area = 0;
            for (u32 sy = y0 >> 8; sy < ss && (sy << 8) < y1; sy++) {
                u32 top = sy << 8, bot = top + 256;
                u32 wy = (bot < y1 ? bot : y1) - (top > y0 ? top : y0);
                for (u32 sx = x0 >> 8; sx < ss && (sx << 8) < x1; sx++) {
                    u32 l = sx << 8, r = l + 256;
                    u32 wx = (r < x1 ? r : x1) - (l > x0 ? l : x0);
                    u64 wgt = (u64)wx * wy;
                    u32 p = src[sy * ss + sx], a = p >> 24;
                    acc[3] += wgt * a;
                    acc[2] += wgt * a * ((p >> 16) & 255);
                    acc[1] += wgt * a * ((p >> 8) & 255);
                    acc[0] += wgt * a * (p & 255);
                    area += wgt;
                }
            }
            u32 o = 0;
            if (area && acc[3]) {
                u32 a = (u32)((acc[3] + area / 2) / area);
                u32 r = (u32)(acc[2] / acc[3]), g = (u32)(acc[1] / acc[3]), bl = (u32)(acc[0] / acc[3]);
                o = (a << 24) | (r << 16) | (g << 8) | bl;
            }
            dst[dy * ds + dx] = o;
        }
    }
}

bool nx_icon_raster(u32 icon, u32 size, u32 *argb, u32 wday, u32 mday) {
    if (icon >= NX_ICON_COUNT || size < 8 || !argb) return false;
    if (baked(size)) return raster_baked(icon, size, argb, wday, mday);
    u32 big = next_baked(size);
    if (big < size) big = size;          /* larger than the largest render: caller clamps */
    if (!baked(big)) return false;
    u32 *tmp = (u32 *)kmalloc(big * big * 4u);
    if (!tmp) return false;
    bool ok = raster_baked(icon, big, tmp, wday, mday);
    if (ok) box_down(tmp, big, argb, size);
    kfree(tmp);
    return ok;
}
