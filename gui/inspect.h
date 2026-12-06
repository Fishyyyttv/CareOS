/* gui/inspect.h -- the pixel inspector (Care+Shift+G). */
#ifndef CAREOS_INSPECT_H
#define CAREOS_INSPECT_H
#include "gui.h"

extern bool g_inspect_on;
void inspect_toggle(void);
void inspect_frame_begin(void);
void inspect_note_slow(i32 x, i32 y, i32 w, i32 h);
static inline void inspect_note(i32 x, i32 y, i32 w, i32 h) { if (g_inspect_on) inspect_note_slow(x, y, w, h); }
void inspect_container_slow(i32 x, i32 y, i32 w, i32 h);
/* A window or client area: sized by the user, so exempt, but a parent for positions. */
static inline void inspect_container(i32 x, i32 y, i32 w, i32 h) { if (g_inspect_on) inspect_container_slow(x, y, w, h); }
void inspect_draw(const mouse_t *m);

#endif
