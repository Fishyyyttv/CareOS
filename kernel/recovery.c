/* =============================================================================
 * CareOS - kernel/recovery.c
 * Data safety nets built on the journaled ext2 layer:
 *   - Trash:           rm / Files "delete" move items to <home>/.Trash, with a
 *                      sidecar index so they can be put back.
 *   - Restore points:  /home/.restore/<name>/ holds a config snapshot plus a
 *                      copy of the user's home (written through ext2 directly,
 *                      so it costs no VFS nodes).
 *   - Config export/import: a plain "key=value" text file.
 *   - Recovery mode:   boot with "recovery" on the kernel command line (GRUB
 *                      has an entry for it), `recovery enter` + reboot, or any
 *                      unclean shutdown. Runs fsck in repair mode; explicit
 *                      recovery mode additionally resets settings to defaults.
 * ============================================================================= */
#include "kernel.h"
#include "../gui/theme_defaults.h"
#include "ext2.h"
#include "fsck.h"
#include "recovery.h"

extern void notify_push(const char *title, const char *msg, u32 color);

/* ── small helpers ────────────────────────────────────────────────────────── */
static void say(rec_out_fn out, const char *fmt, ...) {
    char line[256];
    va_list ap; va_start(ap, fmt);
    kvsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    u32 n = (u32)kstrlen(line);
    line[n] = '\n'; line[n + 1] = '\0';
    if (out) out(line);
    else serial_write(line);
}

static void serial_line(const char *line) {
    serial_write("[fsck] "); serial_write(line); serial_write("\n");
}

static bool is_dir_inode(u32 ino) {
    ext2_inode_t in;
    return ext2_read_inode(ino, &in) == 0 && (in.i_mode & 0xF000u) == EXT2_S_IFDIR;
}

static bool is_reg_inode(u32 ino, u32 *size) {
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0 || (in.i_mode & 0xF000u) != EXT2_S_IFREG) return false;
    if (size) *size = in.i_size;
    return true;
}

/* What a folder on the disk holds; to be freed. */
static ext2_dirent_info_t *list_of(u32 ino, u32 *n) {
    ext2_inode_t in;
    *n = 0;
    if (ext2_read_inode(ino, &in) != 0) return NULL;
    u32 most = in.i_size / 12u;                               /* the shortest entry */
    if (most > FS_DIR_MAX) most = FS_DIR_MAX;
    ext2_dirent_info_t *e = most ? (ext2_dirent_info_t*)kmalloc(most * sizeof *e) : NULL;
    if (e) ext2_list_dir(ino, e, most, n);
    return e;
}

/* Remove a directory tree on disk: children first, then the entry itself. */
int rec_rm_tree(u32 parent_ino, const char *name) {
    u32 ino = ext2_lookup(parent_ino, name);
    if (ino == 0) return -1;
    if (is_dir_inode(ino)) {
        ext2_dirent_info_t *ents = (ext2_dirent_info_t*)kmalloc(sizeof(ext2_dirent_info_t) * 64);
        if (!ents) return -2;
        for (;;) {
            u32 n = 0;
            if (ext2_list_dir(ino, ents, 64, &n) != 0 || n == 0) break;
            u32 went = 0;
            for (u32 i = 0; i < n; i++) went += rec_rm_tree(ino, ents[i].name) == 0;
            if (!went) break;                                 /* the disk refuses: not for ever */
        }
        kfree(ents);
    }
    return ext2_unlink(parent_ino, name);
}

/* ── Recovery-mode state ──────────────────────────────────────────────────── */
static bool g_recovery_mode = false;     /* explicit recovery mode        */
static bool g_unclean_boot  = false;     /* previous shutdown was unclean */
static bool g_ran_fsck      = false;
static fsck_report_t g_rep;
static int  g_fsck_rc = 0;
static bool g_settings_reset = false;

bool recovery_mode_active(void) { return g_recovery_mode; }

static bool cmdline_has_recovery(u64 mbi_addr) {
    if (!mbi_addr) return false;
    u32 total = *(u32*)(uintptr_t)mbi_addr;
    for (u32 off = 8; off + 8 <= total; ) {
        u32 type = *(u32*)(uintptr_t)(mbi_addr + off);
        u32 size = *(u32*)(uintptr_t)(mbi_addr + off + 4);
        if (type == 0 || size < 8) break;
        if (type == 1) {                      /* boot command line */
            const char *s = (const char*)(uintptr_t)(mbi_addr + off + 8);
            u32 len = size - 8;
            for (u32 i = 0; i + 8 <= len && s[i]; i++)
                if (!kstrncmp(s + i, "recovery", 8)) return true;
        }
        off += (size + 7u) & ~7u;
    }
    return false;
}

