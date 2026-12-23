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
void canvas_look(i64 x, i64 y, u32 zoom);     /* at once; world point for the middle of the screen, Q16 */
/* These fly there (gui/flight.h), or go at once with Reduce motion. */
void canvas_unzoom(void);                     /* zoom 1 around the same point */
void canvas_show(const window_t *w);          /* zoom 1, w in the middle */
void canvas_screen_changed(void);             /* another resolution: the view keeps its corner */
void canvas_fit(void);                        /* every window of this Flow in view */
void canvas_see_all(void);                    /* the overview: this Flow, and from there all of them */
void canvas_tidy(void);                       /* lays this Flow's windows out without overlaps and shows them */

/* Each Flow is a region of the canvas (gui/flowmap.h). Where it starts; (0, 0) when the canvas is off. */
void canvas_region(u32 flow, i32 *x, i32 *y);
void canvas_flow_go(u32 from, u32 to);        /* the camera is at once where it last was in Flow to */
void canvas_flow_swap(void);                  /* back to what it showed before that, and again */
void canvas_flow_removed(u32 flow);
void canvas_draw_regions(void);               /* their names and borders, from far enough away */
void canvas_next(int dir);                    /* focus the nearest window to the left 0, right 1, up 2, down 3 */
void canvas_reveal(const window_t *w);        /* canvas_show, unless it is already well in view */
void canvas_zoom(i32 notches, i32 sx, i32 sy);/* > 0 closer; the point under (sx, sy) stays put */
/* Wheel and panning. True when the canvas used the event. care: the Care key is held. */
bool canvas_handle_mouse(mouse_t *m, bool care);
bool canvas_panning(void);
bool canvas_moving(void);
/* Once per loop pass: true when the camera moved or came to rest since the last call. */
bool canvas_tick(void);

void   canvas_to_world(i32 *x, i32 *y);
rect_t canvas_rect(rect_t world);             /* on the screen */
rect_t canvas_unrect(rect_t screen);          /* in the world */
void   canvas_origin(i32 *x, i32 *y);         /* world corner of the screen at zoom 1, where the camera is going */

u32  canvas_demo(u32 n);                      /* open n windows in a grid, 5 across; how many opened */
void canvas_demo_center(i64 *x, i64 *y);      /* the middle of that grid, Q16 */

#endif
