/* gui/dnd_wire.c -- built-in drop targets (see dnd.h).
 * Text-ish apps reuse their Ctrl+V code: the payload is installed as a
 * temporary paste override and a Ctrl+V is sent to the target window, so the
 * clipboard history is left untouched. */
#include "dnd.h"
#include "clipboard.h"
#include "fassoc.h"

bool app_files_drop(window_t *w, const dnd_payload_t *p, i32 x, i32 y);

static bool drop_as_paste(window_t *w, const dnd_payload_t *p, i32 x, i32 y) {
    (void)x; (void)y;
    if (p->type == DND_IMAGE) clip_override_image(p->px, p->w, p->h);
    else clip_override_text(p->type == DND_FILE ? CLIP_FILE : CLIP_TEXT, p->data, p->len);
    wm_handle_key(0x16, w);
    clip_override_end();
    return true;
}

static bool drop_editor(window_t *w, const dnd_payload_t *p, i32 x, i32 y) {
    if (p->type == DND_FILE) {
        fs_node_t *f = vfs_resolve_path(p->data);
        if (f && f->type == FS_FILE) return fassoc_open_with(p->data, APP_EDITOR);
    }
    return drop_as_paste(w, p, x, y);
}

static bool drop_photos(window_t *w, const dnd_payload_t *p, i32 x, i32 y) {
    if (p->type == DND_FILE) {
        const char *b = kstrrchr(p->data, '/');
        const char *m = fassoc_mime_for(b ? b + 1 : p->data);
        if (kstrncmp(m, "image/", 6) != 0) return false;
        return fassoc_open_with(p->data, APP_PHOTOS);
    }
    return drop_as_paste(w, p, x, y);
}

void dnd_wire_builtin_targets(void) {
    dnd_register_target(APP_TERMINAL, DND_TEXT | DND_FILE | DND_URL, drop_as_paste);
    dnd_register_target(APP_NOTES,    DND_TEXT | DND_FILE | DND_URL, drop_as_paste);
    dnd_register_target(APP_EDITOR,   DND_TEXT | DND_FILE | DND_URL, drop_editor);
    dnd_register_target(APP_BROWSER,  DND_TEXT | DND_URL,            drop_as_paste);
    dnd_register_target(APP_CALC,     DND_TEXT,                      drop_as_paste);
    dnd_register_target(APP_PAINT,    DND_IMAGE,                     drop_as_paste);
    dnd_register_target(APP_PHOTOS,   DND_IMAGE | DND_FILE,          drop_photos);
    dnd_register_target(APP_FILES,    DND_FILE | DND_TEXT, app_files_drop);
}
