/* gui/alttab.h -- the Alt+Tab switcher: hold Alt, Tab steps through this Flow's
 * windows (most recently used first), Shift+Tab steps back, letting go of Alt
 * switches. Esc cancels; a click on a card switches to it. */
#ifndef CAREOS_ALTTAB_H
#define CAREOS_ALTTAB_H
#include "gui.h"

bool alttab_tab(bool back);          /* Alt+Tab / Alt+Shift+Tab arrived; false: nothing to switch to */
bool alttab_active(void);
bool alttab_poll(void);              /* every frame: commits when Alt is up; true if it changed anything */
bool alttab_key(char c);             /* keys while it is open (Esc, arrows, Enter) */
bool alttab_mouse(mouse_t *m);       /* true: the pointer event was the switcher's */
void alttab_draw(void);              /* above the Shelf */

#endif
