/* apps/files_jobs.c -- see files_jobs.h. */
#include "apps_common.h"
#include "files_jobs.h"
#include "fpath.h"
#include "../kernel/recovery.h"

static u32 s_gen = 1;
u32  files_gen(void) { return s_gen; }
void files_touch(void) { s_gen++; }

/* -- The VFS under fileops ---------------------------------------------------- */
bool fnode_valid(fs_node_t *n) {
    if (!n) return false;
    if (n == vfs_root()) return true;
    if (!n->name[0] || !n->parent) return false;
    fs_node_t *p = n->parent;
    for (u32 i = 0; i < p->child_count; i++) if (p->children[i] == n) return true;
    return false;
}
static bool        v_is_dir(fo_node n) { return ((fs_node_t *)n)->type == FS_DIR; }
static u32         v_count(fo_node n) { return ((fs_node_t *)n)->child_count; }
static fo_node     v_child(fo_node n, u32 i) { fs_node_t *d = n; return i < d->child_count ? d->children[i] : NULL; }
static const char *v_name(fo_node n) { return ((fs_node_t *)n)->name; }
static u32         v_size(fo_node n) { return ((fs_node_t *)n)->size; }
static fo_node     v_parent(fo_node n) { return ((fs_node_t *)n)->parent; }
static fo_node     v_find(fo_node d, const char *nm) { return vfs_find((fs_node_t *)d, nm); }
/* Why the last create failed, for a message people can act on: a folder
 * holds FS_DIR_MAX items, and the in-memory store a fixed number of nodes (the VFS
 * would otherwise hand back a node it could not attach). */
enum { WHY_NONE = 0, WHY_FOLDER_FULL, WHY_NO_NODES };
static u8 s_why;
static fo_node v_make(fo_node d, const char *nm, bool dir) {
    fs_node_t *p = (fs_node_t *)d;
    if (!vfs_find(p, nm) && vfs_dir_full(p)) { s_why = WHY_FOLDER_FULL; return NULL; }
    fs_node_t *n = dir ? vfs_mkdir(p, nm) : vfs_mkfile(p, nm);
    if (!n && !s_why) s_why = WHY_NO_NODES;
    return n;
}
static fo_node     v_mkdir(fo_node d, const char *nm) { return v_make(d, nm, true); }
static fo_node     v_mkfile(fo_node d, const char *nm) { return v_make(d, nm, false); }
static int v_read(fo_node f, u32 off, void *buf, u32 len) {
    fs_node_t *n = f;
    if (off + len > n->size || off + len < off) return -1;
    if (!len) return 0;
    if (!vfs_load(n) || !n->data) return -1;
    kmemcpy(buf, n->data + off, len);
    return (int)len;
}
static int  v_write(fo_node f, u32 off, const void *buf, u32 len) { return vfs_write_at((fs_node_t *)f, off, (const char *)buf, len); }
static int  v_remove(fo_node n) { return vfs_delete((fs_node_t *)n); }
static int  v_move(fo_node n, fo_node d, const char *nm) { return vfs_move((fs_node_t *)n, (fs_node_t *)d, nm); }
static bool v_same(fo_node a, fo_node b) { return (((fs_node_t *)a)->inode_num != 0) == (((fs_node_t *)b)->inode_num != 0); }
static bool v_valid(fo_node n) { return fnode_valid((fs_node_t *)n); }
static void v_flush(fo_node d) { if (fnode_valid((fs_node_t *)d)) vfs_flush_hint((fs_node_t *)d); }
static const fo_fs_t VFS_OPS = { v_is_dir, v_count, v_child, v_name, v_size, v_parent, v_find, v_mkdir, v_mkfile,
                                 v_read, v_write, v_remove, v_move, v_same, v_valid, v_flush };

