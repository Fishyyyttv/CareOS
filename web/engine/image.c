/* web/engine/image.c -- image requests, decoding (stb_image) and scaling. */
#include "engine.h"

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_TGA
#define STBI_ASSERT(x) ((void)0)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "../third_party/webp/src/webp/decode.h"

#define IMG_MAX_PIXELS (4096 * 4096)
#define IMG_MAX_COUNT  160
#define IMG_KEEP_PIXELS (1600 * 1200)      /* decoded copies are halved beyond this */
#define IMG_PAGE_BUDGET (48u << 20)        /* decoded bytes per page */

web_img_t *img_request(page_t *pg, const char *url) {
    if (!url || !*url) return NULL;
    int n = 0;
    for (web_img_t *im = pg->imgs; im; im = im->next, n++)
        if (strcmp(im->url, url) == 0) return im;
    if (n >= IMG_MAX_COUNT) return NULL;
    web_img_t *im = (web_img_t *)calloc(1, sizeof(web_img_t));
    if (!im) return NULL;
    im->url = w_strdup(url);
    if (!im->url) { free(im); return NULL; }
    /* append (keeps document order for loading) */
    web_img_t **pp = &pg->imgs;
    while (*pp) pp = &(*pp)->next;
    *pp = im;
    pg->nimg_pending++;
    return im;
}

bool img_load(page_t *pg, web_img_t *im) {
    (void)pg;
    if (im->state != 0) return im->state == 1;
    size_t len = 0;
    unsigned char *data = NULL;
    if (strncmp(im->url, "data:", 5) == 0) data = data_url_decode(im->url, &len);
    else if (g_web.fetch && !web_url_blocked(pg, im->url)) data = g_web.fetch(g_web.ctx, im->url, &len, NULL, 0);
    /* AVIF (AV1 stills) cannot be decoded here. YouTube's thumbnail server picks the format from the
       address's sqp= parameter, and the same picture without the parameters comes as a JPEG. */
    if (data && len > 12 && !memcmp(data + 4, "ftyp", 4) && (!memcmp(data + 8, "avif", 4) || !memcmp(data + 8, "avis", 4))) {
        const char *q = strchr(im->url, '?');
        if (q && (!strncmp(im->url, "https://i.ytimg.com/", 20) || !strncmp(im->url, "https://i9.ytimg.com/", 21)) && g_web.fetch) {
            char plain[1024];
            size_t n = (size_t)(q - im->url);
            if (n < sizeof plain) {
                memcpy(plain, im->url, n); plain[n] = 0;
                free(data); len = 0;
                data = g_web.fetch(g_web.ctx, plain, &len, NULL, 0);
            }
        }
    }
    if (!data || len == 0) { free(data); im->state = 2; return false; }
    int w, h, comp;
    unsigned char *rgba = NULL;
    if (svg_sniff(data, len)) {
        /* SVG: logos and icons, drawn by nanosvg at a crisp size (malloc'd RGBA) */
        rgba = svg_rasterize(data, len, &w, &h);
    } else if (len > 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
        /* WebP (lossy, lossless, alpha): most CDNs serve it by default now */
        if (!WebPGetInfo(data, len, &w, &h) || w <= 0 || h <= 0 || (size_t)w * h > IMG_MAX_PIXELS) {
            free(data); im->state = 2; return false;
        }
        rgba = WebPDecodeRGBA(data, len, &w, &h);     /* malloc'd; freed like stb's */
    } else {
        if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp) || (size_t)w * h > IMG_MAX_PIXELS) {
            free(data); im->state = 2; return false;
        }
        rgba = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 4);
    }
    free(data);
    if (!rgba) { im->state = 2; return false; }
    /* Very large images are halved (box filter) until they fit the per-image
     * cap; pages almost never display them at full resolution. */
    int step = 1;
    while ((size_t)(w / step) * (h / step) > IMG_KEEP_PIXELS && step < 16) step *= 2;
    int ow = w / step, oh = h / step;
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    size_t bytes = (size_t)ow * oh * 4;
    if (pg->img_bytes + bytes > IMG_PAGE_BUDGET) { stbi_image_free(rgba); im->state = 2; return false; }
    u32 *px = (u32 *)malloc(bytes);
    if (!px) { stbi_image_free(rgba); im->state = 2; return false; }
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            u32 a = 0, r = 0, g = 0, b = 0;
            for (int dy = 0; dy < step; dy++)
                for (int dx = 0; dx < step; dx++) {
                    const unsigned char *p = rgba + ((size_t)(y * step + dy) * w + (x * step + dx)) * 4;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3];
                }
            u32 n = (u32)(step * step);
            px[(size_t)y * ow + x] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    stbi_image_free(rgba);
    pg->img_bytes += bytes;
    im->w = ow; im->h = oh; im->px = px;
    __sync_synchronize();
    im->state = 1;
    pg->generation++;
    return true;
}

