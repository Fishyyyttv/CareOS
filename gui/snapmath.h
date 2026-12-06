/* gui/snapmath.h -- where a snapped window goes. Pure, host-tested.
 *
 * Zones: halves, quarters and the top/bottom halves of the usable area (the
 * screen above the Shelf); FULL is the maximized rectangle. A drag picks a
 * zone from the pointer (edges = halves, corners = quarters, top = fill);
 * Super+arrows step between zones; Snap Assist fills the partner half. */
#ifndef CAREOS_SNAPMATH_H
#define CAREOS_SNAPMATH_H
#include "pure.h"

/* Same values as gui.h's SNAP_* (that header is not pure). */
#define SNAPM_NONE     0
#define SNAPM_LEFT     1
#define SNAPM_RIGHT    2
#define SNAPM_TOP      3
#define SNAPM_BOTTOM   4
#define SNAPM_TL       5
#define SNAPM_TR       6
#define SNAPM_BL       7
#define SNAPM_BR       8
#define SNAPM_FULL     9
#define SNAPM_COUNT    10
#define SNAPM_MINIMIZE 11            /* snap_key result only */

#define SNAPM_EDGE     4             /* px from a screen edge that counts as "at the edge" */

typedef struct { i32 x, y, w, h; } snap_rect_t;

/* The rectangle of a zone in the usable area sw x uh (origin 0,0). NONE gives 0x0. */
snap_rect_t snap_zone(int mode, i32 sw, i32 uh);
/* The zone a drag would drop into with the pointer at (px,py); NONE when away
 * from the edges. Corners reach `corner` px along each edge. */
int  snap_mode_at(i32 px, i32 py, i32 sw, i32 uh, i32 corner);
/* The corner size snap_mode_at uses for this screen. */
i32  snap_corner_size(i32 sw, i32 uh);
/* Super+arrow: dir 0 left, 1 right, 2 up, 3 down. cur is the window's zone
 * (NONE = floating, FULL = maximized). Returns the new zone, NONE to float
 * again, or SNAPM_MINIMIZE. */
int  snap_key(int cur, int dir);
/* The zone Snap Assist offers to fill after cur: the other half, else NONE. */
int  snap_partner(int cur);
/* Card grid for Snap Assist: n cards inside `area` (cols x rows, gap px, each at
 * most max_w x max_h, centred). Writes n rects; returns how many fit (<= n). */
u32  snap_assist_grid(snap_rect_t area, u32 n, i32 gap, i32 max_w, i32 max_h, snap_rect_t *out);

#endif
