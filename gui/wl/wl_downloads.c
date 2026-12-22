/* CareOS gui/wl/wl_downloads.c -- puts what Linux programs downloaded into
 * CareOS's Downloads (kernel/linux/lx_dl.h), and says so. */
#include "wl_careos.h"
#include "gui.h"
#include "../../kernel/linux/lx_dl.h"

#define FOLDER_MAX 32                                      /* what a CareOS folder holds */

/* name (or "name (n).ext") at most FS_NAME_MAX - 1 long, cut between characters. */
static void name_as(char out[FS_NAME_MAX], const char *name, u32 n) {
    char tail[24] = ""; u32 l = (u32)kstrlen(name), dot = l;
    for (u32 i = l; i-- > 1;) if (name[i] == '.') { if (l - i <= 12) dot = i; break; }
    if (n) ksprintf(tail, " (%u)", n);
    u32 room = FS_NAME_MAX - 1 - (u32)kstrlen(tail) - (l - dot), stem = dot;
    if (stem > room) { stem = room; while (stem && ((u8)name[stem] & 0xC0) == 0x80) stem--; }
    kmemcpy(out, name, stem); out[stem] = 0;
    kstrcat(out, tail); kstrcat(out, name + dot);
}
static fs_node_t *folder(void) {
    char p[96]; const char *u = user_current_name();
    if (!u || !u[0] || kstrlen(u) >= 40) return 0;
    ksprintf(p, "/home/%s", u);
    fs_node_t *h = vfs_resolve_path(p), *d = h ? vfs_find(h, "Downloads") : 0;
    if (h && !d) d = vfs_mkdir(h, "Downloads");
    if (d) vfs_find(d, "");                                /* read in what it holds */
    return d;
}
/* From before a restart: without a formatted disk CareOS remembers small files only, and of others the name. */
static bool same(fs_node_t *f, const lx_dl_t *d) {
    if (!f || f->type != FS_FILE || f->inode_num) return false;
    return !f->size || (f->size == d->size && f->data && !kmemcmp(f->data, d->data, d->size));
}
void wl_downloads_tick(void) {
    static bool s_told;
    if (!s_told && lx_home_broken()) {
        s_told = true;
        notify_push_ex(APP_NONE, "Linux programs cannot save", "The Linux disk had an error. Restart CareOS; what was saved before is kept.", 0, 0, 0);
    }
    static u32 s_ooms, s_at;
    if (lx_oom_count() != s_ooms) {
        if (!s_ooms || timer_ms() - s_at > 60000) {
            s_at = timer_ms();
            notify_push_ex(APP_NONE, "Memory is full", "Part of a Linux program was closed to make room. Closing tabs or programs helps.", 0, 0, 0);
        }
        s_ooms = lx_oom_count();
    }
    const lx_dl_t *d = lx_dl_waiting();
    if (!d) return;
    char as[FS_NAME_MAX], msg[200]; const char *why = 0;
    name_as(as, d->name, 0);
    if (!user_session_active() || user_current_uid() != d->uid) { lx_dl_done(0, false); return; }
    fs_node_t *dir = 0, *f = 0;
    if (d->to[0]) {                                        /* the person chose the folder and the name */
        kstrncpy(as, d->name, sizeof as - 1); as[sizeof as - 1] = 0;
        bool ok = false;
        if (d->kind == LX_DL_BIG) ksprintf(msg, "%s is larger than 16 MB, so only Linux programs have it: it is in %s.", as, d->to);
        else {
            dir = vfs_resolve_path(d->to);
            if (dir) vfs_find(dir, "");
            f = dir && dir->type == FS_DIR ? vfs_find(dir, as) : 0;
            if (!f && dir && dir->type == FS_DIR && dir->child_count < FOLDER_MAX) f = vfs_mkfile(dir, as);
            ok = f && f->type == FS_FILE && vfs_write(f, (const char *)d->data, d->size) == (int)d->size;
            if (ok) ksprintf(msg, "%s is in %s.", as, kstrlen(d->to) < 100 ? d->to : "its folder"); else ksprintf(msg, "%s could not be saved there.", as);
        }
        if (!ok || !d->again) notify_push_ex(APP_NONE, ok ? "Saved" : "Not saved", msg, 0, 0, 0);
        serial_write("[linux] save: "); serial_write(msg); serial_write("\n");
        lx_dl_done(ok ? as : 0, ok && f->inode_num != 0);
        return;
    }
    if (d->kind == LX_DL_BIG) why = "is larger than 16 MB";
    else if (!(dir = folder()) || dir->child_count >= FOLDER_MAX) why = "does not fit in Downloads, which is full";
    else {
        f = vfs_find(dir, as);
        if (same(f, d)) { bool had = f->size != 0; if (had || vfs_write(f, (const char *)d->data, d->size) == (int)d->size) { lx_dl_done(as, false); return; } }
        for (u32 n = 1; vfs_find(dir, as) && n < 100; n++) name_as(as, d->name, n);
        f = vfs_find(dir, as) ? 0 : vfs_mkfile(dir, as);
        if (f && vfs_write(f, (const char *)d->data, d->size) != (int)d->size) { vfs_delete(f); f = 0; }
        if (!f) why = "could not be saved in Downloads";
    }
    if (f) ksprintf(msg, "%s is in Downloads.", as);
    else ksprintf(msg, "%s %s. It stays in the Downloads of Linux programs.", as, why);
    u32 l = (u32)kstrlen(as); bool app = !f && l > 4 && !kstrcmp(as + l - 4, ".deb");
    if (app) ksprintf(msg, "To install it, type in the Terminal: care install %s", as);
    /* A full folder is one piece of news, not one for every file. */
    static bool s_full; bool full = !f && d->kind != LX_DL_BIG, quiet = !f && (d->old || (full && s_full));
    s_full = full || (s_full && !f);
    if (!quiet) notify_push_ex(APP_NONE, f ? "Download finished" : app ? "App downloaded" : "Download kept by Linux", msg, 0, 0, 0);
    serial_write("[linux] download: "); serial_write(msg); serial_write("\n");
    lx_dl_done(f ? as : 0, f && f->inode_num != 0);
}
