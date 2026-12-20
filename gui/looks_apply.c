/* gui/looks_apply.c -- see looks_apply.h. */
#include "looks_apply.h"
#include "look.h"
#include "theme.h"
#include "theme_defaults.h"
#include "care_wallpaper.h"
#include "icon.h"
#include "wallpics.h"
#include "widgethost.h"
#include "shellprefs.h"
#include "../apps/apps_common.h"

/* ---- the parts of a Look --------------------------------------------------------- */
static void set_mode(bool dark) {
    const careos_settings_t *cfg = settings_get();
    if (cfg->theme_mode == (dark ? 0u : 1u) && g_theme->is_dark == dark) return;
    settings_set_theme_mode(dark ? 0u : 1u);
    user_set_current_theme_preference(dark ? 0u : 1u);
    theme_switch(dark);
}
/* A background colour's name as "#rrggbb"; false: no such colour. */
static bool accent_hex(const char *name, char out[8]) {
    for (u32 i = 0; i < 12; i++) {
        const char *a = CD_WALLS[i].name, *b = name;
        while (*a && (*a | 32) == (*b | 32)) { a++; b++; }
        if (*a || *b) continue;
        out[0] = '#'; theme_color_hex(CD_WALLS[i].color, out + 1);
        return true;
    }
    return false;
}
/* The tokens of a Look (its accent too) as ~/.look text. */
static u32 look_text_of(const look_preset_t *l, char *buf, u32 cap) {
    static look_t k;
    look_init(&k);
    const char *t = l->tokens; char nm[32], v[32];
    while (looks_next_token(&t, nm, sizeof nm, v, sizeof v)) look_put(&k, look_find(nm), v);
    char hex[8];
    if (l->accent[0] && accent_hex(l->accent, hex)) look_put(&k, LK_ACCENT, hex);
    return look_serialize(&k, buf, cap);
}
static void set_wall(u32 wall) {
    wallpics_none();
    if (settings_get()->wallpaper != WALLPAPER_CARE + wall) settings_set_wallpaper(WALLPAPER_CARE + wall);
}
static bool in_list(const char *list, const char *name) {
    char w[32];
    while (looks_next_word(&list, w, sizeof w)) if (!kstrcmp(w, name)) return true;
    return false;
}
static void set_widgets(const char *list, bool theirs_too) {
    for (u32 i = 0; i < widgethost_count(); i++) {
        wh_info_t v;
        if (!widgethost_info(i, &v) || (v.user && !theirs_too)) continue;
        bool want = in_list(list, v.name);
        if (v.on != want) widgethost_set(i, want);
    }
}

/* ---- Looks ------------------------------------------------------------------------ */
static int s_try = -1;
static struct { char look[LOOK_FILE_MAX]; u32 len, wall; bool dark; } s_was;

static void colours(const look_preset_t *l) {
    static char b[LOOK_FILE_MAX];
    u32 n = look_text_of(l, b, sizeof b);
    gui_fade_begin();
    if (n) theme_load(b, n);
    set_mode(l->dark);
    set_wall(l->wall);
}
bool looks_apply(u32 i) {
    const look_preset_t *l = looks_at(i);
    if (!l) return false;
    s_try = -1;
    if (theme_custom_active()) theme_custom_reset();
    colours(l);
    set_widgets(l->widgets, false);
    if (shellprefs_spatial() != l->spatial) shellprefs_set_spatial(l->spatial);
    shellprefs_set_look(l->name);
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    return true;
}
void looks_try(int i) {
    if (i == s_try) return;
    if (i < 0) {                                          /* back to what was there */
        s_try = -1;
        gui_fade_begin();
        theme_load(s_was.look, s_was.len);
        set_mode(s_was.dark);
        if (settings_get()->wallpaper != s_was.wall) settings_set_wallpaper(s_was.wall);
        gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
        return;
    }
    if (!looks_at((u32)i) || theme_custom_active()) return;
    if (s_try < 0) {
        s_was.len = theme_save(s_was.look, sizeof s_was.look);
        s_was.wall = settings_get()->wallpaper;
        s_was.dark = g_theme->is_dark;
        if (!s_was.len) return;
    }
    s_try = i;
    colours(looks_at((u32)i));
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}
int  looks_trying(void) { return s_try; }
void looks_keep(void) { int i = s_try; if (i >= 0) looks_apply((u32)i); }
int  looks_current(void) { return looks_find(shellprefs_look()); }