void recovery_boot_early(u64 mbi_addr) {
    if (!ext2_is_mounted()) return;
    bool flag = false;
    u32 fl = ext2_path_to_inode("/home/.recovery");
    if (fl) {
        flag = true;
        u32 home = ext2_path_to_inode("/home");
        if (home) ext2_unlink(home, ".recovery");
    }
    bool cmd = cmdline_has_recovery(mbi_addr);
    g_unclean_boot = !ext2_was_clean();
    g_recovery_mode = cmd || flag;

    if (!g_recovery_mode && !g_unclean_boot) return;
    serial_write(g_recovery_mode ? "[recovery] recovery mode requested\n"
                                 : "[recovery] unclean shutdown detected, checking filesystem\n");
    g_ran_fsck = true;
    g_fsck_rc = fsck_run(FSCK_REPAIR, serial_line, &g_rep);
    if (g_fsck_rc == 0) ext2_flag_error(false);
    else                ext2_flag_error(true);
}

void config_reset_defaults(void);

void recovery_boot_late(void) {
    if (g_recovery_mode) {
        config_reset_defaults();
        g_settings_reset = true;
        serial_write("[recovery] settings reset to defaults\n");
    }
    /* Make sure the Trash folder of every user home exists lazily; nothing to do here. */
}

void recovery_post_boot_notice(void) {
    char msg[96];
    if (g_recovery_mode) {
        ksprintf(msg, "Recovery mode: disk %s, settings reset.",
                 g_fsck_rc == 0 ? "checked" : "has unresolved errors");
        notify_push("Recovery", msg, CD_CAUTION);
    } else if (g_ran_fsck) {
        if (g_rep.errors_found == 0)
            ksprintf(msg, "Unclean shutdown: disk checked, no problems.");
        else
            ksprintf(msg, "Unclean shutdown: repaired %u of %u disk problems.",
                     g_rep.errors_fixed, g_rep.errors_found);
        notify_push("Disk check", msg, CD_CAUTION);
    }
}

/* ── Trash ────────────────────────────────────────────────────────────────── */
#define TRASH_NAME  ".Trash"
#define TRASH_INFO  ".trashinfo"

/* Extract "/home/<name>" (or "/root") from a path. */
static bool home_of_path(const char *path, char *home, u32 max) {
    if (!kstrncmp(path, "/home/", 6)) {
        u32 i = 6;
        while (path[i] && path[i] != '/') i++;
        if (i == 6 || i >= max) return false;
        kmemcpy(home, path, i); home[i] = '\0';
        return true;
    }
    if (!kstrncmp(path, "/root", 5) && (path[5] == '\0' || path[5] == '/')) {
        kstrcpy(home, "/root");
        return true;
    }
    return false;
}

static fs_node_t *trash_dir(const char *home, bool create) {
    char p[FS_PATH_MAX];
    ksprintf(p, "%s/%s", home, TRASH_NAME);
    fs_node_t *t = vfs_resolve_path(p);
    if (t && t->type == FS_DIR) return t;
    if (!create) return NULL;
    fs_node_t *h = vfs_resolve_path(home);
    if (!h || h->type != FS_DIR) return NULL;
    return vfs_mkdir(h, TRASH_NAME);
}

bool trash_is_inside(fs_node_t *node) {
    for (fs_node_t *n = node; n; n = n->parent)
        if (!kstrcmp(n->name, TRASH_NAME)) return true;
    return false;
}

/* Index: lines "<trash name>|<original path>\n" in <trash>/.trashinfo. */
static char *info_load(fs_node_t *t, u32 *len) {
    fs_node_t *f = vfs_find(t, TRASH_INFO);
    u32 n = f ? f->size : 0;
    char *buf = (char*)kmalloc(n + 512);
    if (!buf) return NULL;
    if (n) { vfs_read(f, buf, n); }
    buf[n] = '\0';
    *len = n;
    return buf;
}

static void info_save(fs_node_t *t, const char *buf, u32 len) {
    fs_node_t *f = vfs_mkfile(t, TRASH_INFO);
    if (f) vfs_write(f, buf, len);
}

static void info_add(fs_node_t *t, const char *tname, const char *orig) {
    char line[FS_NAME_MAX + FS_PATH_MAX + 4];
    int n = ksprintf(line, "%s|%s\n", tname, orig);
    fs_node_t *f = vfs_mkfile(t, TRASH_INFO);
    if (f && vfs_write_at(f, f->size, line, (u32)n) == n) vfs_flush_hint(f);
}

