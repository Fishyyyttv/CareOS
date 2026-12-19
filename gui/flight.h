/* gui/flight.h -- how the canvas's camera moves (pure, host-tested).
 *
 * Input changes where the camera is going; a critically damped spring takes it
 * there in real time, so a late frame makes the motion coarser, never slower.
 * Zoom moves in log space, so in and out feel equally fast. While zooming the
 * world point under the pointer stays put, and a flight between two zooms keeps
 * to a straight path on the screen.
 *
 * flight.c does its sums in SSE2; nothing here passes or returns a float. */
#ifndef CAREOS_FLIGHT_H
#define CAREOS_FLIGHT_H
#include "pure.h"
#include "camera.h"

#define FLIGHT_DT_MAX_US 33333u              /* a longer gap counts as this much */
#define FLIGHT_NOTCHES   4                   /* wheel notches to double the zoom */
#define GLIDE_DRAG       55                  /* omega, 1/s: a window under the hand */
#define GLIDE_SNAP       24                  /* ... on its way to a new place */

typedef struct { double x, v, to; } flight_axis_t;
typedef struct {
    bool on, going;                          /* moving; on a flight to a given view */
    flight_axis_t ox, oy, lz;                /* beside the path, and log2 of the zoom */
    double wx, wy, ax, ay;                   /* the path: x = wx - ax / zoom */
    double hold;                             /* omega of ox and oy */
    camera_t to;
} flight_t;

void flight_set_omega(u32 milli);                                  /* 1/s in 1/1000: how eagerly it flies and zooms */
void flight_stop(flight_t *f);                                     /* stay where it is */
void flight_go(flight_t *f, const camera_t *now, const camera_t *to);
void flight_zoom(flight_t *f, const camera_t *now, i32 notches, i32 sx, i32 sy);   /* > 0 comes closer, around (sx, sy) */
void flight_pan(flight_t *f, const camera_t *now, i32 dx, i32 dy); /* the world follows the hand by dx, dy pixels */
void flight_target(const flight_t *f, const camera_t *now, camera_t *out);
/* Move the camera by dt. False once it is at rest, exactly on its target. */
bool flight_step(flight_t *f, camera_t *cam, u32 dt_us);

/* A window on its way to another place: its left, top, right and bottom edges. */
typedef struct { bool on; i32 at[4]; flight_axis_t e[4]; } glide_t;
bool glide_step(glide_t *g, i32 edge[4], const i32 to[4], i32 omega, u32 dt_us);   /* false once there */

#endif
