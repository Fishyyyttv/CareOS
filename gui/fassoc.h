/* =============================================================================
 * CareOS gui/fassoc.h -- file associations ("Open with" / default apps)
 *
 * A registry maps file extensions (and their MIME type) to the built-in apps
 * that can open them. The first handler registered for a type is its built-in
 * default; the user can override the default per type, and the override is
 * persisted in "<home>/.fassoc".
 *
 *   fassoc_register()          apps/packages add a type or another handler
 *   fassoc_open(path)          open with the default handler (false = none)
 *   fassoc_open_with(path,app) open with a specific app
 *   fassoc_chooser_open(path)  "Open with" overlay (+ "Always use this app")
 *   fassoc_defaults_toggle()   "Default apps" overlay (cycle each type's app)
 * ============================================================================= */
#ifndef CAREOS_FASSOC_H
#define CAREOS_FASSOC_H

#include "kernel.h"
#include "gui.h"

#define FASSOC_MAX_TYPES    48
#define FASSOC_MAX_HANDLERS 5

/* -- Registry -------------------------------------------------------------- */
bool fassoc_register(const char *ext, const char *mime, const char *label, app_id_t handler);
const char *fassoc_mime_for(const char *filename);      /* "application/octet-stream" if unknown */
const char *fassoc_label_for(const char *filename);     /* "File" if unknown */
app_id_t    fassoc_default_app(const char *filename);   /* user override, else built-in; APP_NONE if unknown */
u32         fassoc_handlers(const char *filename, app_id_t *out, u32 max);
bool        fassoc_set_default(const char *ext, app_id_t app);   /* persists */
const char *fassoc_app_name(app_id_t app);              /* "Editor" ... */
app_id_t    fassoc_app_from_name(const char *name);     /* case-insensitive, APP_NONE if none */

/* Enumeration (for settings UIs / the terminal "assoc" command). */
u32  fassoc_type_count(void);
bool fassoc_type_at(u32 i, const char **ext, const char **mime, const char **label, app_id_t *def);

/* -- Opening --------------------------------------------------------------- */
bool fassoc_open(const char *path);
bool fassoc_open_with(const char *path, app_id_t app);
bool fassoc_line(char *out, u32 cap, const char *before, const char *path);   /* BEFORE "PATH", as the Terminal reads it; false: does not fit */

/* -- Overlays (driven from gui_run) ---------------------------------------- */
void fassoc_chooser_open(const char *path);
void fassoc_defaults_toggle(void);
bool fassoc_ui_visible(void);
void fassoc_ui_draw(const mouse_t *m);
void fassoc_ui_handle_key(char c);
bool fassoc_ui_handle_mouse(mouse_t *m);

/* App entry points used by the opener (implemented in apps/). */
bool app_editor_open_path(window_t *w, const char *path);

#endif
