/* gui/surface.h -- window surfaces (Spatial phase 1; pure, host-tested).
 *
 * A surface is the private picture of one window. The app draws into the back
 * buffer (surface_map), then surface_commit swaps it with the front one, which
 * is all the compositor ever reads: it never sees a half-drawn window, and it
 * shows the app's pixels without an extra copy.
 *
 * The calls have the shape of system calls (ids, not pointers) so that they can
 * move to user programs later. Today the apps run inside the desktop task. */
#ifndef CAREOS_SURFACE_H
#define CAREOS_SURFACE_H
#include "pure.h"
#include "damage.h"

#define SURFACE_MAX 64

typedef enum { SURFACE_XRGB8888 = 0, SURFACE_ARGB8888 /* premultiplied */ } surface_format_t;

u32  surface_create(i32 w, i32 h, surface_format_t fmt);         /* id, 0 on failure */
void surface_destroy(u32 id);
/* New size from the next surface_map on. The front keeps its old size until
 * the next commit. */
bool surface_resize(u32 id, i32 w, i32 h);
/* The buffer to draw in; stride in pixels. With keep it holds what is on show
 * now, for an app that redraws only a part; without, its contents are old. */
u32 *surface_map(u32 id, bool keep, u32 *stride);
/* Show what was drawn. n rectangles name what changed (map with keep); with
 * n == 0 the whole surface was redrawn and the two buffers are compared.
 * *out is the box that changed. False, and nothing happens, when none did. */
bool surface_commit(u32 id, const damage_rect_t *rects, u32 n, damage_rect_t *out);
/* The same for one that drew only inside the n boxes (map with keep): what came
 * out different in there. */
bool surface_commit_in(u32 id, const damage_rect_t *boxes, u32 n, damage_rect_t *out);
/* The picture to show, or NULL before the first commit. */
const u32 *surface_front(u32 id, i32 *w, i32 *h, u32 *stride);
size_t surface_bytes(void);                                      /* memory held by all surfaces */

#endif
