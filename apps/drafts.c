/* apps/drafts.c -- see drafts.h. */
#include "apps_common.h"
#include "drafts.h"
#include "klog.h"
#include "../gui/wl/wl_careos.h"

static fs_node_t *drafts_dir(bool create) {
    char home[64]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h || h->type != FS_DIR) return NULL;
    fs_node_t *d = vfs_find(h, ".drafts");
    if (!d && create) d = vfs_mkdir(h, ".drafts");
    return d && d->type == FS_DIR ? d : NULL;
}

static void draft_name(const char *app, char *out) {
    u32 n = 0;
    for (; app[n] && n < 24; n++) out[n] = app[n];
    out[n] = '\0';
    kstrcat(out, ".draft");
}

bool draft_exists(const char *app) {
    fs_node_t *d = drafts_dir(false);
    char nm[40]; draft_name(app, nm);
    fs_node_t *f = d ? vfs_find(d, nm) : NULL;
    return f && f->size;
}

void draft_clear(const char *app) {
    fs_node_t *d = drafts_dir(false);
    if (!d) return;
    char nm[40]; draft_name(app, nm);
    fs_node_t *f = vfs_find(d, nm);
    if (f) vfs_delete(f);
}

bool draft_write(const char *app, const draft_doc_t *docs, u32 n) {
    if (!n) { draft_clear(app); return true; }
    u32 need = draft_size(docs, n) + 1;
    if (need > FS_FILE_MAX_BYTES) return false;
    char *buf = (char *)kmalloc(need);
    if (!buf) return false;
    u32 len = draft_encode(docs, n, buf, need);
    bool ok = false;
    fs_node_t *d = len ? drafts_dir(true) : NULL;
    if (d) {
        char nm[40]; draft_name(app, nm);
        fs_node_t *f = vfs_find(d, nm);
        if (!f) f = vfs_mkfile(d, nm);
        ok = f && vfs_write_atomic(f, buf, len) == (int)len;
    }
    kfree(buf);
    if (!ok) klog(KLOG_WARNING, "drafts", "could not keep the %s draft", app);
    return ok;
}

int draft_read(const char *app, draft_doc_t *docs, u32 max, char paths[][DRAFT_PATH_MAX], char **hold) {
    *hold = NULL;
    fs_node_t *d = drafts_dir(false);
    if (!d) return 0;
    char nm[40]; draft_name(app, nm);
    fs_node_t *f = vfs_find(d, nm);
    if (!f || !f->size) return 0;
    char *buf = (char *)kmalloc(f->size + 1);
    if (!buf) return 0;
    kmemcpy(buf, vfs_file_str(f), f->size);
    buf[f->size] = '\0';
    int n = draft_decode(buf, f->size, docs, max, paths);
    if (n <= 0) {
        if (n < 0) klog(KLOG_WARNING, "drafts", "the %s draft is damaged; ignored", app);
        kfree(buf);
        return 0;
    }
    *hold = buf;
    return n;
}

bool app_close_query(window_t *w) {
    if (!w) return true;
    switch (w->app) {
    case APP_EDITOR: return app_editor_close_query(w);
    case APP_LINUX:  return app_linux_close_query(w);
    default: return true;            /* Notes saves on its own; the others hold nothing unsaved */
    }
}

bool app_salvage(window_t *w) {
    if (!w) return false;
    switch (w->app) {
    case APP_EDITOR: return app_editor_write_draft(w);
    case APP_NOTES:  return app_notes_salvage(w);
    default: return false;
    }
}
