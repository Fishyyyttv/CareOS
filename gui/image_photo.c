/* gui/image_photo.c -- see image_photo.h. */
#include "image_photo.h"
#include "image_qoi.h"
#ifdef HOST_TEST
#include <stdlib.h>
#define kmalloc malloc
#define kfree free
#else
void *kmalloc(size_t n);
void  kfree(void *p);
#endif
uint32_t *web_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *shrink);      /* web/engine/image.c; its malloc is kmalloc */

static bool starts(const u8 *d, const char *with, u32 n) { for (u32 i = 0; i < n; i++) if (d[i] != (u8)with[i]) return false; return true; }

bool photo_is(const u8 *d, u32 n) {
    return d && n >= 16 && (starts(d, "\x89PNG\r\n\x1a\n", 8) || starts(d, "\xFF\xD8\xFF", 3) || starts(d, "GIF87a", 6) || starts(d, "GIF89a", 6) ||
                            (starts(d, "RIFF", 4) && starts(d + 8, "WEBP", 4)) || starts(d, "qoif", 4));
}

static bool fits(u32 w, u32 h) { return w && h && w <= PHOTO_MAX_SIDE && h <= PHOTO_MAX_SIDE; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

/* Does the JPEG reach its end? Its segments are walked to the image data, and an end
 * marker must follow (the data itself cannot hold one). An end inside a segment is a
 * thumbnail's; what comes after the end, as in a motion photo, does not matter. */
static bool jpeg_whole(const u8 *d, u32 n) {
    u32 i = 2;
    for (;;) {
        while (i < n && d[i] == 0xFF) i++;                              /* markers may be padded */
        if (i + 2 >= n || d[i - 1] != 0xFF) return false;
        u8 m = d[i];
        if (m == 0xD9) return false;                                    /* ended before any image */
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i++; continue; }  /* no length */
        u32 len = (u32)d[i + 1] << 8 | d[i + 2];
        if (len < 2 || len > n - i - 1) return false;
        i += 1 + len;
        if (m == 0xDA) break;                                           /* the image data starts */
    }
    for (; i + 1 < n; i++) if (d[i] == 0xFF && d[i + 1] == 0xD9) return true;
    return false;
}

u32 *photo_decode(const u8 *d, u32 n, u32 *w, u32 *h) {
    if (n < 16) return 0;
    if (starts(d, "\xFF\xD8\xFF", 3) && !jpeg_whole(d, n)) return 0;
    if (starts(d, "qoif", 4)) {
        u32 qw = be32(d + 4), qh = be32(d + 8), gw, gh;
        u32 *px = fits(qw, qh) ? (u32 *)kmalloc((size_t)qw * qh * 4u) : 0;
        if (!px) return 0;
        if (qoi_decode_argb(d, n, px, qw * qh * 4u, &gw, &gh) != 0) { kfree(px); return 0; }
        *w = qw; *h = qh;
        return px;
    }
    int iw = 0, ih = 0, shrink = 1;
    u32 *px = web_image_decode(d, n, &iw, &ih, &shrink);
    if (px && (iw < 1 || ih < 1 || !fits((u32)iw, (u32)ih))) { kfree(px); return 0; }
    *w = (u32)iw; *h = (u32)ih;
    return px;
}