/* Remove the entry for tname; copy its original path to orig (may be NULL). */
static bool info_take(fs_node_t *t, const char *tname, char *orig, u32 omax) {
    u32 n = 0;
    char *buf = info_load(t, &n);
    if (!buf) return false;
    char *out = (char*)kmalloc(n + 1);
    if (!out) { kfree(buf); return false; }
    u32 on = 0; bool found = false;
    u32 tl = (u32)kstrlen(tname);
    for (u32 i = 0; i < n; ) {
        u32 j = i;
        while (j < n && buf[j] != '\n') j++;
        u32 ll = j - i;
        if (!found && ll > tl && !kstrncmp(buf + i, tname, tl) && buf[i + tl] == '|') {
            found = true;
            if (orig) {
                u32 ol = ll - tl - 1; if (ol >= omax) ol = omax - 1;
                kmemcpy(orig, buf + i + tl + 1, ol); orig[ol] = '\0';
            }
        } else {
            kmemcpy(out + on, buf + i, ll); on += ll; out[on++] = '\n';
        }
        i = j + 1;
    }
    if (found) info_save(t, out, on);
    kfree(out); kfree(buf);
    return found;
}

int trash_put(fs_node_t *node) {
    if (!node || !node->parent) return -1;
    if (trash_is_inside(node)) return -2;
    char path[FS_PATH_MAX], home[64];
    vfs_get_path(node, path, sizeof(path));
    if (!home_of_path(path, home, sizeof(home))) return -3;
    /* Items held only in memory go to the Trash too (it lives in the same
     * store), so Delete can be undone in a session without a disk. */
    fs_node_t *t = trash_dir(home, true);
    if (!t) return -5;
    if (t->child_count >= FS_DIR_MAX - 1u) return -6;           /* Trash full: empty it first */

    char tname[FS_NAME_MAX];
    kstrncpy(tname, node->name, FS_NAME_MAX - 12);
    tname[FS_NAME_MAX - 12] = '\0';
    char base[FS_NAME_MAX]; kstrcpy(base, tname);
    for (u32 k = 1; vfs_find(t, tname) && k < 1000; k++) ksprintf(tname, "%s.%u", base, k);
    if (vfs_find(t, tname)) return -7;

    if (vfs_move(node, t, tname) != 0) return -8;
    info_add(t, tname, path);
    return 0;
}

u32 trash_count(const char *home) {
    fs_node_t *t = trash_dir(home, false);
    if (!t) return 0;
    u32 n = t->child_count;
    return (n && vfs_find(t, TRASH_INFO)) ? n - 1 : n;
}

int trash_restore(const char *home, const char *name, char *where, u32 where_max) {
    fs_node_t *t = trash_dir(home, false);
    if (!t) return -1;
    fs_node_t *node = vfs_find(t, name);
    if (!node || !kstrcmp(name, TRASH_INFO)) return -1;
    char orig[FS_PATH_MAX];
    kstrcpy(orig, "");
    info_take(t, name, orig, sizeof(orig));
    if (!orig[0]) ksprintf(orig, "%s/%s", home, name);   /* index lost: put at home root */

    /* Split into parent dir + leaf; recreate missing parent folders. */
    char *slash = kstrrchr(orig, '/');
    if (!slash) return -2;
    char leaf[FS_NAME_MAX];
    kstrncpy(leaf, slash + 1, FS_NAME_MAX - 1); leaf[FS_NAME_MAX - 1] = '\0';
    *slash = '\0';
    fs_node_t *dir = orig[0] ? vfs_resolve_path(orig) : vfs_root();
    if (!dir) {
        fs_node_t *cur = vfs_root();
        char *p = orig + 1;
        while (cur && *p) {
            char *e = p; while (*e && *e != '/') e++;
            char c = *e; *e = '\0';
            cur = vfs_mkdir(cur, p);
            *e = c; p = c ? e + 1 : e;
        }
        dir = cur;
    }
    if (!dir) return -3;
    char final[FS_NAME_MAX]; kstrcpy(final, leaf);
    for (u32 k = 1; vfs_find(dir, final) && k < 1000; k++) ksprintf(final, "%s.restored%u", leaf, k);
    if (vfs_move(node, dir, final) != 0) return -4;
    if (where) {
        char full[FS_PATH_MAX]; vfs_get_path(node, full, sizeof(full));
        kstrncpy(where, full, where_max - 1); where[where_max - 1] = '\0';
    }
    return 0;
}

int trash_empty(const char *home) {
    fs_node_t *t = trash_dir(home, false);
    if (!t) return 0;
    int removed = 0;
    while (t->child_count > 0) {
        fs_node_t *c = t->children[t->child_count - 1];
        if (vfs_delete(c) != 0) return removed ? removed : -1;
        if (kstrcmp(c->name, TRASH_INFO) != 0) removed++;
    }
    return removed;
}

/* ── Config export / import ───────────────────────────────────────────────── */
void config_reset_defaults(void) {
    extern void settings_reset_defaults(void);
    settings_reset_defaults();
}

