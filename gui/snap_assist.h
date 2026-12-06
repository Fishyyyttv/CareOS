/* gui/snap_assist.h -- Snap Assist: after a window takes one half, the other
 * half offers the Flow's other windows; pick one and it fills that half. */
#ifndef CAREOS_SNAP_ASSIST_H
#define CAREOS_SNAP_ASSIST_H
#include "gui.h"

void snap_assist_offer(window_t *snapped);   /* no-op unless there is a free half and a window to put there */
bool snap_assist_active(void);
void snap_assist_close(void);
void snap_assist_draw(void);                 /* above the windows (wm_draw_all) */
bool snap_assist_mouse(mouse_t *m);          /* true: the pointer event was the picker's */
bool snap_assist_key(char c);                /* Esc, arrows, Tab, Enter */

#endif
