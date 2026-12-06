/* gui/appguard.h -- keep the desktop alive when a built-in app faults.
 *
 * Built-in apps (Notes, Files, Settings, ...) are not processes: their draw,
 * key and click functions run inside the GUI task, in ring 0. A bug in one of
 * them (a NULL pointer, a divide by zero) used to be a kernel panic. The
 * window manager now calls into an app between APPGUARD_BEGIN(w) and
 * APPGUARD_END(); if the CPU faults in between, the exception handler
 * (kernel/gdt_idt.c -> appguard_fault) unwinds to the guard point instead of
 * halting, and the next pass of the GUI loop (appguard_poll) closes the
 * window, keeps any text it held as a draft, logs the crash and asks
 * "<App> quit unexpectedly -- Reopen / Close".
 *
 * What this cannot catch is listed in appguard.c. */
#ifndef CAREOS_APPGUARD_H
#define CAREOS_APPGUARD_H
#include "libc/setjmp.h"

struct window;
typedef struct {
    jmp_buf jb;
    struct window *w;
    void   *task;
} ag_frame_t;

#define AG_DEPTH 8
extern ag_frame_t g_ag_stack[AG_DEPTH];

int  appguard_push(struct window *w);   /* frame index, or -1 when the stack is full */
int  appguard_depth(void);    /* current depth, restored after an outer (hang) unwind */
void appguard_pop(int frame);

#define APPGUARD_BEGIN(win) { int _ag = appguard_push(win); \
                              if (_ag < 0 || setjmp(g_ag_stack[_ag].jb) == 0) {
#define APPGUARD_END()        } appguard_pop(_ag); }

/* kernel/gdt_idt.c: a ring-0 exception. True when it was turned into an
 * unwind to the innermost guard point (the handler then just returns). */

bool appguard_fault(registers_t *r);              /* needs kernel.h first */
bool appguard_force_closing(void);              /* wm_close: skip the Save? question */
bool appguard_crashed(const struct window *w);  /* wm_finish_close: skip the app's close */

/* GUI loop: show a pending crash dialog or the last-boot panic note. True
 * when the screen needs a full redraw. */
bool appguard_poll(void);
void appguard_session_started(void);     /* sign-in: the panic note may show after a moment */

/* QA builds only (CAREOS_QA_AUTOLOGIN): Ctrl+Alt+K makes the focused app
 * fault on purpose, Ctrl+Alt+Shift+K panics the kernel, Ctrl+Alt+J
 * shows the panic note without one. Returns true if used. */
bool appguard_qa_key(struct window *w, char c);

#endif