int config_export(const char *path) {
    const careos_settings_t *c = settings_get();
    char *b = (char*)kmalloc(1024);
    if (!b) return -1;
    u32 n = 0;
    n += (u32)ksprintf(b + n, "# CareOS config v1\n");
    n += (u32)ksprintf(b + n, "theme=%u\nmouse=%u\nboot_fast=%u\nclock24=%u\nwallpaper=%u\n",
                       c->theme, c->mouse_sensitivity, c->boot_fast, c->clock_24h, c->wallpaper);
    n += (u32)ksprintf(b + n, "taskbar_centered=%u\nvesa_w=%u\nvesa_h=%u\nfont=%u\naccent=%u\n",
                       c->taskbar_centered, c->vesa_w, c->vesa_h, c->font_family, c->accent);
    n += (u32)ksprintf(b + n, "theme_mode=%u\nglass=%u\nreduce_transparency=%u\ndock=%u\ndock_autohide=%u\n",
                       c->theme_mode, c->glass_alpha_pct, c->reduce_transparency, c->dock_position, c->dock_autohide);
    n += (u32)ksprintf(b + n, "brightness=%u\ndnd=%u\ntz_offset=%d\n",
                       c->brightness_pct, c->dnd, c->tz_offset_min);
    n += (u32)ksprintf(b + n, "wifi_ssid=%s\n", c->wifi_ssid);   /* password is never exported */
    fs_node_t *f = vfs_resolve_path(path);
    if (!f) {
        char dirp[FS_PATH_MAX]; kstrncpy(dirp, path, sizeof(dirp) - 1); dirp[sizeof(dirp) - 1] = '\0';
        char *s = kstrrchr(dirp, '/');
        if (!s) { kfree(b); return -2; }
        fs_node_t *d;
        if (s == dirp) d = vfs_root(); else { *s = '\0'; d = vfs_resolve_path(dirp); }
        if (!d) { kfree(b); return -2; }
        f = vfs_mkfile(d, s + 1);
    }
    int r = (f && f->type == FS_FILE) ? vfs_write(f, b, n) : -3;
    kfree(b);
    return r >= 0 ? (int)n : r;
}

