/* CareOS gui/wl/wl_careos.h -- Linux programs' windows on the CareOS desktop:
 * the compositor core (wl_core.h) wired to the window manager, the keyboard,
 * the pointer, the clipboard and the sockets Linux programs connect to.
 * Everything runs in the desktop's own task. */
#ifndef CAREOS_WL_CAREOS_H
#define CAREOS_WL_CAREOS_H
#include "gui.h"

/* the desktop's loop (gui/gui.c) */
bool wl_win_pump(void);                       /* listen, read, catch up with window sizes; true: something to draw */
void wl_win_keys(bool to_programs);           /* the keys the desktop left over; false: an overlay has the keyboard */
bool wl_win_pointer_held(mouse_t *m);         /* a button pressed in a program is still down: it keeps the pointer */
bool wl_win_pointer_popup(mouse_t *m);        /* the pointer is on a program's menu */
bool wl_win_pointer_done(mouse_t *m);         /* after all handlers; true: the cursor looks different */
void wl_win_frame(void);                      /* on every beat, once the picture is out */
void wl_win_flush(void);                      /* before the desktop sleeps */
void wl_win_popups_draw(void);
void wl_win_pause(void);                      /* the lock screen is coming up */
void wl_win_session_end(void);                /* the user logged out: every Linux program ends */
/* gui/dnd.c: something of CareOS's is dragged over w (NULL: over none); true: its program would take it */
struct dnd_payload;
void wl_win_drag_begin(const struct dnd_payload *p);
bool wl_win_drag(window_t *w, i32 wx, i32 wy);
void wl_win_drag_end(bool drop);
/* gui/wl/wl_portal.c: "choose a file" in a program */
void wl_portal_start(const char *bus, u32 uid);
void wl_portal_stop(void);
void wl_portal_tick(void);
void wl_downloads_tick(void);   /* what Linux programs downloaded goes into CareOS's Downloads */
void wl_win_qa(void);                         /* QA builds only: gui/wl/wl_qa.c */

/* the window manager (gui/wm.c) */
void app_linux_draw(window_t *w);
bool app_linux_close_query(window_t *w);
void app_linux_close(window_t *w);            /* the window goes now */
bool wl_win_mouse(window_t *w, mouse_t *m);   /* m in the world, over w; false: not over its content */
void wl_win_key(window_t *w);                 /* the character read last is for w's program */
void wl_win_limits(const window_t *w, i32 *minw, i32 *minh, i32 *maxw, i32 *maxh);   /* of the window; max 0 = none */
bool wl_win_news(const window_t *w, rect_t *r, i32 *vw, i32 *vh);
bool wl_win_direct(const window_t *w);                       /* its picture has a pixel for every pixel it is shown on */
u32  wm_content_scale(const window_t *w);     /* wm.c */

/* the pointer's picture (gui/mouse.c, gui/latecursor.c) */
bool wl_win_cursor_draw(i32 x, i32 y);        /* false: CareOS's own */
bool wl_win_cursor_box(i32 x, i32 y, rect_t *r);

/* starting programs (kernel/linux/lx_run.c) */
const char *const *wl_win_env(void);          /* what a program needs to find the desktop; NULL: no desktop */
bool wl_win_connected(u32 session);           /* lets waiting programs in; has this session one that connected? */

#ifdef CAREOS_QA_WL
rect_t wl_win_qa_rect(const window_t *w, i32 x, i32 y);      /* where on the screen a point of w's content is */
void wl_win_qa_size(const window_t *w, i32 *cw, i32 *ch);
u32  wl_win_qa_pictures(void);
void gui_damage_all_qa(void);
#endif
#endif
