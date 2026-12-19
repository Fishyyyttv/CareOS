/* gui/camera.h -- the spatial canvas's camera (pure, fixed point, host-tested).
 *
 * A window's rect is its place in the world, in pixels at zoom 1. The camera
 * looks at one world point, shown in the middle of the screen:
 *     sx = (wx - cam.x) * zoom + screen_w / 2
 * Positions and zoom are Q16. At camera_home() the screen shows the world one
 * to one from (0, 0), which is the classic desktop. */
#ifndef CAREOS_CAMERA_H
#define CAREOS_CAMERA_H
#include "pure.h"

#define CAMERA_ONE       65536u
#define CAMERA_ZOOM_MIN  (CAMERA_ONE / 16u)
#define CAMERA_ZOOM_MAX  (CAMERA_ONE * 4u)
#define CAMERA_LIMIT     ((i64)1000000 << 16)
#define CAMERA_MIP_MAX   4u

typedef struct { i64 x, y; u32 zoom; i32 sw, sh; } camera_t;
typedef struct { i32 x0, y0, x1, y1; } camera_box_t;          /* half open, screen pixels */

void camera_home(camera_t *c, i32 sw, i32 sh);
bool camera_is_home(const camera_t *c);
void camera_set(camera_t *c, i64 x, i64 y, u32 zoom);          /* clamped to the limits */

i64 camera_sx(const camera_t *c, i32 wx);                      /* Q16 screen position */
i64 camera_sy(const camera_t *c, i32 wy);
/* The pixels a world rectangle covers. Rectangles that touch in the world touch here. */
camera_box_t camera_box(const camera_t *c, i32 wx, i32 wy, i32 w, i32 h);
void camera_to_world(const camera_t *c, i32 sx, i32 sy, i32 *wx, i32 *wy);   /* the unit under a pixel's middle */

/* Once the camera rests: a zoom within 2 % of 1 becomes 1, and world point
 * (wx, wy), the focused window's corner, moves onto a whole pixel. */
void camera_snap(camera_t *c, i32 wx, i32 wy);

/* Mip level for a zoom (0 = full size), and for scale_bilinear(): the Q16 column
 * of that level under screen column sx for a picture whose left edge is at wx,
 * and the step per screen pixel. The same for rows with camera_v. */
u32 camera_mip_level(u32 zoom);
i64 camera_u(const camera_t *c, i32 wx, i32 sx, u32 level);
i64 camera_v(const camera_t *c, i32 wy, i32 sy, u32 level);
u32 camera_sample_step(const camera_t *c, u32 level);

/* The camera through which something centred on world point (hx, hy) looks
 * `scale` times its size and centred on (cx, cy) instead. All Q16. */
camera_t camera_through(const camera_t *c, i64 hx, i64 hy, i64 cx, i64 cy, u32 scale);
/* The box to go to from (x, y): dir 0 left, 1 right, 2 up, 3 down. -1 if there is none. */
int camera_nearest(const camera_box_t *box, int n, int skip, i32 x, i32 y, int dir);

#endif