static i32 parse_int(const char *s) {
    bool neg = false; if (*s == '-') { neg = true; s++; }
    i32 v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

/* Parse and apply config text. Unknown keys are ignored; returns keys applied. */
static u32 config_apply_text(const char *text, u32 len) {
    careos_settings_t cur = *settings_get();
    u32 applied = 0;
    u32 vw = cur.vesa_w, vh = cur.vesa_h, glass = cur.glass_alpha_pct, reduce = cur.reduce_transparency;
    u32 dock = cur.dock_position, dock_auto = cur.dock_autohide;
    bool set_vesa = false, set_glass = false, set_dock = false;
    u32 want_theme = 0; bool have_theme = false;   /* applied last: theme_mode also writes theme */
    for (u32 i = 0; i < len; ) {
        char line[128]; u32 ll = 0;
        while (i < len && text[i] != '\n') { if (ll < sizeof(line) - 1) line[ll++] = text[i]; i++; }
        i++; line[ll] = '\0';
        if (ll && line[ll - 1] == '\r') line[--ll] = '\0';
        if (!ll || line[0] == '#') continue;
        char *eq = kstrchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        i32 n = parse_int(v);
        u32 u = n < 0 ? 0u : (u32)n;
        applied++;
        if      (!kstrcmp(k, "theme"))     { want_theme = u; have_theme = true; }
        else if (!kstrcmp(k, "mouse"))     settings_set_mouse_sensitivity(u);
        else if (!kstrcmp(k, "boot_fast")) settings_set_boot_fast(u != 0);
        else if (!kstrcmp(k, "clock24"))   settings_set_clock_24h(u != 0);
        else if (!kstrcmp(k, "wallpaper")) settings_set_wallpaper(u);
        else if (!kstrcmp(k, "taskbar_centered")) settings_set_taskbar_centered(u != 0);
        else if (!kstrcmp(k, "vesa_w"))    { vw = u; set_vesa = true; }
        else if (!kstrcmp(k, "vesa_h"))    { vh = u; set_vesa = true; }
        else if (!kstrcmp(k, "font"))      settings_set_font_family(u);
        else if (!kstrcmp(k, "accent"))    settings_set_accent(u);
        else if (!kstrcmp(k, "theme_mode")) settings_set_theme_mode(u);
        else if (!kstrcmp(k, "glass"))     { glass = u; set_glass = true; }
        else if (!kstrcmp(k, "reduce_transparency")) { reduce = u; set_glass = true; }
        else if (!kstrcmp(k, "dock"))      { dock = u; set_dock = true; }
        else if (!kstrcmp(k, "dock_autohide")) { dock_auto = u; set_dock = true; }
        else if (!kstrcmp(k, "brightness")) settings_set_brightness(u);
        else if (!kstrcmp(k, "dnd"))       settings_set_dnd(u != 0);
        else if (!kstrcmp(k, "tz_offset")) settings_set_tz_offset(n);
        else if (!kstrcmp(k, "wifi_ssid")) { /* credentials are device-specific: not imported */ applied--; }
        else applied--;
    }
    if (set_vesa && vw >= 640 && vh >= 480) settings_set_vesa_mode(vw, vh);
    if (set_glass) settings_set_glass(glass, reduce != 0);
    if (set_dock)  settings_set_dock(dock, dock_auto != 0);
    if (have_theme) settings_set_theme(want_theme);
    return applied;
}

int config_import(const char *path, u32 *applied) {
    fs_node_t *f = vfs_resolve_path(path);
    if (!f || f->type != FS_FILE) return -1;
    if (f->size == 0 || f->size > 8192) return -2;
    char *b = (char*)kmalloc(f->size + 1);
    if (!b) return -3;
    int n = vfs_read(f, b, f->size);
    if (n <= 0) { kfree(b); return -4; }
    b[n] = '\0';
    if (kstrncmp(b, "# CareOS config", 15) != 0) { kfree(b); return -5; }   /* not ours */
    u32 a = config_apply_text(b, (u32)n);
    kfree(b);
    if (applied) *applied = a;
    return 0;
}

/* ── Restore points ───────────────────────────────────────────────────────── */
#define RP_ROOT        "/home/.restore"
#define RP_FILE_MAX    (1024u * 1024u)
#define RP_TOTAL_MAX   (16u * 1024u * 1024u)
#define RP_DEPTH_MAX   6

typedef struct { u32 files, dirs, bytes, skipped; } rp_stats_t;

static u32 mk_dir_ino(u32 parent, const char *name) {
    u32 i = ext2_lookup(parent, name);
    if (i) return is_dir_inode(i) ? i : 0;
    return ext2_mkdir(parent, name);
}

static int put_file(u32 dir_ino, const char *name, const void *data, u32 len) {
    u32 ino = ext2_lookup(dir_ino, name);
    if (!ino) ino = ext2_create_file(dir_ino, name);
    if (!ino) return -1;
    ext2_truncate(ino, 0);
    for (u32 off = 0; off < len; ) {
        u32 chunk = len - off > 32768u ? 32768u : len - off;
        if (ext2_write_data(ino, off, (const u8*)data + off, chunk) != (int)chunk) return -2;
        off += chunk;
    }
    return 0;
}

/* Copy src (a home folder) into dst on disk. Hidden entries are skipped. */
static void rp_copy_tree(u32 src, u32 dst, u32 depth, rp_stats_t *st) {
    if (depth > RP_DEPTH_MAX) return;
    u32 n = 0;
    ext2_dirent_info_t *ents = list_of(src, &n);
    if (!ents) return;
    for (u32 i = 0; i < n; i++) {
        if (ents[i].name[0] == '.') continue;
        u32 sz = 0;
        if (is_dir_inode(ents[i].inode)) {
            u32 d = mk_dir_ino(dst, ents[i].name);
            if (!d) { st->skipped++; continue; }
            st->dirs++;
            rp_copy_tree(ents[i].inode, d, depth + 1, st);
        } else if (is_reg_inode(ents[i].inode, &sz)) {
            if (sz > RP_FILE_MAX || st->bytes + sz > RP_TOTAL_MAX) { st->skipped++; continue; }
            u8 *buf = (u8*)kmalloc(sz ? sz : 1);
            ext2_inode_t in;
            if (!buf || ext2_read_inode(ents[i].inode, &in) != 0) { if (buf) kfree(buf); st->skipped++; continue; }
            int got = sz ? ext2_read_data(&in, 0, buf, sz) : 0;
            if (got == (int)sz && put_file(dst, ents[i].name, buf, sz) == 0) { st->files++; st->bytes += sz; }
            else st->skipped++;
            kfree(buf);
        }
    }
    kfree(ents);
}

static bool user_home(char *home, u32 max) {
    if (user_current_uid() == 0) kstrcpy(home, "/root");
    else ksprintf(home, "/home/%s", user_current_name());
    (void)max;
    return true;
}

static u32 rp_next_number(u32 root) {
    u32 best = 0, n = 0;
    ext2_dirent_info_t *ents = list_of(root, &n);
    if (ents) {
        for (u32 i = 0; i < n; i++)
            if (!kstrncmp(ents[i].name, "rp-", 3)) {
                u32 v = (u32)parse_int(ents[i].name + 3);
                if (v > best) best = v;
            }
        kfree(ents);
    }
    return best + 1;
}

static void cmd_backup_create(rec_out_fn out, const char *label) {
    if (!ext2_is_mounted()) { say(out, "backup: no ext2 disk mounted"); return; }
    char home[64]; user_home(home, sizeof(home));
    u32 src = ext2_path_to_inode(home);
    if (!src) { say(out, "backup: %s is not stored on disk (nothing to protect)", home); return; }
    u32 hroot = ext2_path_to_inode("/home");
    if (!hroot) { say(out, "backup: /home missing"); return; }
    u32 root = mk_dir_ino(hroot, ".restore");
    if (!root) { say(out, "backup: cannot create restore folder"); return; }
    u32 num = rp_next_number(root);
    if (num > 99) { say(out, "backup: 99 restore points exist; delete one first (backup delete <name>)"); return; }
    char name[24]; ksprintf(name, "rp-%04u", num);
    u32 rp = ext2_mkdir(root, name);
    if (!rp) { say(out, "backup: no space for a restore point"); return; }

    rp_stats_t st = {0, 0, 0, 0};
    u32 files = mk_dir_ino(rp, "files");
    if (files) rp_copy_tree(src, files, 0, &st);

    /* config snapshot (settings, no wifi password) */
    char tmp[FS_PATH_MAX]; ksprintf(tmp, "%s/.cfg-snapshot.tmp", home);
    int cn = config_export(tmp);
    fs_node_t *cf = vfs_resolve_path(tmp);
    if (cn > 0 && cf) {
        char *b = (char*)kmalloc((u32)cn + 1);
        if (b) { int r = vfs_read(cf, b, (u32)cn); if (r > 0) put_file(rp, "config.txt", b, (u32)r); kfree(b); }
        vfs_delete(cf);
    }

    rtc_time_t t; char d[16], tm[16];
    rtc_read(&t); rtc_format_date(&t, d); rtc_format_time(&t, tm);
    char man[256];
    int mn = ksprintf(man, "label=%s\nowner=%s\nhome=%s\ncreated=%s %s\nfiles=%u\ndirs=%u\nbytes=%u\nskipped=%u\n",
                      label && label[0] ? label : "-", user_current_name(), home, d, tm,
                      st.files, st.dirs, st.bytes, st.skipped);
    put_file(rp, "MANIFEST", man, (u32)mn);
    say(out, "backup: created %s (%u files, %u folders, %u bytes%s)", name, st.files, st.dirs, st.bytes,
        st.skipped ? ", some items skipped (too large/hidden)" : "");
}

static bool manifest_field(u32 rp, const char *key, char *val, u32 max) {
    u32 mi = ext2_lookup(rp, "MANIFEST"), sz = 0;
    val[0] = '\0';
    if (!mi || !is_reg_inode(mi, &sz) || sz == 0 || sz > 1024) return false;
    char buf[1025]; ext2_inode_t in;
    if (ext2_read_inode(mi, &in) != 0) return false;
    int got = ext2_read_data(&in, 0, buf, sz);
    if (got <= 0) return false;
    buf[got] = '\0';
    u32 kl = (u32)kstrlen(key);
    for (char *p = buf; *p; ) {
        char *e = p; while (*e && *e != '\n') e++;
        if (!kstrncmp(p, key, kl) && p[kl] == '=') {
            u32 l = (u32)(e - (p + kl + 1)); if (l >= max) l = max - 1;
            kmemcpy(val, p + kl + 1, l); val[l] = '\0';
            return true;
        }
        p = *e ? e + 1 : e;
    }
    return false;
}

static void cmd_backup_list(rec_out_fn out) {
    u32 root = ext2_path_to_inode(RP_ROOT);
    u32 n = 0;
    ext2_dirent_info_t *ents = list_of(root, &n);
    u32 shown = 0;
    for (u32 i = 0; i < n; i++) {
        if (kstrncmp(ents[i].name, "rp-", 3)) continue;
        char label[48], when[32], files[16], owner[32];
        manifest_field(ents[i].inode, "label", label, sizeof(label));
        manifest_field(ents[i].inode, "created", when, sizeof(when));
        manifest_field(ents[i].inode, "files", files, sizeof(files));
        manifest_field(ents[i].inode, "owner", owner, sizeof(owner));
        say(out, "%s  %s  %s files  owner=%s  %s", ents[i].name, when, files, owner, label);
        shown++;
    }
    if (!shown) say(out, "no restore points yet (backup create [label])");
    if (ents) kfree(ents);
}

/* Restore files of snapshot dir `src` (ext2) into the VFS folder `dst`. */
static void rp_restore_tree(u32 src, fs_node_t *dst, u32 depth, rp_stats_t *st) {
    if (depth > RP_DEPTH_MAX) return;
    u32 n = 0;
    ext2_dirent_info_t *ents = list_of(src, &n);
    if (!ents) return;
    for (u32 i = 0; i < n; i++) {
        u32 sz = 0;
        if (is_dir_inode(ents[i].inode)) {
            fs_node_t *d = vfs_mkdir(dst, ents[i].name);
            if (!d) { st->skipped++; continue; }
            st->dirs++;
            rp_restore_tree(ents[i].inode, d, depth + 1, st);
        } else if (is_reg_inode(ents[i].inode, &sz)) {
            fs_node_t *f = vfs_mkfile(dst, ents[i].name);
            ext2_inode_t in;
            u8 *buf = (u8*)kmalloc(sz ? sz : 1);
            if (!f || !buf || ext2_read_inode(ents[i].inode, &in) != 0) { if (buf) kfree(buf); st->skipped++; continue; }
            int got = sz ? ext2_read_data(&in, 0, buf, sz) : 0;
            if (got == (int)sz && vfs_write(f, (const char*)buf, sz) >= 0) { st->files++; st->bytes += sz; }
            else st->skipped++;
            kfree(buf);
        }
    }
    kfree(ents);
}

static void cmd_restore(rec_out_fn out, const char *name) {
    u32 root = ext2_path_to_inode(RP_ROOT);
    u32 rp = root ? ext2_lookup(root, name) : 0;
    if (!rp || kstrncmp(name, "rp-", 3)) { say(out, "restore: no such restore point '%s' (backup list)", name); return; }
    char home[64]; user_home(home, sizeof(home));
    char owner[32];
    if (manifest_field(rp, "owner", owner, sizeof(owner)) && kstrcmp(owner, user_current_name()) != 0) {
        say(out, "restore: %s belongs to %s", name, owner); return;
    }
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) { say(out, "restore: %s not found", home); return; }
    rp_stats_t st = {0, 0, 0, 0};
    u32 files = ext2_lookup(rp, "files");
    if (files) rp_restore_tree(files, h, 0, &st);
    u32 applied = 0;
    u32 ci = ext2_lookup(rp, "config.txt"), cs = 0;
    if (ci && is_reg_inode(ci, &cs) && cs && cs <= 8192) {
        char *b = (char*)kmalloc(cs + 1); ext2_inode_t in;
        if (b && ext2_read_inode(ci, &in) == 0) {
            int got = ext2_read_data(&in, 0, b, cs);
            if (got > 0) { b[got] = '\0'; applied = config_apply_text(b, (u32)got); }
        }
        if (b) kfree(b);
    }
    say(out, "restore: %s -> %u files, %u folders restored, %u settings applied%s", name, st.files, st.dirs,
        applied, st.skipped ? " (some items skipped)" : "");
    say(out, "restore: files created after the restore point were left untouched");
}

