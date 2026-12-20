/* gui/image_photo.h -- pictures from elsewhere: PNG, JPEG, GIF, WebP, QOI (host-tested).
 * The decoders are stb_image and libwebp, shared with the browser (web/engine/image.c). */
#ifndef CAREOS_IMAGE_PHOTO_H
#define CAREOS_IMAGE_PHOTO_H
#include "pure.h"

#define PHOTO_MAX_SIDE 4096u

bool photo_is(const u8 *data, u32 len);                          /* by its first bytes, not its name */
/* 0xAARRGGBB, top row first, to be freed with kfree; NULL when it is damaged, cut
 * short or too large. Past four million pixels it comes back at half the size, or a quarter. */
u32 *photo_decode(const u8 *data, u32 len, u32 *w, u32 *h);
#endif