/* -- Undo ---------------------------------------------------------------------- */
enum { U_NONE = 0, U_TRASH, U_MOVE };
static struct {
    u8 kind; u32 n;
    u32 cap;
    char (*cur)[FS_PATH_MAX];             /* trash: name in the Trash; move: where it is now */
    char (*dir)[FS_PATH_MAX];             /* move: the folder it came from */
    char (*nm)[FS_NAME_MAX];              /* move: its name there */
} s_undo;
static void undo_new(u8 kind, u32 n) {                     /* room for n */
    if (s_undo.cur) kfree(s_undo.cur);
    if (s_undo.dir) kfree(s_undo.dir);
    if (s_undo.nm) kfree(s_undo.nm);
    kmemset(&s_undo, 0, sizeof s_undo);
    s_undo.cur = (char (*)[FS_PATH_MAX])kmalloc(n * FS_PATH_MAX); s_undo.dir = (char (*)[FS_PATH_MAX])kmalloc(n * FS_PATH_MAX); s_undo.nm = (char (*)[FS_NAME_MAX])kmalloc(n * FS_NAME_MAX);
    if (s_undo.cur && s_undo.dir && s_undo.nm) { s_undo.kind = kind; s_undo.cap = n; }
}

static void home_dir(char *out) {
    if (user_current_uid() == 0) kstrcpy(out, "/root"); else ksprintf(out, "/home/%s", user_current_name());
}

bool fundo_available(void) { return s_undo.kind != U_NONE && s_undo.n; }

void fundo_run(void) {
    u32 ok = 0, n = s_undo.n;
    if (s_undo.kind == U_TRASH) {
        char home[64], where[FS_PATH_MAX]; home_dir(home);
        for (u32 i = 0; i < n; i++) if (trash_restore(home, s_undo.cur[i], where, sizeof where) == 0) ok++;
    } else if (s_undo.kind == U_MOVE) {
        for (u32 i = 0; i < n; i++) {
            fs_node_t *node = vfs_resolve_path(s_undo.cur[i]);
            fs_node_t *dir = vfs_resolve_path(s_undo.dir[i]);
            if (node && dir && dir->type == FS_DIR && !vfs_find(dir, s_undo.nm[i]) && vfs_move(node, dir, s_undo.nm[i]) == 0) ok++;
        }
    }
    s_undo.kind = U_NONE; s_undo.n = 0;
    files_touch();
    if (!n) return;
    if (ok == n) notify_push("Files", n == 1 ? "Put back where it was" : "Put back where they were", g_theme->success);
    else if (ok) notify_push("Files", "Some items couldn't be put back", g_theme->warning);
    else notify_push("Files", "Couldn't put that back", g_theme->error);
}
static void undo_toast(u32 which) { (void)which; fundo_run(); }

/* -- Job queue ----------------------------------------------------------------- */
typedef struct { u8 op; u32 n; char src[FO_MAXSRC][FS_PATH_MAX]; char dest[FS_PATH_MAX]; } fjob_req_t;
static fo_job_t s_job;
static bool s_active;
static bool s_cut_paste;                  /* the running move came from a Cut */
#define QMAX 4
static fjob_req_t *s_q[QMAX];
static u32 s_nq;

static bool job_launch(u8 op, fs_node_t **src, u32 n, fs_node_t *dest) {
    static fo_node v[FO_MAXSRC];
    if (n > FO_MAXSRC) n = FO_MAXSRC;
    for (u32 i = 0; i < n; i++) v[i] = src[i];
    s_why = WHY_NONE;
    if (!fo_begin(&s_job, &VFS_OPS, op, v, n, dest)) {
        if (s_job.state == FO_FAILED) notify_push("Files", s_job.msg, g_theme->error);
        else if (s_job.msg[0]) notify_push("Files", s_job.msg, g_theme->muted);
        fo_end(&s_job);
        return false;
    }
    s_active = true;
    return true;
}

bool fjob_start(u8 op, fs_node_t **src, u32 n, fs_node_t *dest) {
    if (!n) return false;
    if (!s_active) return job_launch(op, src, n, dest);
    if (s_nq >= QMAX) { notify_push("Files", "Wait for the current copies to finish", g_theme->warning); return false; }
    fjob_req_t *r = (fjob_req_t *)kmalloc(sizeof *r);
    if (!r) return false;
    r->op = op; r->n = n > FO_MAXSRC ? FO_MAXSRC : n;
    for (u32 i = 0; i < r->n; i++) vfs_get_path(src[i], r->src[i], FS_PATH_MAX);
    if (dest) vfs_get_path(dest, r->dest, FS_PATH_MAX); else r->dest[0] = '\0';
    s_q[s_nq++] = r;
    return true;
}

void fjob_cancel(void) {
    if (s_active) fo_cancel(&s_job);
    for (u32 i = 0; i < s_nq; i++) kfree(s_q[i]);
    s_nq = 0;
}