static void cmd_backup_delete(rec_out_fn out, const char *name) {
    u32 root = ext2_path_to_inode(RP_ROOT);
    if (!root || kstrncmp(name, "rp-", 3) || !ext2_lookup(root, name)) { say(out, "backup: no such restore point '%s'", name); return; }
    say(out, rec_rm_tree(root, name) == 0 ? "backup: deleted %s" : "backup: could not delete %s", name);
}

/* ── Command front end ────────────────────────────────────────────────────── */
static rec_out_fn g_fsck_out;
static void fsck_line(const char *l) { say(g_fsck_out, "%s", l); }

static void cmd_fsck(int argc, char **argv, rec_out_fn out) {
    bool repair = false;
    for (int i = 1; i < argc; i++) if (!kstrcmp(argv[i], "-r") || !kstrcmp(argv[i], "--repair")) repair = true;
    if (repair) {
        u32 home = ext2_path_to_inode("/home");
        u32 f = home ? ext2_create_file(home, ".recovery") : 0;
        if (!f && home) f = ext2_lookup(home, ".recovery");
        say(out, f ? "fsck: repair needs an idle disk. Restart now (power menu) to run it in recovery mode."
                   : "fsck: could not schedule the repair");
        return;
    }
    if (!ext2_is_mounted()) { say(out, "fsck: no ext2 disk mounted"); return; }
    g_fsck_out = out;
    fsck_report_t rep;
    int rc = fsck_run(0, fsck_line, &rep);
    say(out, rc == 0 ? "fsck: result CLEAN" : rc > 0 ? "fsck: result PROBLEMS FOUND (fsck -r schedules a repair)" : "fsck: result UNREADABLE");
}