/* One pixel between four, u and v in pixels; colours count as much as they cover. */
static u32 img_between(const web_img_t *im, float u, float v) {
    if (u < 0) u = 0;
    if (v < 0) v = 0;
    int x0 = (int)u, y0 = (int)v, fx = (int)((u - x0) * 256), fy = (int)((v - y0) * 256);
    if (x0 >= im->w - 1) { x0 = im->w - 1; fx = 0; }
    if (y0 >= im->h - 1) { y0 = im->h - 1; fy = 0; }
    const u32 *p = im->px + (size_t)y0 * im->w + x0; size_t dx = fx ? 1 : 0, dy = fy ? (size_t)im->w : 0;
    const u32 q[4] = { p[0], p[dx], p[dy], p[dy + dx] };
    const u32 k[4] = { (u32)((256 - fx) * (256 - fy)), (u32)(fx * (256 - fy)), (u32)((256 - fx) * fy), (u32)(fx * fy) };
    u32 a = 0, r = 0, g = 0, b = 0, n = 0;
    for (int i = 0; i < 4; i++) {
        u32 pa = q[i] >> 24, m = pa * (k[i] >> 8);
        a += pa * k[i] >> 8; n += m; r += ((q[i] >> 16) & 255) * m; g += ((q[i] >> 8) & 255) * m; b += (q[i] & 255) * m;
    }
    if (!n) return 0;
    a = (a + 128) >> 8; if (a > 255) a = 255;
    return a << 24 | (r / n) << 16 | (g / n) << 8 | b / n;
}

/* Area-averaging (down) / bilinear (up) scale, cached. */
const u32 *img_scaled(web_img_t *im, int w, int h) {
    if (im->state != 1 || w <= 0 || h <= 0) return NULL;
    if (w == im->w && h == im->h) return im->px;
    if (im->spx && im->sw == w && im->sh == h) return im->spx;
    u32 *out = (u32 *)malloc((size_t)w * h * 4);
    if (!out) return NULL;
    float sx = (float)im->w / w, sy = (float)im->h / h;
    for (int y = 0; y < h; y++) {
        float fy0 = y * sy, fy1 = fy0 + sy;
        int y0 = (int)fy0, y1 = (int)ceilf(fy1);
        if (y1 > im->h) y1 = im->h;
        if (y1 <= y0) y1 = y0 + 1;
        if (y0 >= im->h) y0 = im->h - 1;
        for (int x = 0; x < w; x++) {
            float fx0 = x * sx, fx1 = fx0 + sx;
            int x0 = (int)fx0, x1 = (int)ceilf(fx1);
            if (x1 > im->w) x1 = im->w;
            if (x1 <= x0) x1 = x0 + 1;
            if (x0 >= im->w) x0 = im->w - 1;
            if (sx <= 1 && sy <= 1) { out[(size_t)y * w + x] = img_between(im, (x + 0.5f) * sx - 0.5f, (y + 0.5f) * sy - 0.5f); continue; }
            /* average (premultiplied) over the source rect, sampling at most 4x4 */
            int stepx = (x1 - x0 + 3) / 4, stepy = (y1 - y0 + 3) / 4;
            if (stepx < 1) stepx = 1;
            if (stepy < 1) stepy = 1;
            u32 a = 0, r = 0, g = 0, bsum = 0, n = 0;
            for (int yy = y0; yy < y1; yy += stepy)
                for (int xx = x0; xx < x1; xx += stepx) {
                    u32 p = im->px[(size_t)yy * im->w + xx];
                    u32 pa = p >> 24;
                    a += pa; r += ((p >> 16) & 0xFF) * pa; g += ((p >> 8) & 0xFF) * pa; bsum += (p & 0xFF) * pa; n++;
                }
            u32 oa = n ? a / n : 0;
            u32 orr = a ? r / a : 0, og = a ? g / a : 0, ob = a ? bsum / a : 0;
            out[(size_t)y * w + x] = (oa << 24) | (orr << 16) | (og << 8) | ob;
        }
    }
    free(im->spx);
    im->spx = out; im->sw = w; im->sh = h;
    return out;
}

