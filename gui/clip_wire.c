/* gui/clip_wire.c -- registers the built-in apps that take part in the central
 * Ctrl+C / Ctrl+X / Ctrl+V dispatch (clipboard.h). Notes, Editor, Terminal and
 * Files implement their own key handling on top of the clipboard API. */
#include "clipboard.h"

bool app_calc_clip_copy(window_t *w, bool cut);
bool app_calc_clip_paste(window_t *w);
bool app_browser_clip_copy(window_t *w, bool cut);
bool app_browser_clip_paste(window_t *w);
bool app_paint_clip_copy(window_t *w, bool cut);
bool app_paint_clip_paste(window_t *w);
bool app_photos_clip_copy(window_t *w, bool cut);
bool app_photos_clip_paste(window_t *w);

void clip_wire_builtin_apps(void) {
    clip_register_app(APP_CALC,    app_calc_clip_copy,    app_calc_clip_paste);
    clip_register_app(APP_BROWSER, app_browser_clip_copy, app_browser_clip_paste);
    clip_register_app(APP_PAINT,   app_paint_clip_copy,   app_paint_clip_paste);
    clip_register_app(APP_PHOTOS,  app_photos_clip_copy,  app_photos_clip_paste);
}
