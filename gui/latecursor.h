/* gui/latecursor.h -- the compositor task: the pointer keeps moving at 60 Hz
 * while an app is busy.
 *
 * The desktop loop composes the frames, and it also calls the apps. When an app
 * takes longer than a frame, this high-priority task wakes on the 16 ms tick,
 * interrupts it, and moves the arrow on the finished picture. Between
 * frame_begin and frame_end, in dialogs and on the login screens it does
 * nothing: then the back buffer is somebody else's. */
#ifndef CAREOS_LATECURSOR_H
#define CAREOS_LATECURSOR_H
#include "gui.h"

void latecursor_start(void);                       /* create the task (once) */
void latecursor_frame_begin(i32 x, i32 y);         /* the pointer will be drawn here in this frame */
/* Keep what is under the pointer and draw it, in every pass of the frame, last of
 * all. tint: the night light strength the frame got, 0 = none. */
void latecursor_draw(u32 tint);
void latecursor_frame_end(void);                   /* after the flip */
void latecursor_lift(u32 *px);                     /* px, a copy of the screen: without the arrow */
void latecursor_drop(void);                        /* the screen changed behind its back */
bool latecursor_pos(i32 *x, i32 *y);               /* where the arrow is now; false: unknown */
u32  latecursor_moves(void);                       /* moves made so far */
rect_t pointer_box(i32 x, i32 y);                  /* everything a pointer at (x, y) may cover */

#endif
