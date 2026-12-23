/* CareOS gui/wl/wl_apps.h -- which Linux program is which: the .desktop files
 * on the Linux disk, their icons, and what a window or a Home entry is called.
 * A program has a number (window_t.prog); 0 is "some Linux program". */
#ifndef CAREOS_WL_APPS_H
#define CAREOS_WL_APPS_H
#include "gui.h"

const char *wl_prog_name(u32 prog);
void wl_prog_icon(u32 prog, i32 x, i32 y, i32 size);
u32  wl_prog_of(const char *app_id);           /* the program a window with this app_id belongs to */
void wl_prog_start(u32 prog);                  /* says so itself if it cannot */
u32  wl_prog_installed(const char *id);        /* the one with this .desktop file; 0: not on the disk */
int  wl_prog_run(u32 prog, const char *opt, const char *arg, u32 *session);     /* now, by the desktop; opt and arg may be 0; a Linux error */
bool wl_prog_multi(u32 prog);                  /* it can have several windows (its .desktop file offers a new one) */
u32  wl_prog_flow(u32 prog);                   /* where a window it opens now belongs: the Flow it was just started from, else the one in front */
u32  wl_home_count(void);                      /* the programs Home shows, by name */
u32  wl_home_prog(u32 i);
void wl_apps_register(void);                   /* Universal Search */

/* gui/taskbar.c, for every window */
const char *shell_win_name(const window_t *w);
void shell_win_icon(const window_t *w, i32 x, i32 y, i32 size);
static inline bool shell_same_app(const window_t *a, const window_t *b) { return a->app == b->app && a->prog == b->prog; }
#endif
