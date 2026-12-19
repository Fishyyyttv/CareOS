/* gui/flowmap.h -- Flows as places on the canvas (pure, host-tested).
 *
 * Every Flow owns one region of the world, three beside each other and two rows.
 * A window belongs to the region its middle is in. Saved positions count from the
 * region's corner, so a Flow keeps its layout when it moves to another place in
 * the list, and the classic desktop, where all Flows share one screen, reads the
 * same files. Region 0 starts at the world's origin: with one Flow nothing moves. */
#ifndef CAREOS_FLOWMAP_H
#define CAREOS_FLOWMAP_H
#include "pure.h"

#define FLOWMAP_COLS 3u
#define FLOWMAP_W    6000              /* world pixels from one region to the next */
#define FLOWMAP_H    3600

/* Where the home screen of Flow i has its top left corner. */
void flowmap_origin(u32 i, i32 *x, i32 *y);
/* The Flow at a world point, of n; -1: past the last one. The home screen is in the middle of its region. */
int  flowmap_at(i32 x, i32 y, u32 n, i32 sw, i32 sh);
/* Does the screen show at most one region at this zoom (Q16)? Zoomed out further you look at all of them, not into one. */
bool flowmap_inside(u32 zoom, i32 sw, i32 sh);

/* Put n boxes next to each other in rows, in the order given, gap apart, so that
 * none touches another and the whole is about as wide as `aspect_w` : `aspect_h`.
 * x, y come out from (0, 0); returns the size of it all. */
typedef struct { i32 x, y, w, h; } flowmap_box_t;
void flowmap_tidy(flowmap_box_t *b, u32 n, i32 gap, i32 aspect_w, i32 aspect_h, i32 *w, i32 *h);

#endif
