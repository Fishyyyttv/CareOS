/* =============================================================================
 * CareOS gui/dnd.h -- drag and drop between windows
 *
 * Source side (an app, on a left click):
 *     dnd_arm_file(w, path, mouse_x, mouse_y);        // or _text/_url/_image
 *   The drag only begins once the pointer moves a few pixels with the button
 *   held, so ordinary clicks are unaffected.
 *
 * Target side (once at start-up, see dnd_wire_builtin_targets()):
 *     dnd_register_target(APP_NOTES, DND_TEXT | DND_FILE, my_drop_fn);
 *   my_drop_fn(window, payload, x, y) returns true if it consumed the drop.
 *   While a drag hovers a window whose app accepts the payload type, the window
 *   is outlined and the ghost chip shows a "+"; otherwise the chip shows "x".
 *
 * gui_run() calls dnd_handle_mouse / dnd_handle_key / dnd_draw.
 * ============================================================================= */
#ifndef CAREOS_DND_H
#define CAREOS_DND_H

#include "kernel.h"
#include "gui.h"

#define DND_TEXT   0x01u
#define DND_FILE   0x02u      /* data = absolute VFS path */
#define DND_IMAGE  0x04u      /* px/w/h, 0x00RRGGBB */
#define DND_URL    0x08u      /* data = URL text */

typedef struct dnd_payload {
    u32       type;           /* exactly one DND_* bit */
    char      label[48];      /* shown on the drag ghost */
    char     *data;           /* text / path / url, NUL-terminated (owned by dnd) */
    u32       len;
    char     *more;           /* DND_FILE: all of them, one to a line, when there are several; else NULL */
    u32      *px;             /* image pixels (owned by dnd) */
    u32       w, h;
    window_t *src;            /* source window (may be NULL) */
    app_id_t  src_app;
} dnd_payload_t;

typedef bool (*dnd_drop_fn)(window_t *target, const dnd_payload_t *p, i32 x, i32 y);

void dnd_register_target(app_id_t app, u32 accept_mask, dnd_drop_fn fn);
void dnd_wire_builtin_targets(void);                 /* gui/dnd_wire.c */

bool dnd_arm_text (window_t *src, const char *text, u32 len, const char *label, i32 x, i32 y);
bool dnd_arm_url  (window_t *src, const char *url, i32 x, i32 y);
bool dnd_arm_file (window_t *src, const char *path, i32 x, i32 y);
bool dnd_arm_files(window_t *src, const char *paths, u32 n, i32 x, i32 y);     /* n paths, one to a line */
bool dnd_arm_image(window_t *src, const u32 *px, u32 w, u32 h, const char *label, i32 x, i32 y);

bool dnd_active(void);                               /* a drag is in flight */
void dnd_cancel(void);
bool dnd_handle_mouse(mouse_t *m);                   /* true = consumed */
bool dnd_handle_key(char c);                         /* true = consumed (Esc cancels) */
void dnd_draw(const mouse_t *m);

/* Window under (x,y), topmost first; NULL if none. */
window_t *dnd_window_at(i32 x, i32 y);

#endif
