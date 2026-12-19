/* gui/palette.h -- colours taken from a picture. Pure, host-tested.
 *
 * The wallpaper is shrunk to 64 x 64 and sorted into six clusters in Oklab, a
 * colour space where equal steps look equal. The accent comes from the cluster
 * that is both colourful and large; the surfaces keep the lightness they were
 * designed with and take the hue of the commonest one. Text colours are moved
 * until they reach the contrast asked for. Same picture, same colours. */
#ifndef CAREOS_PALETTE_H
#define CAREOS_PALETTE_H
#include "pure.h"

#define PALETTE_SIDE 64u
#define PALETTE_K    6u

typedef struct palette_s {
    u32  accent, ground;                          /* the vivid cluster, and the commonest */
    u32  light;                                   /* the picture's mean lightness, 0..1000 */
    bool dark, gray;                              /* asks for the dark theme; has no colour to speak of */
    u32  cluster[PALETTE_K], share[PALETTE_K];    /* largest first; shares in 1/1000 */
} palette_t;
typedef struct { u32 ac, ink, tx; } palette_accent_t;   /* the fill, text on it, and text in that colour */

void palette_shrink(const u32 *px, u32 w, u32 h, u32 stride, u32 *out);    /* out: PALETTE_SIDE squared */
bool palette_extract(const u32 *px, u32 n, palette_t *out);
u32  palette_tint(u32 designed, const palette_t *p);       /* its lightness, the picture's hue */
palette_accent_t palette_accent(const palette_t *p, bool dark, u32 surface);
u32  palette_readable(u32 fg, u32 bg, u32 ratio);          /* fg, lighter or darker until it passes */
u32  palette_contrast(u32 a, u32 b);                       /* WCAG ratio x 100: 450 is 4.5:1 */
u32  palette_lightness(u32 c);                             /* Oklab L, 0..1000 */
u32  palette_mix(u32 a, u32 b, u8 t);                      /* t 0: a, 255: b, along a straight line in Oklab */

#endif
