/* CareOS gui/deskdrag.h -- what the pointer does on the bare desktop.
 *
 * Left drag: a selection box; the windows it touches are selected, and
 * dragging any selected window moves them all. Right drag: a box, then a
 * menu of apps; the one picked opens filling the box (on the canvas, in
 * world space, so it lands where it was drawn). Right click: the desktop
 * menu (New, Change background, ...). Positions are screen pixels. */
#ifndef CAREOS_DESKDRAG_H
#define CAREOS_DESKDRAG_H

#include "gui.h"

/* A press on the bare desktop (nothing else took it). Records where a drag
 * might start; the press itself still goes to the desktop as before. */
void deskdrag_press(const mouse_t *m);
/* A drag or a pending click is under way: it takes every event until the
 * button is let go. True when it used this one. */
bool deskdrag_handle_mouse(mouse_t *m);
bool deskdrag_active(void);
void deskdrag_draw(void);                   /* the box and the selection rings */

/* Selection of windows (window_t.selected). */
void deskdrag_select_none(void);
u32  deskdrag_selected(void);               /* how many */

#endif
