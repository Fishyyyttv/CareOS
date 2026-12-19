/* gui/canvas.h -- the spatial canvas: where the desktop's camera looks.
 *
 * Off (the default, the classic desktop) the camera stays home and screen and
 * world positions are the same. The Shelf, Home, toasts, the glance and the
 * wallpaper belong to the screen and never move with the camera. */
#ifndef CAREOS_CANVAS_H
#define CAREOS_CANVAS_H
#include "gui.h"
#include "camera.h"

#define CANVAS_SMALL_ZOOM (CAMERA_ONE * 35u / 100u)   /* below this, windows refresh at 20 Hz */
#define CANVAS_SMALL_MS   50u

bool canvas_on(void);
void canvas_enable(bool on);                  /* off brings every window back onto the screen */
const camera_t *canvas_camera(void);          /* home while off, or while a window fills the screen */
void canvas_look(i64 x, i64 y, u32 zoom);     /* world point for the middle of the screen, Q16 */
void canvas_unzoom(void);                     /* zoom 1 around the same point */
void canvas_show(const window_t *w);          /* zoom 1, w in the middle */
void canvas_fit(void);                        /* every window of this Flow in view */
bool canvas_moving(void);
/* Once per loop pass: true when the camera moved or came to rest since the last call. */
bool canvas_tick(void);

void   canvas_to_world(i32 *x, i32 *y);
rect_t canvas_rect(rect_t world);             /* on the screen */
rect_t canvas_unrect(rect_t screen);          /* in the world */
void   canvas_origin(i32 *x, i32 *y);         /* world corner of the screen at zoom 1 */

u32  canvas_demo(u32 n);                      /* open n windows in a grid, 5 across; how many opened */
void canvas_demo_center(i64 *x, i64 *y);      /* the middle of that grid, Q16 */

#endif
