/* =============================================================================
 * CareOS gui/clipboard.h -- system-wide clipboard (text, image, file path)
 *
 * One clipboard for the whole desktop. Every copy/cut pushes an entry onto a
 * history ring (newest first); entries can be pinned so they survive eviction
 * and "clear". The newest entry is the "current" one that Ctrl+V pastes.
 *
 * App-facing API (all callable from apps/ and gui/):
 *   clip_set_text / clip_set_file / clip_set_image   -- Copy / Cut
 *   clip_kind / clip_text / clip_image / clip_is_cut -- Paste
 *   clip_register_app(app, copy_fn, paste_fn)        -- opt in to the central
 *        Ctrl+C / Ctrl+X / Ctrl+V dispatch done by wm_handle_key()
 *   clip_popup_*                                     -- history popup (Win+V,
 *        Ctrl+Shift+V), driven from gui_run()
 *
 * The legacy g_clipboard / g_clipboard_len / g_clipboard_is_cut globals are
 * kept as a mirror of the current text/file entry so old code keeps working.
 * ============================================================================= */
#ifndef CAREOS_CLIPBOARD_H
#define CAREOS_CLIPBOARD_H

#include "kernel.h"
#include "gui.h"

#define CLIP_HISTORY_MAX 16
#define CLIP_TEXT_MAX    32768u
#define CLIP_IMAGE_MAX_PIXELS (512u * 512u)

typedef enum { CLIP_NONE = 0, CLIP_TEXT, CLIP_IMAGE, CLIP_FILE } clip_kind_t;

typedef struct {
    clip_kind_t kind;
    bool        pinned;
    bool        cut;          /* file entries: paste should move, not copy */
    u32         len;          /* text/file: bytes (no NUL) */
    char       *data;         /* text or path, NUL-terminated, kmalloc'd */
    u32        *px;           /* image: w*h 0x00RRGGBB, kmalloc'd */
    u32         w, h;
    app_id_t    src;          /* app that produced it (APP_NONE = system) */
    u32         stamp;        /* timer_ms() at copy */
} clip_item_t;

/* -- Copy / cut ------------------------------------------------------------ */
bool clip_set_text(const char *s, u32 len, bool cut);
bool clip_set_file(const char *path, bool cut);
bool clip_set_image(const u32 *px, u32 w, u32 h);   /* pixels are copied */
/* Tag the next clip_set_* with the producing app (set by the central hook). */
void clip_set_source(app_id_t app);

/* -- Paste ----------------------------------------------------------------- */
u32  clip_serial(void);                                /* goes up whenever something is copied */
clip_kind_t clip_kind(void);                        /* of the current entry */
const char *clip_text(u32 *len);                    /* text or file path; NULL if none */
const u32  *clip_image(u32 *w, u32 *h);             /* NULL unless current is an image */
bool        clip_is_cut(void);
void        clip_clear_cut(void);                   /* after a move-paste */

/* Paste override: while active clip_kind/clip_text/clip_image report the given
 * payload instead of the history (used by drag-and-drop to reuse paste code
 * without polluting the history). */
void clip_override_text(clip_kind_t kind, const char *data, u32 len);
void clip_override_image(const u32 *px, u32 w, u32 h);
void clip_override_end(void);

/* -- History --------------------------------------------------------------- */
u32               clip_count(void);
const clip_item_t *clip_at(u32 i);                  /* 0 = newest */
bool clip_promote(u32 i);                           /* make entry i current */
void clip_pin_toggle(u32 i);
void clip_delete(u32 i);
void clip_clear_unpinned(void);

/* -- Per-app Ctrl+C / X / V ------------------------------------------------ */
typedef bool (*clip_copy_fn)(window_t *w, bool cut);   /* true = handled */
typedef bool (*clip_paste_fn)(window_t *w);            /* true = handled */
void clip_register_app(app_id_t app, clip_copy_fn copy, clip_paste_fn paste);
void clip_wire_builtin_apps(void);                     /* gui/clip_wire.c */
/* Called by wm_handle_key() first; true = consumed. c is the control code
 * (0x03 copy, 0x18 cut, 0x16 paste). */
bool clip_app_key(window_t *w, char c);

/* -- History popup --------------------------------------------------------- */
void clip_popup_toggle(void);
bool clip_popup_visible(void);
void clip_popup_draw(const mouse_t *m);
void clip_popup_handle_key(char c);
bool clip_popup_handle_mouse(mouse_t *m);              /* true = consumed */

/* Terminal "clip" command helper: writes a one-line summary of entry i. */
void clip_describe(u32 i, char *out, u32 cap);

#endif