bool looks_set(const char *token, const char *value) {
    bool ok;
    if (!kstrcmp(token, "mode")) {
        ok = !kstrcmp(value, "dark") || !kstrcmp(value, "light");
        if (ok) { gui_fade_begin(); set_mode(!kstrcmp(value, "dark")); }
    } else if (!kstrcmp(token, "accent")) {
        char hex[8];
        ok = accent_hex(value, hex) && theme_set("color.accent", hex);
    } else {
        int id = look_find(token);
        ok = id >= 0 && !look_def(id)->fixed && id != LK_WALL_PATH && theme_set(token, value);
    }
    if (ok) { shellprefs_set_look(""); gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); }
    return ok;
}

/* ---- packs ------------------------------------------------------------------------ */
static u8 *read_all(fs_node_t *f, u32 max, u32 *len) {
    if (!f || f->type != FS_FILE || !f->size || f->size > max) return NULL;
    u8 *b = (u8 *)kmalloc(f->size);
    if (!b) return NULL;
    int n = vfs_read(f, (char *)b, f->size);
    if (n != (int)f->size) { kfree(b); return NULL; }
    *len = f->size;
    return b;
}
static fs_node_t *home_dir(void) {
    char h[64]; app_home_path(h);
    fs_node_t *d = vfs_resolve_path(h);
    return d && d->type == FS_DIR ? d : NULL;
}
static const char *base_name(const char *p) { const char *b = p; for (; *p; p++) if (*p == '/') b = p + 1; return b; }
/* A file name a pack may carry, made from any name: other letters become '-'. */
static void pack_name(const char *from, char *out) {
    u32 n = (u32)kstrlen(from), dot = n;
    for (u32 i = 0; i < n; i++) if (from[i] == '.') dot = i;
    u32 keep = n - dot;                                   /* the ending, with its dot */
    u32 room = LOOKPACK_NAME - (keep < LOOKPACK_NAME ? keep : 0), k = 0;
    for (u32 i = 0; i < dot && k < room; i++) {
        char c = from[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        out[k++] = ok ? c : '-';
    }
    if (!k || out[0] == '.') out[k ? 0 : k++] = 'p';
    for (u32 i = dot; i < n && k < LOOKPACK_NAME; i++) out[k++] = from[i];
    out[k] = 0;
}

bool looks_export(char *path_out, u32 cap, const char **why) {
    static lookpack_t p;
    static char look[LOOK_FILE_MAX];
    u8 *own[LOOKPACK_FILES] = { 0 };
    u32 nown = 0;
    bool ok = false;
    kmemset(&p, 0, sizeof p);
    *why = "Could not save the look pack";
    kstrcpy(p.name, "My look");
    p.dark = g_theme->is_dark; p.spatial = shellprefs_spatial();
    p.look_len = theme_save(look, sizeof look); p.look = look;
    /* The background: a drawn one by number, or the picture itself. */
    const char *pic = theme_text(LK_WALL_PATH);
    if (!wallpaper_is_care() && pic && pic[0]) {
        u32 len; u8 *b = read_all(vfs_resolve_path(pic), LOOKPACK_FILE_MAX, &len);
        if (!b) { *why = "Your picture is too large to take along"; goto out; }
        own[nown++] = b;
        pack_name(base_name(pic), p.picture);
        kstrcpy(p.file[p.nfile].name, p.picture); p.file[p.nfile].data = b; p.file[p.nfile].len = len; p.nfile++;
        p.wall = -1;
    } else p.wall = (int)wallpaper_style();
    if (p.wall >= (int)LOOKS_WALLS) p.wall = 0;
    /* The widgets on the desktop, and the files of the user's own ones. */
    for (u32 i = 0; i < widgethost_count(); i++) {
        wh_info_t v;
        if (!widgethost_info(i, &v) || !v.on) continue;
        if (kstrlen(p.widgets) + kstrlen(v.name) + 2 >= sizeof p.widgets) break;
        if (p.widgets[0]) kstrcat(p.widgets, " ");
        kstrcat(p.widgets, v.name);
        if (v.user && p.nfile < LOOKPACK_FILES) {
            u32 len; u8 *b = read_all(vfs_resolve_path(v.path), 256u << 10, &len);
            char nm[LOOKPACK_NAME + 1]; ksprintf(nm, "%s.cwidget", v.name);
            if (!b || !lookpack_file_ok(nm)) { if (b) kfree(b); continue; }
            own[nown++] = b;
            kstrcpy(p.file[p.nfile].name, nm); p.file[p.nfile].data = b; p.file[p.nfile].len = len; p.nfile++;
        }
    }
    u32 size = lookpack_size(&p);
    u8 *buf = size ? (u8 *)kmalloc(size) : NULL;
    if (!buf) goto out;
    if (lookpack_write(&p, buf, size) == size) {
        fs_node_t *home = home_dir();
        char name[32];
        fs_node_t *f = NULL;
        for (u32 k = 1; k < 100 && home; k++) {
            if (k == 1) kstrcpy(name, "My look.carelook"); else ksprintf(name, "My look %u.carelook", k);
            if (!vfs_find(home, name)) { f = vfs_mkfile(home, name); break; }
        }
        if (f && vfs_write_atomic(f, (const char *)buf, size) >= 0) {
            char h[64]; app_home_path(h);
            if (kstrlen(h) + 1 + kstrlen(name) < cap) ksprintf(path_out, "%s/%s", h, name);
            ok = true; *why = NULL;
        }
    }
    kfree(buf);
out:
    for (u32 i = 0; i < nown; i++) kfree(own[i]);
    return ok;
}

/* ---- packs on disk ---------------------------------------------------------------- */
static struct { char path[FS_PATH_MAX]; char name[LOOKPACK_NAME + 1]; } s_pack[LOOKS_PACKS_MAX];
static u32 s_npack, s_pack_ms;

u32 looks_packs_scan(void) {
    if (s_pack_ms && timer_ms() - s_pack_ms < 1000u) return s_npack;
    s_pack_ms = timer_ms() | 1u;
    static const char *const SUB[] = { "", "/Downloads", "/Documents" };
    char home[64]; app_home_path(home);
    s_npack = 0;
    for (u32 d = 0; d < 3; d++) {
        char dir[96]; ksprintf(dir, "%s%s", home, SUB[d]);
        fs_node_t *f = vfs_resolve_path(dir);
        if (!f || f->type != FS_DIR) continue;
        if (f->inode_num && !f->children_loaded) vfs_find(f, ".");
        for (u32 i = 0; i < f->child_count && s_npack < LOOKS_PACKS_MAX; i++) {
            fs_node_t *c = f->children[i]; u32 n = (u32)kstrlen(c->name);
            if (c->type != FS_FILE || n <= 9 || kstrcmp(c->name + n - 9, ".carelook")) continue;
            if (kstrlen(dir) + 1 + n >= FS_PATH_MAX) continue;
            ksprintf(s_pack[s_npack].path, "%s/%s", dir, c->name);
            /* its name, from the second line */
            char head[96]; int got = vfs_read(c, head, sizeof head - 1);
            head[got > 0 ? got : 0] = 0;
            const char *at = head; while (*at && *at != '\n') at++;
            char *nm = s_pack[s_npack].name; u32 k = 0;
            if (*at && !kstrncmp(at + 1, "name=", 5)) for (at += 6; *at && *at != '\n' && k < LOOKPACK_NAME; ) nm[k++] = *at++;
            nm[k] = 0;
            if (!k) { kmemcpy(nm, c->name, n - 9 < LOOKPACK_NAME ? n - 9 : LOOKPACK_NAME); nm[n - 9 < LOOKPACK_NAME ? n - 9 : LOOKPACK_NAME] = 0; }
            s_npack++;
        }
    }
    return s_npack;
}
const char *looks_pack_path(u32 i) { return i < s_npack ? s_pack[i].path : ""; }
const char *looks_pack_name(u32 i) { return i < s_npack ? s_pack[i].name : ""; }

/* ~/<dir>/<name>; an existing file of the user's is never written over. */
static bool put_file(const char *dir, const char *name, const u8 *data, u32 len, char *path_out) {
    fs_node_t *home = home_dir();
    if (!home) return false;
    fs_node_t *d = vfs_find(home, dir);
    if (!d) d = vfs_mkdir(home, dir);
    if (!d || d->type != FS_DIR) return false;
    char nm[LOOKPACK_NAME + 8];
    kstrcpy(nm, name);
    fs_node_t *f = vfs_find(d, nm);
    if (f && f->size == len) {                            /* the same file already: use it */
        u32 n; u8 *b = read_all(f, len, &n);
        bool same = b && !kmemcmp(b, data, len);
        if (b) kfree(b);
        if (same) goto done;
    }
    if (f) { ksprintf(nm, "look-%s", name); f = vfs_find(d, nm); }
    if (!f) f = vfs_mkfile(d, nm);
    if (!f || vfs_write_atomic(f, (const char *)data, len) < 0) return false;
done:
    if (path_out) { char h[64]; app_home_path(h); ksprintf(path_out, "%s/%s/%s", h, dir, nm); }
    return true;
}

bool looks_import(const char *path, const char **why) {
    static lookpack_t p;
    u32 len;
    u8 *buf = read_all(vfs_resolve_path(path), LOOKPACK_MAX + 4096u, &len);
    if (!buf) { *why = "That look pack can't be opened"; return false; }
    if (!lookpack_read(buf, len, &p, why)) { kfree(buf); return false; }
    char pic[FS_PATH_MAX]; pic[0] = 0;
    bool widgets = false;
    for (u32 i = 0; i < p.nfile; i++) {
        lookpack_file_t *f = &p.file[i];
        u32 n = (u32)kstrlen(f->name);
        if (n > 8 && !kstrcmp(f->name + n - 8, ".cwidget")) {
            fs_node_t *home = home_dir();
            fs_node_t *d = home ? vfs_find(home, "Widgets") : NULL;
            if (d && vfs_find(d, f->name)) continue;      /* theirs stays */
            widgets |= put_file("Widgets", f->name, f->data, f->len, NULL);
        } else if (p.wall < 0 && !kstrcmp(f->name, p.picture)) {
            if (!put_file("Pictures", f->name, f->data, f->len, pic)) { *why = "Could not save the pack's picture"; kfree(buf); return false; }
        }
    }
    if (widgets) widgethost_reload();
    /* The tokens, without a picture path from another computer. */
    static look_t k;
    static char text[LOOK_FILE_MAX];
    if (!p.look_len || !look_parse(p.look, p.look_len, &k)) look_init(&k);
    look_clear(&k, LK_WALL_PATH);
    u32 n = look_serialize(&k, text, sizeof text);
    if (theme_custom_active()) theme_custom_reset();
    gui_fade_begin();
    if (n) theme_load(text, n);
    set_mode(p.dark);
    if (p.wall >= 0) set_wall((u32)p.wall);
    else wallpics_use(pic);
    if (p.accent[0]) { char hex[8]; if (accent_hex(p.accent, hex)) theme_set("color.accent", hex); }
    set_widgets(p.widgets, true);
    if (shellprefs_spatial() != p.spatial) shellprefs_set_spatial(p.spatial);
    shellprefs_set_look("");
    kfree(buf);
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    *why = NULL;
    return true;
}

/* ---- trying on by hovering (Settings > Appearance) -------------------------------- */
static struct { rect_t r; int look; } s_card[12];
static u32 s_ncard;
static int s_over = -1;
static u32 s_over_ms;

void looks_hover_begin(void) { s_ncard = 0; }
void looks_hover_add(int look, rect_t r) { if (s_ncard < 12) { s_card[s_ncard].r = r; s_card[s_ncard].look = look; s_ncard++; } }
int  looks_hover_over(void) { return s_over; }

bool looks_hover_tick(void) {
    window_t *f = wm_focused();
    int at = -1;
    if (f && f->app == APP_SETTINGS && s_ncard) {
        i32 x, y; wm_pointer(&x, &y);
        for (u32 i = 0; i < s_ncard; i++) if (rect_contains(s_card[i].r, x, y)) at = s_card[i].look;
    } else s_ncard = 0;                                   /* Settings went away: those places mean nothing now */
    u32 now = timer_ms();
    if (at != s_over) { s_over = at; s_over_ms = now; return s_try >= 0 || at >= 0; }
    u32 held = now - s_over_ms;
    if (at >= 0 && at != s_try && held >= 450 && !(s_try < 0 && at == looks_current())) { looks_try(at); return true; }
    if (at < 0 && s_try >= 0 && held >= 250) { looks_try(-1); return true; }
    return false;
}
