/* web/engine/svg.c -- SVG images, rasterized with nanosvg (zlib license, vendored
 * in web/third_party/nanosvg). Shapes, gradients, strokes and transforms; no CSS
 * <style>, text or filters (nanosvg does not implement them). */
#include "engine.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <math.h>

#if defined(__STDC_HOSTED__) && !__STDC_HOSTED__
long long strtoll(const char *s, char **end, int base);   /* shimmed at the bottom; the kernel header lacks it */
#endif
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg/nanosvg.h"
#include "nanosvg/nanosvgrast.h"

/* True when the bytes look like an SVG document. */
bool svg_sniff(const unsigned char *d, size_t len) {
    size_t n = len < 512 ? len : 512;
    for (size_t i = 0; i + 4 <= n; i++)
        if (d[i] == '<' && (d[i + 1] == 's' || d[i + 1] == 'S') && (d[i + 2] == 'v' || d[i + 2] == 'V') && (d[i + 3] == 'g' || d[i + 3] == 'G'))
            return true;
    return false;
}

/* Rasterize to a malloc()ed RGBA buffer (straight alpha). The image is drawn
 * at its intrinsic size, scaled so the long side lands between 256 and 1024
 * pixels, so icons stay crisp when a page shows them larger than declared. */
unsigned char *svg_rasterize(const unsigned char *data, size_t len, int *out_w, int *out_h) {
    if (!data || len == 0 || len > (4u << 20)) return NULL;
    char *text = (char *)malloc(len + 1);
    if (!text) return NULL;
    memcpy(text, data, len);
    text[len] = '\0';
    NSVGimage *img = nsvgParse(text, "px", 96.0f);
    free(text);
    if (!img) return NULL;
    float iw = img->width, ih = img->height;
    if (iw < 1.0f || ih < 1.0f) { iw = 300.0f; ih = 150.0f; }
    float longside = iw > ih ? iw : ih;
    float scale = 1.0f;
    if (longside < 256.0f) scale = 256.0f / longside;
    if (scale > 16.0f) scale = 16.0f;
    if (longside * scale > 1024.0f) scale = 1024.0f / longside;
    int w = (int)(iw * scale + 0.5f), h = (int)(ih * scale + 0.5f);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    unsigned char *px = NULL;
    NSVGrasterizer *rast = nsvgCreateRasterizer();
    if (rast && (size_t)w * h <= (1024u * 1024u)) {
        px = (unsigned char *)calloc((size_t)w * h, 4);
        if (px) nsvgRasterize(rast, img, 0, 0, scale, px, w, h, w * 4);
    }
    if (rast) nsvgDeleteRasterizer(rast);
    nsvgDelete(img);
    if (px) { *out_w = w; *out_h = h; }
    return px;
}

/* ---- inline <svg> elements --------------------------------------------- */
typedef struct { char *p; size_t n, cap; int over; } sbuf_t;

static lxb_status_t ser_cb(const lxb_char_t *data, size_t len, void *ctx) {
    sbuf_t *b = (sbuf_t *)ctx;
    if (b->over) return LXB_STATUS_OK;
    if (b->n + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 2048;
        while (nc < b->n + len + 1) nc *= 2;
        if (nc > (96u << 10)) { b->over = 1; return LXB_STATUS_OK; }
        char *np = (char *)realloc(b->p, nc);
        if (!np) { b->over = 1; return LXB_STATUS_OK; }
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, data, len);
    b->n += len;
    b->p[b->n] = '\0';
    return LXB_STATUS_OK;
}

/* A data: URL holding the element's markup, with currentColor resolved to the
 * element's CSS color; malloc()ed, or NULL. Everything but [A-Za-z0-9] is
 * percent-encoded so the URL survives the generic data-URL decoder. */
char *svg_inline_url(lxb_dom_element_t *el, unsigned color) {
    sbuf_t b = {0};
    lxb_html_serialize_tree_cb(lxb_dom_interface_node(el), ser_cb, &b);
    if (b.over || !b.p || b.n < 8) { free(b.p); return NULL; }
    char col[8];
    snprintf(col, sizeof col, "#%06x", color & 0xFFFFFFu);
    static const char hex[] = "0123456789ABCDEF";
    const char *pre = "data:image/svg+xml;utf8,";
    size_t pl = strlen(pre);
    char *out = (char *)malloc(pl + b.n * 3 + 64);
    if (!out) { free(b.p); return NULL; }
    memcpy(out, pre, pl);
    size_t o = pl;
    for (size_t i = 0; i < b.n; i++) {
        if (i + 12 <= b.n && strncasecmp(b.p + i, "currentColor", 12) == 0) {
            for (int k = 0; k < 7; k++) {                 /* "#rrggbb", each char encoded */
                unsigned char c = (unsigned char)col[k];
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) out[o++] = (char)c;
                else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
            }
            i += 11;
            continue;
        }
        unsigned char c = (unsigned char)b.p[i];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
    }
    out[o] = '\0';
    free(b.p);
    return out;
}

/* ---- freestanding libm/libc gaps nanosvg needs -------------------------- */
#if defined(__STDC_HOSTED__) && !__STDC_HOSTED__
/* The kernel's libm (musl-math) only ships the double versions of these.
 * __attribute__((optimize("no-builtin"))) keeps GCC from turning the bodies
 * back into calls to the very functions being defined. */
#define SHIM __attribute__((noinline, optimize("no-builtin")))
SHIM float sinf(float x)            { return (float)sin((double)x); }
SHIM float cosf(float x)            { return (float)cos((double)x); }
SHIM float tanf(float x)            { return (float)tan((double)x); }
SHIM float acosf(float x)           { return (float)acos((double)x); }
SHIM float atan2f(float y, float x) { return (float)atan2((double)y, (double)x); }
SHIM float roundf(float x)          { return (float)round((double)x); }
SHIM long long strtoll(const char *s, char **end, int base) { return (long long)strtol(s, end, base); }
#endif
