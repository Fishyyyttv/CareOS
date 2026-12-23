/* gui/flowmap.h -- laying a Flow's windows out side by side (pure, host-tested). */
#ifndef CAREOS_FLOWMAP_H
#define CAREOS_FLOWMAP_H
#include "pure.h"

/* Put n boxes next to each other in rows, in the order given, gap apart, so that
 * none touches another and the whole is about as wide as `aspect_w` : `aspect_h`.
 * x, y come out from (0, 0); returns the size of it all. */
typedef struct { i32 x, y, w, h; } flowmap_box_t;
void flowmap_tidy(flowmap_box_t *b, u32 n, i32 gap, i32 aspect_w, i32 aspect_h, i32 *w, i32 *h);

#endif
