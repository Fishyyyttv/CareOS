/* gui/region.h -- a set of pixels as separate boxes (pure, host-tested).
 * The compositor takes away what opaque windows cover; what is left is what the
 * things below still have to paint. */
#ifndef CAREOS_REGION_H
#define CAREOS_REGION_H
#include "pure.h"
#include "blit.h"

#define REGION_MAX 64
typedef struct { u32 n; blit_box_t box[REGION_MAX]; } blit_region_t;

void region_set(blit_region_t *r, blit_box_t b);
/* Take b away. When the list is full a box is kept whole: painting too much
 * below an opaque window is slower, never wrong. */
void region_subtract(blit_region_t *r, blit_box_t b);
void region_clip(blit_region_t *out, const blit_region_t *r, blit_box_t b);    /* out = r inside b */

#endif
