/* gui/frost.h -- the glass look's pixel work (pure, SSE2; host-tested).
 *
 * Glass is the blurred wallpaper under a tint. The wallpaper is fixed to the
 * screen, so it is blurred once, when it changes. Apps paint opaque pixels as
 * always: when a window's picture is finished, frost_key() makes the pixels in
 * a background colour see-through, premultiplied, so that scaling and mip levels
 * filter them correctly. frost_under() puts the blurred wallpaper below.
 * Task context only (XMM registers). */
#ifndef CAREOS_FROST_H
#define CAREOS_FROST_H
#include "pure.h"

#define FROST_KEYS 4

/* px[0..n): pixels whose colour is one of key[0..FROST_KEYS) (repeat a key to
 * fill the list) keep alpha/255 of it; all others become opaque. */
void frost_key(u32 *px, u32 n, const u32 key[FROST_KEYS], u8 alpha);
/* px = px + under * (1 - alpha of px); opaque pixels stay as they are. */
void frost_under(u32 *px, const u32 *under, u32 n);
/* px = tint * alpha + under * (1 - alpha): a panel of glass. */
void frost_fill(u32 *px, const u32 *under, u32 n, u32 tint, u8 alpha);
/* px = px * alpha + below * (1 - alpha): a whole picture fading in or out. */
void frost_mix(u32 *px, const u32 *below, u32 n, u8 alpha);
/* Darken px[i] by a[i]/255: a shadow. */
void frost_darken(u32 *px, const u8 *a, u32 n);

/* Blur a whole w x h picture into dst (both packed) by way of a quarter-size
 * copy. False, with nothing written, if there is no memory for that copy.
 * Its brightness (frost_luma) is kept within lo..hi, so that text on glass can
 * be read over any wallpaper. */
bool frost_blur(u32 *dst, const u32 *src, i32 w, i32 h, u8 lo, u8 hi, u32 strength);
static inline u32 frost_luma(u32 p) { return ((p >> 16 & 255u) * 54u + (p >> 8 & 255u) * 183u + (p & 255u) * 19u) >> 8; }

#endif