static void job_finished(void) {
    fo_job_t *j = &s_job;
    static const char *const VERB[] = { "", "Copy finished", "Move finished", "Deleted" };
    char line[96];
    if (j->state == FO_DONE) {
        u32 n = j->op == FO_MOVE && j->nmoved ? j->nmoved : (j->op == FO_DELETE ? j->items_done : j->nsrc);
        ksprintf(line, "%u item%s", n, n == 1 ? "" : "s");
        if (j->op == FO_MOVE && j->nmoved) {
            undo_new(U_MOVE, j->nmoved);
            for (u32 i = 0; i < j->nmoved && i < s_undo.cap; i++) {
                if (!fnode_valid((fs_node_t *)j->moved[i]) || !fnode_valid((fs_node_t *)j->from[i])) continue;
                vfs_get_path((fs_node_t *)j->moved[i], s_undo.cur[s_undo.n], FS_PATH_MAX);
                vfs_get_path((fs_node_t *)j->from[i], s_undo.dir[s_undo.n], FS_PATH_MAX);
                if (!s_undo.dir[s_undo.n][0]) kstrcpy(s_undo.dir[s_undo.n], "/");
                kstrncpy(s_undo.nm[s_undo.n], j->from_name[i], FS_NAME_MAX - 1); s_undo.nm[s_undo.n][FS_NAME_MAX - 1] = '\0';
                s_undo.n++;
            }
            notify_push_ex(APP_FILES, VERB[j->op], line, "Undo", NULL, undo_toast);
        } else notify_push_ex(APP_FILES, VERB[j->op], line, NULL, NULL, NULL);
        if (j->op == FO_DELETE) shell_sound(3 /* UI_SND_TRASH */);
        if (s_cut_paste) clip_clear_cut();
    } else if (j->state == FO_CANCELLED) {
        ksprintf(line, "%u of %u items done before you stopped it", j->items_done, j->items_total);
        notify_push("Stopped", line, g_theme->muted);
    } else {
        const char *m = j->msg[0] ? j->msg : "That didn't work";
        if (s_why == WHY_FOLDER_FULL) m = "That folder is full: a folder holds up to 4096 items";
        else if (s_why == WHY_NO_NODES) m = "No room for more files in memory. Delete some first.";
        notify_push("Files", m, g_theme->error);
    }
    fo_end(j);
    s_active = false;
    s_cut_paste = false;
    files_touch();
}

bool fjob_tick(void) {
    if (!s_active) {
        if (!s_nq) return false;
        fjob_req_t *r = s_q[0];
        for (u32 i = 1; i < s_nq; i++) s_q[i - 1] = s_q[i];
        s_nq--;
        static fs_node_t *src[FO_MAXSRC]; u32 n = 0;
        for (u32 i = 0; i < r->n; i++) { fs_node_t *x = vfs_resolve_path(r->src[i]); if (x) src[n++] = x; }
        fs_node_t *dest = r->dest[0] ? vfs_resolve_path(r->dest) : NULL;
        u8 op = r->op;
        kfree(r);
        if (!n || (op != FO_DELETE && !dest)) { notify_push("Files", "A queued item is no longer there", g_theme->warning); return true; }
        job_launch(op, src, n, dest);
        return true;
    }
    /* About 6 ms of work a frame, in 128 KB pieces: a big copy moves along
     * without the pointer or the other windows stuttering. */
    u32 t0 = timer_ms();
    int st;
    do st = fo_step(&s_job, 128u * 1024u);
    while (st == FO_RUNNING && (u32)(timer_ms() - t0) < 6u);
    if (st != FO_RUNNING) job_finished();
    return true;
}

bool fjob_view(fjob_view_t *v) {
    kmemset(v, 0, sizeof *v);
    if (!s_active) return false;
    v->active = true; v->op = s_job.op; v->pct = fo_percent(&s_job);
    v->items_done = s_job.items_done; v->items_total = s_job.items_total;
    v->bytes_done = s_job.bytes_done; v->bytes_total = s_job.bytes_total;
    v->queued = s_nq;
    kstrncpy(v->current, s_job.current, sizeof v->current - 1);
    return true;
}

