/* gui/barpeek.h -- when the taskbar shows itself over a full-screen window. Pure, host-tested.
 *
 * In full screen the bar is away. The pointer resting on the screen's bottom edge
 * for PEEK_REST_MS brings it back; passing over the edge does not. It stays while
 * the pointer is on it or one of its menus is open, and leaves PEEK_AWAY_MS after. */
#ifndef CAREOS_BARPEEK_H
#define CAREOS_BARPEEK_H
#include "pure.h"

#define PEEK_REST_MS 1800u           /* and a moment to slide up: two seconds in all */
#define PEEK_AWAY_MS 350u
#define PEEK_EDGE    3               /* px from the bottom that count as the edge */

typedef struct { bool full, shown, timing; u32 since; } barpeek_t;

/* full: a window has the whole screen. edge: the pointer is on the bottom edge, no
 * button down. over: it is on the bar. hold: a menu of the bar is open. Returns
 * whether the bar should be in sight. */
bool barpeek_step(barpeek_t *p, bool full, bool edge, bool over, bool hold, u32 now);

#endif
