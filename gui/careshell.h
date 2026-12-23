/* gui/careshell.h -- CareShell: the desktop's own UI in a task of its own.
 *
 * The bars, Home, the toasts and the popovers are drawn, and their clicks and
 * keys looked at, by the "careshell" task. The compositor (the GUI task) hands
 * it a piece of work with careshell_call() and waits for it, so the two never run
 * at once and share the back buffer without locks. If the shell faults, or does not
 * come back, the task ends there, the compositor carries on with the frame, and
 * the shell starts again (shellguard.h says when). The pictures of the bars belong to
 * the compositor: they stay up, without taking clicks, until the shell is back.
 *
 * What the shell decides is done by the compositor: anything that opens, moves or
 * closes windows or runs a dialog goes through careshell_post(). */
#ifndef CAREOS_CARESHELL_H
#define CAREOS_CARESHELL_H
#include "gui.h"
#include "layers.h"

#define SHELL_HANG_MS 3000u     /* work that takes longer has hung */

void careshell_start(void);
/* Runs fn(arg) in the shell task; at once when that is the caller, or before
 * the task exists (the login screen). False: the shell is down, or died in fn. */
bool careshell_call(void (*fn)(void *), void *arg);
bool careshell_up(void);
bool careshell_busy(void);      /* the compositor is waiting for it now */
u32  careshell_deaths(void);

/* Once the current piece of work is over, in the compositor. */
void careshell_post(void (*fn)(u32 a, u32 b), u32 a, u32 b);
void careshell_post_text(void (*fn)(const char *), const char *s);
void careshell_flush(void);

bool careshell_fault(registers_t *r);   /* kernel/gdt_idt.c */
void careshell_irq(registers_t *r);     /* kernel/scheduler.c, every tick */
bool careshell_qa_key(char c);          /* QA builds: Ctrl+Alt+Y crashes it, Ctrl+Alt+U hangs it */

/* ---- The layers (gui/taskbar.c fills them in) -------------------------------- */
enum { SHELL_BAR, SHELL_RAIL, SHELL_CMD, SHELL_BARS };     /* Classic has only the first */
/* The part of the screen the bars leave free. */
rect_t shell_free(void);
/* The bars' last pictures (taskbar_draw makes new ones when what they show has changed). */
void shell_bars_show(void);
/* The bars slide away for a window in full screen, and back (gui/barpeek.h). True
 * while they move; what they cross is damaged. */
bool shell_bars_slide(const mouse_t *m);
/* Damage the bars whose picture is out of date; false when none is. */
bool shell_bars_stale(void);
/* Where a popover of height h goes, rise pixels from its place, and the room there is for one. */
i32 shelf_pop_y(i32 h, i32 rise);
i32 shelf_pop_room(void);
/* The pointer moved along the bars: what that can change. */
void shell_hover_damage(void);
void shelf_toggle_command(void);
/* Forget every open popover and press (the shell died). */
void shelf_reset(void);

#endif