/* -- Trash ----------------------------------------------------------------------- */
u32 ftrash_put(fs_node_t **src, u32 n) {
    u32 ok = 0; int last = 0;
    undo_new(U_TRASH, n ? n : 1);
    char first[FS_NAME_MAX]; first[0] = '\0';
    for (u32 i = 0; i < n; i++) {
        if (!fnode_valid(src[i])) continue;
        int r = trash_put(src[i]);              /* renames the node to its name in the Trash */
        if (r == 0) {
            if (s_undo.n < s_undo.cap) { kstrncpy(s_undo.cur[s_undo.n], src[i]->name, FS_PATH_MAX - 1); s_undo.cur[s_undo.n][FS_PATH_MAX - 1] = '\0'; s_undo.n++; }
            if (!first[0]) { kstrncpy(first, src[i]->name, FS_NAME_MAX - 1); first[FS_NAME_MAX - 1] = '\0'; }
            ok++;
        } else last = r;
    }
    if (!s_undo.n) s_undo.kind = U_NONE;
    files_touch();
    if (ok) {
        char body[96];
        if (ok == 1) kstrcpy(body, first); else ksprintf(body, "%u items", ok);
        notify_push_ex(APP_FILES, "Moved to Trash", body, "Undo", NULL, undo_toast);
        shell_sound(3 /* UI_SND_TRASH */);
    }
    if (ok < n) {
        if (last == -6) notify_push("Files", "Trash is full. Empty it first.", g_theme->error);
        else if (last == -3) notify_push("Files", "Only things in your home folder go to the Trash", g_theme->warning);
        else notify_push("Files", "Some items couldn't go to the Trash", g_theme->error);
    }
    return ok;
}

bool ftrash_origin(const char *name, char *out, u32 max) {
    char home[64], p[FS_PATH_MAX]; home_dir(home);
    ksprintf(p, "%s/.Trash/.trashinfo", home);
    fs_node_t *f = vfs_resolve_path(p);
    out[0] = '\0';
    if (!vfs_load(f) || !f->data) return false;
    const char *s = f->data; u32 len = f->size, nl = (u32)kstrlen(name);
    for (u32 i = 0; i < len;) {
        u32 j = i; while (j < len && s[j] != '\n') j++;
        if (j - i > nl && !kstrncmp(s + i, name, nl) && s[i + nl] == '|') {
            u32 ol = j - i - nl - 1; if (ol >= max) ol = max - 1;
            kmemcpy(out, s + i + nl + 1, ol); out[ol] = '\0';
            return true;
        }
        i = j + 1;
    }
    return false;
}

bool ftrash_restore(const char *name) {
    char home[64], where[FS_PATH_MAX]; home_dir(home);
    bool ok = trash_restore(home, name, where, sizeof where) == 0;
    files_touch();
    if (ok) { char b[FS_PATH_MAX + 8]; ksprintf(b, "Back in %s", where); notify_push("Put back", b, g_theme->success); }
    else notify_push("Files", "Couldn't put that back", g_theme->error);
    return ok;
}

void ftrash_empty(void) {
    char home[64]; home_dir(home);
    int n = trash_empty(home);
    files_touch();
    if (n > 0) { char b[48]; ksprintf(b, "%d item%s deleted for good", n, n == 1 ? "" : "s"); notify_push("Trash emptied", b, g_theme->success); shell_sound(3); }
    else if (n < 0) notify_push("Files", "Couldn't empty the Trash", g_theme->error);
    if (s_undo.kind == U_TRASH) { s_undo.kind = U_NONE; s_undo.n = 0; }
}

/* -- Clipboard ---------------------------------------------------------------------- */
static char (*s_clip)[FS_PATH_MAX];
static u32 s_nclip;

void fclip_set(fs_node_t **n, u32 cnt, bool cut) {
    s_nclip = 0;
    if (s_clip) kfree(s_clip);
    if (!cnt || !(s_clip = (char (*)[FS_PATH_MAX])kmalloc(cnt * FS_PATH_MAX))) { s_clip = NULL; return; }
    for (u32 i = 0; i < cnt; i++) vfs_get_path(n[i], s_clip[s_nclip++], FS_PATH_MAX);
    if (!s_nclip) return;
    clip_set_source(APP_FILES);
    clip_set_file(s_clip[0], cut);
    clip_set_source(APP_NONE);
}

