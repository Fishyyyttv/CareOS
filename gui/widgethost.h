/* gui/widgethost.h -- the widgets on the desktop: .cwidget files that are read,
 * shown, kept up to date and read again when they are saved (docs/spatial/WIDGETS.md).
 *
 * A widget is a picture of its own. It is worked out and drawn in CareShell, and only
 * when something it shows has changed; the compositor puts the picture where it
 * belongs. Widgets below the windows are part of the cached desktop, so one that does
 * not change costs nothing. A file with a mistake leaves the last good version up. */
#ifndef CAREOS_WIDGETHOST_H
#define CAREOS_WIDGETHOST_H
#include "gui.h"

#define WH_MAX 24
typedef struct {
    char name[32], title[32], path[96], err[112];
    bool user, on, shown, paused;      /* user: from ~/Widgets. shown: there is a good version of it on the desktop */
    u32  err_line, draws, mean_us, worst_us;
} wh_info_t;

void widgethost_start(void);                        /* the built-in ones, into /system/widgets */

/* ---- The desktop loop --------------------------------------------------------------- */
enum { WH_IDLE, WH_PART, WH_WHOLE };
int  widgethost_tick(const mouse_t *m, u32 now);    /* before a frame: what changed is damaged (PART), or needs a whole frame */
void widgethost_bake(void);                         /* the desktop picture is being made: those below the windows go on it */
void widgethost_draw(bool overlay);                 /* those above the windows; overlay: above the bars too */
bool widgethost_mouse(mouse_t *m, bool below);      /* below: the ones under the windows. True: it was for a widget */
bool widgethost_dragging(void);                     /* a slider */
bool widgethost_key(char c);                        /* true: it went into a widget's field */

/* ---- Settings and the Terminal -------------------------------------------------------- */
u32  widgethost_count(void);
bool widgethost_info(u32 i, wh_info_t *out);
int  widgethost_find(const char *name);             /* -1 */
void widgethost_set(u32 i, bool on);                /* kept in ~/.widgets; also wakes a paused one */
const char *widgethost_edit(u32 i);                 /* opens the file; a built-in one is copied to ~/Widgets first. What went wrong, or NULL */
void widgethost_reload(void);

#endif
