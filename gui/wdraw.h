/* gui/wdraw.h -- draws a laid-out widget (gui/cwidget.h) into a see-through picture. */
#ifndef CAREOS_WDRAW_H
#define CAREOS_WDRAW_H
#include "gui.h"
#include "cwidget.h"

#define WIMG_MAX 4
typedef struct { char path[CW_STR]; i32 w, h; u32 *px; bool bad; u32 used; } wimg_t;     /* a picture file at the size it is shown */

typedef struct {
    const cw_scene_t *s;
    int   hover, focus;                /* items, -1 */
    const char *typed;                 /* what the focused input holds */
    wimg_t *img;                       /* WIMG_MAX of them */
    u32   load_us;                     /* out: spent reading picture files, which does not count as drawing */
} wdraw_t;

void wdraw_measure(void *u, const char *s, u32 font, i32 size, bool bold, i32 wrap_w, i32 *w, i32 *h);
/* Draws the part `box` of the widget into px, 0xAARRGGBB, s->w to a row. False: no memory. */
bool wdraw_box(wdraw_t *d, rect_t box, u32 *px);
bool wdraw_icon_known(const char *name);
void wdraw_drop(wimg_t *img);          /* all WIMG_MAX */

#endif