u32 fclip_get(char (*paths)[FS_PATH_MAX], u32 max, bool *cut) {
    if (clip_kind() != CLIP_FILE) return 0;
    u32 l = 0; const char *p = clip_text(&l);
    if (!p) return 0;
    *cut = clip_is_cut();
    if (s_nclip && !kstrcmp(p, s_clip[0])) {
        u32 n = s_nclip < max ? s_nclip : max;
        for (u32 i = 0; i < n; i++) kstrcpy(paths[i], s_clip[i]);
        return n;
    }
    kstrncpy(paths[0], p, FS_PATH_MAX - 1); paths[0][FS_PATH_MAX - 1] = '\0';
    return 1;
}

void fclip_paste(fs_node_t *dest) {
    char (*paths)[FS_PATH_MAX] = (char (*)[FS_PATH_MAX])kmalloc(FO_MAXSRC * FS_PATH_MAX);
    if (!paths) return;
    bool cut = false;
    u32 n = fclip_get(paths, FO_MAXSRC, &cut);
    static fs_node_t *src[FO_MAXSRC]; u32 k = 0;
    for (u32 i = 0; i < n; i++) { fs_node_t *x = vfs_resolve_path(paths[i]); if (x) src[k++] = x; }
    kfree(paths);
    if (!n) return;
    if (!k) { notify_push("Files", "What you copied is no longer there", g_theme->warning); return; }
    bool was_idle = !s_active;
    if (fjob_start(cut ? FO_MOVE : FO_COPY, src, k, dest) && cut && was_idle) s_cut_paste = true;
}

/* -- Search ---------------------------------------------------------------------------- */
static bool looks_text(fs_node_t *n) {
    char b[512];
    u32 m = n->size > (4u << 20) ? 0 : vfs_peek(n, b, sizeof b);
    if (!m) return false;
    for (u32 i = 0; i < m; i++) {
        u8 c = (u8)b[i];
        if (c == 0 || (c < 32 && c != '\n' && c != '\r' && c != '\t')) return false;
    }
    return true;
}

void fsearch_begin(fsearch_t *s, fs_node_t *root, const char *q) {
    kmemset(s, 0, sizeof *s);
    kstrncpy(s->q, q, sizeof s->q - 1);
    if (!root || !q[0]) return;
    s->queue[s->qt++] = root;
    s->running = true;
}

static void add_hit(fsearch_t *s, fs_node_t *n, const char *snip, bool content) {
    if (s->nhits >= FS_HITS) { s->more = true; return; }
    fsearch_hit_t *h = &s->hit[s->nhits++];
    vfs_get_path(n, h->path, FS_PATH_MAX);
    h->dir = n->type == FS_DIR; h->content = content;
    kstrncpy(h->snip, snip ? snip : "", sizeof h->snip - 1); h->snip[sizeof h->snip - 1] = '\0';
}

bool fsearch_step(fsearch_t *s, u32 budget) {
    if (!s->running) return false;
    while (budget && s->qh < s->qt) {
        fs_node_t *d = s->queue[s->qh % FS_QUEUE];
        s->qh++;
        if (!fnode_valid(d) || d->type != FS_DIR) continue;
        if (d->inode_num && !d->children_loaded) { char p[FS_PATH_MAX]; vfs_get_path(d, p, sizeof p); vfs_resolve_path(p[0] ? p : "/"); }
        for (u32 i = 0; i < d->child_count; i++) {
            fs_node_t *c = d->children[i];
            if (c->name[0] == '.' && s->q[0] != '.') continue;      /* the shell's own dot-files stay hidden */
            u32 cost = 64;
            if (fp_name_has(c->name, s->q)) add_hit(s, c, NULL, false);
            else if (c->type == FS_FILE && looks_text(c) && vfs_load(c) && c->data) {
                i32 at = fp_find_ci(c->data, c->size, s->q);
                cost += c->size;
                s->files++;
                if (at >= 0) { char sn[72]; fp_snippet(c->data, c->size, at, sn, sizeof sn); add_hit(s, c, sn, true); }
            }
            if (c->type == FS_DIR && s->qt - s->qh < FS_QUEUE) s->queue[s->qt++ % FS_QUEUE] = c;
            budget = budget > cost ? budget - cost : 0;
        }
    }
    if (s->qh >= s->qt) { s->running = false; s->done = true; }
    return s->running;
}