static void cmd_trash(int argc, char **argv, rec_out_fn out) {
    char home[64]; user_home(home, sizeof(home));
    const char *sub = argc > 1 ? argv[1] : "list";
    if (!kstrcmp(sub, "list")) {
        fs_node_t *t = trash_dir(home, false);
        u32 shown = 0;
        if (t) for (u32 i = 0; i < t->child_count; i++) {
            if (!kstrcmp(t->children[i]->name, TRASH_INFO)) continue;
            say(out, "  %s%s", t->children[i]->name, t->children[i]->type == FS_DIR ? "/" : "");
            shown++;
        }
        say(out, shown ? "%u item(s) in Trash. trash restore <name> | trash empty" : "Trash is empty", shown);
    } else if (!kstrcmp(sub, "restore") && argc > 2) {
        char where[FS_PATH_MAX];
        int r = trash_restore(home, argv[2], where, sizeof(where));
        if (r == 0) say(out, "restored to %s", where); else say(out, "trash: cannot restore '%s' (%d)", argv[2], r);
    } else if (!kstrcmp(sub, "empty")) {
        int n = trash_empty(home);
        if (n >= 0) say(out, "Trash emptied (%d item%s permanently deleted)", n, n == 1 ? "" : "s");
        else say(out, "trash: could not empty");
    } else if (!kstrcmp(sub, "put") && argc > 2) {
        fs_node_t *n = argv[2][0] == '/' ? vfs_resolve_path(argv[2]) : NULL;
        if (!n) { say(out, "trash: use an absolute path"); return; }
        int r = trash_put(n);
        say(out, r == 0 ? "moved to Trash" : "trash: cannot move (%d)", r);
    } else {
        say(out, "usage: trash [list | restore <name> | empty | put </abs/path>]");
    }
}