void img_free_all(page_t *pg) {
    web_img_t *im = pg->imgs;
    while (im) {
        web_img_t *nx = im->next;
        free(im->url); free(im->px); free(im->spx); free(im);
        im = nx;
    }
    pg->imgs = NULL;
}

/* ---- Native-app entry point (apps/app_photos.c) ----------------------------
 * Decode PNG / JPEG / GIF / BMP / WebP to 0xAARRGGBB, top-down. Anything over
 * PHOTO_KEEP_PIXELS is box-halved until it fits, so an editable copy plus its
 * undo snapshot stay a few MiB each; *shrink reports the divisor used (1 = none).
 * The buffer is malloc()ed; release it with web_image_free(). */
#define PHOTO_KEEP_PIXELS (2048 * 2048)

uint32_t *web_image_decode(const unsigned char *data, size_t len,
                           int *ow, int *oh, int *shrink) {
    int w, h, comp;
    if (!data || len == 0 || len > 0x7fffffffu) return NULL;
    unsigned char *rgba;
    if (len > 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4)) {
        if (!WebPGetInfo(data, len, &w, &h) || w <= 0 || h <= 0 || (size_t)w * h > IMG_MAX_PIXELS) return NULL;
        rgba = WebPDecodeRGBA(data, len, &w, &h);
    } else {
        if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp) || w <= 0 || h <= 0 ||
            (size_t)w * h > IMG_MAX_PIXELS) return NULL;
        rgba = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 4);
    }
    if (!rgba) return NULL;
    int step = 1;
    while ((size_t)(w / step) * (h / step) > PHOTO_KEEP_PIXELS && step < 16) step *= 2;
    int dw = w / step, dh = h / step;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    uint32_t *px = (uint32_t *)malloc((size_t)dw * dh * 4);
    if (!px) { stbi_image_free(rgba); return NULL; }
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            uint32_t a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int sy = 0; sy < step && y * step + sy < h; sy++)
                for (int sx = 0; sx < step && x * step + sx < w; sx++) {
                    const unsigned char *p = rgba + ((size_t)(y * step + sy) * w + (x * step + sx)) * 4;
                    r += p[0]; g += p[1]; b += p[2]; a += p[3]; n++;
                }
            px[(size_t)y * dw + x] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    stbi_image_free(rgba);
    *ow = dw; *oh = dh; *shrink = step;
    return px;
}

void web_image_free(uint32_t *px) { free(px); }

/* A gzip (or zlib, or bare deflate) body into out. Returns its length, or -1
 * when the data is bad or does not fit cap. */
int web_gunzip(const unsigned char *in, size_t n, unsigned char *out, size_t cap) {
    if (n >= 18 && in[0] == 0x1f && in[1] == 0x8b && in[2] == 8) {
        unsigned flg = in[3];
        size_t p = 10;
        if (flg & 4) { if (p + 2 > n) return -1; p += 2 + (in[p] | ((size_t)in[p + 1] << 8)); }
        if (flg & 8) { while (p < n && in[p]) p++; p++; }
        if (flg & 16) { while (p < n && in[p]) p++; p++; }
        if (flg & 2) p += 2;
        if (p >= n) return -1;
        return stbi_zlib_decode_noheader_buffer((char *)out, (int)cap, (const char *)in + p, (int)(n - p));
    }
    if (n >= 2 && (in[0] & 0x0f) == 8 && ((in[0] << 8) | in[1]) % 31 == 0)
        return stbi_zlib_decode_buffer((char *)out, (int)cap, (const char *)in, (int)n);
    return stbi_zlib_decode_noheader_buffer((char *)out, (int)cap, (const char *)in, (int)n);
}
