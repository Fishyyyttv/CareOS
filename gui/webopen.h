/* CareOS gui/webopen.h -- the one way to open the browser, an address or a page:
 * Firefox, or CareOS's own browser when Firefox is not there, does not start,
 * or is not what the user picked (Settings > Default apps).
 * Callers only leave a wish; the desktop's loop sees to it (webopen_tick). */
#ifndef CAREOS_WEBOPEN_H
#define CAREOS_WEBOPEN_H
#include "gui.h"

u32  webopen_firefox(void);                   /* its number (wl_apps.h); 0: not on this machine */
bool webopen_is_firefox(void);                /* it is there and it is the user's browser */
void webopen(const char *text);               /* an address or words to search for; "": the browser, in front */
bool webopen_file(const char *path);          /* a page in Files; false: only Firefox opens those, and it is not the one */
void webopen_new_window(void);                /* of Firefox, whatever the default is */
bool webopen_starting(void);                  /* Firefox is on its way, without a window yet */
extern u32 webopen_limit;                     /* ms Firefox has for its first window */
void webopen_tick(void);                      /* the desktop's loop */
void webopen_session_end(void);               /* log-out: nothing that waits opens for the next user */
void webopen_register(void);                  /* Universal Search: CareOS's own, while Firefox is the default */

/* gui/taskbar.c */
void shell_launch(app_id_t app, const char *name);
void shell_launch_own(app_id_t app, const char *name);     /* APP_BROWSER is CareOS's own, whatever the default is */
void shell_show(window_t *w);                              /* in front, and to its Flow if that is another */
void shell_come(window_t *w);                              /* in front, in this Flow */
#endif