static void cmd_recovery(int argc, char **argv, rec_out_fn out) {
    const char *sub = argc > 1 ? argv[1] : "status";
    if (!kstrcmp(sub, "status")) {
        bool mounted = ext2_is_mounted();
        say(out, "disk: %s, journal: %s, last shutdown: %s", mounted ? "ext2 mounted" : "not mounted",
            ext2_journal_active() ? "active" : "off", ext2_was_clean() ? "clean" : "UNCLEAN");
        say(out, "recovery mode this boot: %s%s", g_recovery_mode ? "yes" : "no",
            g_ran_fsck ? (g_fsck_rc == 0 ? " (fsck repaired/clean)" : " (fsck left errors)") : "");
        if (g_settings_reset) say(out, "settings were reset to defaults at boot");
    } else if (!kstrcmp(sub, "enter")) {
        u32 home = ext2_path_to_inode("/home");
        u32 f = home ? ext2_create_file(home, ".recovery") : 0;
        if (!f && home) f = ext2_lookup(home, ".recovery");
        say(out, f ? "recovery: next boot will run a disk repair and reset settings. Restart to begin."
                   : "recovery: could not schedule (no ext2 disk?)");
    } else if (!kstrcmp(sub, "cancel")) {
        u32 home = ext2_path_to_inode("/home");
        if (home && ext2_lookup(home, ".recovery")) { ext2_unlink(home, ".recovery"); say(out, "recovery: cancelled"); }
        else say(out, "recovery: nothing scheduled");
    } else {
        say(out, "usage: recovery [status | enter | cancel]   (or pick 'recovery mode' in the boot menu)");
    }
}

bool recovery_command(int argc, char **argv, rec_out_fn out) {
    if (argc < 1) return false;
    const char *c = argv[0];
    if (!kstrcmp(c, "fsck")) { cmd_fsck(argc, argv, out); return true; }
    if (!kstrcmp(c, "trash")) { cmd_trash(argc, argv, out); return true; }
    if (!kstrcmp(c, "recovery")) { cmd_recovery(argc, argv, out); return true; }
    if (!kstrcmp(c, "backup")) {
        const char *s = argc > 1 ? argv[1] : "list";
        if (!kstrcmp(s, "create")) cmd_backup_create(out, argc > 2 ? argv[2] : "");
        else if (!kstrcmp(s, "list")) cmd_backup_list(out);
        else if (!kstrcmp(s, "delete") && argc > 2) cmd_backup_delete(out, argv[2]);
        else say(out, "usage: backup [create [label] | list | delete <name>]   restore <name> brings one back");
        return true;
    }
    if (!kstrcmp(c, "restore")) {
        if (argc < 2) cmd_backup_list(out); else cmd_restore(out, argv[1]);
        return true;
    }
    if (!kstrcmp(c, "config")) {
        const char *s = argc > 1 ? argv[1] : "";
        char home[64]; user_home(home, sizeof(home));
        char def[FS_PATH_MAX]; ksprintf(def, "%s/careos-config.txt", home);
        const char *path = argc > 2 ? argv[2] : def;
        if (!kstrcmp(s, "export")) {
            int r = config_export(path);
            if (r > 0) say(out, "config exported to %s (%d bytes)", path, r); else say(out, "config: export failed (%d)", r);
        } else if (!kstrcmp(s, "import")) {
            u32 a = 0; int r = config_import(path, &a);
            if (r == 0) say(out, "config imported from %s (%u settings applied)", path, a);
            else if (r == -5) say(out, "config: %s is not a CareOS config file", path);
            else say(out, "config: import failed (%d)", r);
        } else if (!kstrcmp(s, "reset")) {
            config_reset_defaults(); say(out, "config: settings reset to defaults");
        } else {
            say(out, "usage: config export [path] | config import [path] | config reset");
        }
        return true;
    }
    return false;
}
