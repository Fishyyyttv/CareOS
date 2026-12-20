/* Pictures from elsewhere (gui/image_photo.c). The photo decoder is stb_image and libwebp
 * in web/engine; here a stand-in notes what it was given. QOI is the real one. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image_photo.h"
static int calls, refuse, wide = 3;
uint32_t *web_image_decode(const unsigned char *d, size_t n, int *w, int *h, int *shrink) {
    (void)d; assert(n == 64); calls++;
    if (refuse) return NULL;
    *w = wide; *h = 2; *shrink = 1;
    uint32_t *p = malloc((size_t)(*w * 2) * 4); for (int i = 0; i < *w * 2; i++) p[i] = 0xFF102030u + (uint32_t)i;
    return p;
}
static u8 b[64]; static u32 w, h;
static u32 *load(const char *magic, size_t n) { memset(b, 0x55, sizeof b); memcpy(b, magic, n); w = h = 0; return photo_is(b, 64) ? photo_decode(b, 64, &w, &h) : NULL; }
int main(void) {
    /* A JPEG as it is laid out: a segment, the image data, and its end; the rest is padding. */
    static const char JPG[] = "\xFF\xD8\xFF\xE0\x00\x04\x55\x55\xFF\xDA\x00\x04\x55\x55\x12\xFF\x00\x34\xFF\xD0\x56\xFF\xD9";
    static const struct { const char *m; size_t n; } PIC[] = { { "\x89PNG\r\n\x1a\n", 8 }, { JPG, sizeof JPG - 1 }, { "GIF89a", 6 }, { "GIF87a", 6 }, { "RIFF\x10\0\0\0WEBP", 12 } };
    for (u32 i = 0; i < 5; i++) {
        calls = 0; u32 *p = load(PIC[i].m, PIC[i].n);
        assert(p && calls == 1 && w == 3 && h == 2 && p[5] == 0xFF102035u); free(p);
        refuse = 1; assert(!load(PIC[i].m, PIC[i].n)); refuse = 0;
        wide = 5000; assert(!load(PIC[i].m, PIC[i].n)); wide = 3;          /* wider than a picture may be; the sanitizer sees a leak */
    }
    /* A JPEG that stops early (a download cut short) is refused; the decoder would fill in the rest. */
    calls = 0;
    assert(!load(JPG, sizeof JPG - 3));                                      /* no end */
    static const char THUMB[] = "\xFF\xD8\xFF\xE1\x00\x0A\xFF\xD8\xFF\xDA\x00\x02\xFF\xD9\xFF\xDA\x00\x04\x55\x55\x12\x34";
    assert(!load(THUMB, sizeof THUMB - 1));                                  /* only its thumbnail ends */
    static const char LONG[] = "\xFF\xD8\xFF\xE0\x7F\x00";            /* a segment longer than the file */
    assert(!load(LONG, sizeof LONG - 1) && !calls);
    char more[64]; memcpy(more, JPG, sizeof JPG - 1); memcpy(more + sizeof JPG - 1, "\xFF\xD9" "ftyp", 6);
    u32 *q = load(more, sizeof JPG + 5); assert(q && calls == 1); free(q);   /* something after the end, as in a motion photo */
    calls = 0; assert(!load("RIFF\x10\0\0\0WAVE", 12) && !load("GIF", 3) && !load("\xFF\xD8", 2) && !load("BM", 2) && !calls);
    for (u32 n = 0; n < 16; n++) assert(!photo_is((const u8 *)PIC[0].m, 0) && !photo_is(b, n));

    static const u8 Q[] = { 'q','o','i','f', 0,0,0,2, 0,0,0,1, 3, 0, 0xFE, 10, 20, 30, 0xC0, 0,0,0,0,0,0,0,1 };       /* one colour, twice */
    u32 *p = photo_is(Q, sizeof Q) ? photo_decode(Q, sizeof Q, &w, &h) : NULL;
    assert(p && w == 2 && h == 1 && (p[0] & 0xFFFFFF) == 0x0A141E && p[1] == p[0]); free(p);
    u8 bad[sizeof Q]; memcpy(bad, Q, sizeof Q); bad[4] = 0x7F;             /* says it is two thousand million wide */
    assert(!photo_decode(bad, sizeof bad, &w, &h)); bad[4] = 0; bad[7] = 0; assert(!photo_decode(bad, sizeof bad, &w, &h));
    puts("test_image_photo: ok"); return 0;
}
