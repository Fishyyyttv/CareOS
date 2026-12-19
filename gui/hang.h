/* gui/hang.h -- "Not responding": a watchdog for apps that stop answering.
 *
 * CareOS apps are not separate processes: every window's draw, key and click
 * handler is a function the desktop calls on its own thread. So an app that
 * loops forever stops the desktop with it, and no scheduler trick can keep the
 * desktop drawing *while* the app's call is still running. What this module
 * does instead, honestly:
 *
 *   - Every call into an app (draw, key, click, close) runs under a guard that
 *     notes when it started (HANG_GUARD_BEGIN/END).
 *   - The timer interrupt checks the guard. A call that has run HANG_MS without
 *     returning is interrupted: the interrupt returns into hang_escape(), which
 *     unwinds to the guard (setjmp/longjmp). The desktop carries on from there.
 *     Kernel critical sections run with interrupts off (the heap among them),
 *     so the unwind never lands inside one; locks an app takes with interrupts
 *     on, and memory it had allocated in that call, are lost.
 *   - The window is marked: its content is not drawn and it gets no input; it
 *     dims and says "<App> is not responding" with Wait and Close. Wait lets the
 *     app run again (and the watchdog watches again); Close ends the window.
 *
 * So one frozen app costs HANG_MS of frozen desktop once, not forever. */
#ifndef CAREOS_HANG_H
#define CAREOS_HANG_H
#include "gui.h"
#include "../include/libc/setjmp.h"

#define HANG_MS 6000u        /* above native_run's own 5 s limit for a terminal program */

/* 0: the window is marked not responding (skip the call); 1: guard armed
 * (call setjmp); 2: already inside a guard (just call). */
int      hang_begin(window_t *w, bool force);
void     hang_end(void);
bool     hang_in_app(void);   /* app code is running now, and no dialog is up */
jmp_buf *hang_jb(void);

bool hang_is_hung(const window_t *w);
void hang_draw(window_t *w, i32 x, i32 y, i32 wd, i32 ht);   /* the client area of a marked window */
bool hang_click(window_t *w, i32 mx, i32 my);                /* Wait / Close; true if the click was there */
void hang_forget(const window_t *w);                         /* the window closed */
void hang_pause(bool on);                                    /* a modal dialog's own loop is running */
void hang_qa_key(window_t *w, char c);                       /* QA builds: typing "hangnow" hangs that app */
void hang_irq(registers_t *r);                               /* timer interrupt (kernel/scheduler.c) */

/* Wraps a call into an app. Locals the guarded code changes must not be used
 * after it (a longjmp may have skipped the change). */
#define HANG_GUARD_BEGIN(w, force) { volatile int _hk = hang_begin((w), (force)); \
                                     if (_hk == 2 || (_hk == 1 && setjmp(*hang_jb()) == 0)) {
#define HANG_GUARD_END()             } if (_hk == 1) hang_end(); }

#endif
