/* CareOS v9 -- apps/app_pkgmgr.c -- CareHub (the Packages app; v10 Store, Phase 3 spec §6)
 *
 * CareOS has no package server, so the Store shows what really exists:
 * installed packages (carepkg's registry) and .care files on this computer
 * (Downloads, the home folder and /tmp). A file that is newer than the
 * installed copy is a real update. apps/store_model.c parses manifests and
 * decides the page state (host-tested). */
#include "apps_common.h"
#include "ui.h"
#include "store_model.h"
#include "pkgrepo_net.h"
#include "catalog.h"

#define AVAIL_MAX 64
#define PHITS     160

enum { V_DISCOVER = 0, V_INSTALLED, V_UPDATES, V_CATEGORY, V_KIND };
enum {
    PA_NONE = 0, PA_VIEW, PA_CAT, PA_SEARCH, PA_GET, PA_UPDATE, PA_REMOVE, PA_UPDATE_ALL,
    PA_NEWPKG, PA_SHEET_OK, PA_SHEET_CANCEL, PA_SHOW_INSTALLED, PA_REPO_SYNC, PA_KIND, PA_APPLY, PA_RESET_THEME
};
typedef struct { rect_t r; u8 act; i32 arg; } phit_t;

typedef struct {
    care_manifest_t m;
    char path[FS_PATH_MAX];
    pkg_rel_t rel;
    bool remote;            /* from the repository index, not a local file */
    u8 kind;                /* catalog_kind_t */
} avail_t;

typedef struct {
    avail_t avail[AVAIL_MAX]; u32 navail;
    char    cats[12][32]; u32 ncats;
    u32     view; i32 cat; i32 kind;      /* kind: the CareHub kind row, CK_* */
    char    search[32]; u32 search_len; bool search_focus;
    bool    sheet; char pname[32]; u32 pname_len;
    i32     remove_armed; u32 remove_ms;
    u32     scan_ms;
    phit_t  hits[PHITS]; u32 nhits;
} pstate_t;

static pstate_t *pst(window_t *w) {
    if (!w->app_state) {
        pstate_t *s = (pstate_t *)kmalloc(sizeof(pstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        s->remove_armed = -1; s->kind = CK_ANY;
        w->app_state = s;
    }
    return (pstate_t *)w->app_state;
}
static void hit(pstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < PHITS) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

/* -- Model ---------------------------------------------------------------------- */
/* The installed version of name, or NULL. */
static const char *installed_version(const char *name, char *buf) {
    for (u32 i = 0; i < carepkg_count(); i++) {
        char n[32], v[16], d[128], c[32]; bool inst;
        if (carepkg_get_info(i, n, v, d, c, &inst) && inst && !kstrcmp(n, name)) { kstrcpy(buf, v); return buf; }
    }
    return NULL;
}

static void add_cat(pstate_t *s, const char *c) {
    if (!c[0]) return;
    for (u32 i = 0; i < s->ncats; i++) if (!kstrcmp(s->cats[i], c)) return;
    if (s->ncats < 12) { kstrncpy(s->cats[s->ncats], c, 31); s->cats[s->ncats][31] = '\0'; s->ncats++; }
}

/* -- Providers ------------------------------------------------------------------ */
/* The built-in "local" provider: the system catalog in /system/store plus any .care file in
 * Downloads, the home folder and /tmp. The "repo" provider lists the cached repository index
 * (pkgrepo_net.c); its entries carry ref "repo:<name>" and are installed through
 * pkgrepo_install (fetch + SHA-256 verify + dependencies) instead of a local file. */
#define REPO_REF "repo:"
static void local_scan_dir(const char *dirpath, catalog_entry_t *out, u32 max, u32 *n) {
    fs_node_t *d = vfs_resolve_path(dirpath);
    if (!d || d->type != FS_DIR) return;
    for (u32 i = 0; i < d->child_count && *n < max; i++) {
        fs_node_t *f = d->children[i];
        const char *e = kstrrchr(f->name, '.');
        if (f->type != FS_FILE || !e || (kstrcmp(e, ".care") && kstrcmp(e, ".cpk"))) continue;
        care_manifest_t m;
        if (!care_manifest_parse(vfs_file_str(f), f->size, &m)) continue;
        catalog_entry_t *c = &out[*n];
        kmemset(c, 0, sizeof *c);
        kstrcpy(c->name, m.name); kstrcpy(c->version, m.version); kstrcpy(c->description, m.description);
        kstrcpy(c->category, m.category); kstrcpy(c->author, m.author); kstrcpy(c->tags, m.tags);
        c->kind = (u8)catalog_kind_of(m.kind, m.category);
        vfs_get_path(f, c->ref, sizeof c->ref);
        (*n)++;
    }
}

static u32 local_list(catalog_entry_t *out, u32 max) {
    u32 n = 0;
    char home[64], dl[80];
    app_home_path(home);
    kstrcpy(dl, home); kstrcat(dl, "/Downloads");
    local_scan_dir("/system/store", out, max, &n); local_scan_dir(dl, out, max, &n);
    local_scan_dir(home, out, max, &n); local_scan_dir("/tmp", out, max, &n);
    return n;
}

static int local_fetch(const catalog_entry_t *e, char *path, u32 cap) {
    if (!e->ref[0] || kstrlen(e->ref) + 1 > cap) return -1;
    kstrcpy(path, e->ref);
    return 0;
}

static const catalog_provider_t LOCAL_PROVIDER = { "local", local_list, local_fetch };

/* Repository provider: the cached, verified index. A repo package only wins over a local file
 * when it is newer (catalog_collect keeps the highest version). */
static u32 repo_list(catalog_entry_t *out, u32 max) {
    const repo_index_t *ix = pkgrepo_cached();
    u32 n = 0;
    if (!ix) return 0;
    for (u32 i = 0; i < ix->count && n < max; i++) {
        const repo_pkg_t *p = &ix->pkg[i];
        catalog_entry_t *c = &out[n++];
        kmemset(c, 0, sizeof *c);
        kstrncpy(c->name, p->name, 31); kstrncpy(c->version, p->version, 15);
        kstrncpy(c->description, p->description, 95); kstrncpy(c->category, p->category, 31);
        kstrcpy(c->author, "repository");
        c->kind = (u8)catalog_kind_of("", p->category);
        kstrcpy(c->ref, REPO_REF); kstrncpy(c->ref + 5, p->name, 31);
    }
    return n;
}

/* Nothing is downloaded until the user presses Get/Update; the "path" marks the entry remote. */
static int repo_fetch(const catalog_entry_t *e, char *path, u32 cap) {
    if (kstrlen(e->ref) + 1 > cap) return -1;
    kstrcpy(path, e->ref);
    return 0;
}

static const catalog_provider_t REPO_PROVIDER = { "repo", repo_list, repo_fetch };

/* Kind and tags of an installed package, from the manifest the installer kept. */
static void installed_meta(const char *name, const char *cat, u32 *kind, char *tags, u32 cap) {
    char p[96]; kstrcpy(p, "/apps/"); kstrcat(p, name); kstrcat(p, "/manifest.care");
    fs_node_t *f = vfs_resolve_path(p);
    care_manifest_t m;
    tags[0] = '\0';
    if (f && f->type == FS_FILE && care_manifest_parse(vfs_file_str(f), f->size, &m)) {
        *kind = catalog_kind_of(m.kind, m.category);
        kstrncpy(tags, m.tags, cap - 1); tags[cap - 1] = '\0';
    } else *kind = catalog_kind_of("", cat);
}

static void store_scan(pstate_t *s) {
    static catalog_entry_t ents[AVAIL_MAX];
    s->navail = 0; s->ncats = 0;
    catalog_register_provider(&LOCAL_PROVIDER);
    catalog_register_provider(&REPO_PROVIDER);
    u32 n = catalog_collect(ents, AVAIL_MAX);
    for (u32 i = 0; i < n; i++) {
        avail_t *a = &s->avail[s->navail++];
        kmemset(a, 0, sizeof *a);
        kstrcpy(a->m.name, ents[i].name); kstrcpy(a->m.version, ents[i].version);
        kstrcpy(a->m.description, ents[i].description); kstrcpy(a->m.category, ents[i].category);
        kstrcpy(a->m.author, ents[i].author); kstrcpy(a->m.tags, ents[i].tags);
        a->kind = ents[i].kind;
        if (catalog_fetch(&ents[i], a->path, sizeof a->path) != 0) { s->navail--; continue; }
        a->remote = !kstrncmp(a->path, REPO_REF, 5);
        char v[16];
        a->rel = store_relation(installed_version(a->m.name, v), a->m.version);
        add_cat(s, a->m.category);
    }
    for (u32 i = 0; i < carepkg_count(); i++) {
        char nm[32], v[16], d[128], c[32]; bool inst;
        if (carepkg_get_info(i, nm, v, d, c, &inst) && inst) add_cat(s, c);
    }
    s->scan_ms = timer_ms();
}

static store_counts_t counts(pstate_t *s) {
    store_counts_t c = { 0, 0, 0 };
    for (u32 i = 0; i < carepkg_count(); i++) {
        char n[32], v[16], d[128], cat[32]; bool inst;
        if (carepkg_get_info(i, n, v, d, cat, &inst) && inst) c.installed++;
    }
    for (u32 i = 0; i < s->navail; i++) {
        if (s->avail[i].rel == PKG_NEW) c.fresh++;
        if (s->avail[i].rel == PKG_UPDATE) c.updates++;
    }
    return c;
}

/* One test for every list: category row, kind row and the multi-word search box. */
static bool matches(pstate_t *s, const char *name, const char *desc, const char *cat, const char *tags, u32 kind) {
    if (s->view == V_CATEGORY && s->cat >= 0 && (u32)s->cat < s->ncats && kstrcmp(cat, s->cats[s->cat])) return false;
    return catalog_matches(name, desc, cat, tags, kind, s->view == V_KIND ? s->kind : CK_ANY, s->search);
}

/* -- Actions ---------------------------------------------------------------------- */
static void do_install(window_t *w, pstate_t *s, u32 i, bool update) {
    if (i >= s->navail) return;
    avail_t *a = &s->avail[i];
    w->pkgmgr_installing = true;
    int rc;
    if (a->remote) rc = pkgrepo_install(a->m.name);        /* fetch + SHA-256 verify + deps; replaces in place */
    else {
        if (update) carepkg_remove(a->m.name);             /* reinstall would duplicate */
        rc = carepkg_install(a->path);
    }
    w->pkgmgr_installing = false;
    char msg[96];
    kstrcpy(msg, a->m.name); kstrcat(msg, rc == 0 ? (update ? " updated to " : " installed, version ") : " couldn't be installed");
    if (rc == 0) kstrcat(msg, a->m.version);
    else if (a->remote && pkgrepo_last_error()[0]) { kstrcpy(msg, "Repository: "); kstrncpy(msg + 12, pkgrepo_last_error(), 80); msg[92] = 0; }
    notify_push("CareHub", msg, rc == 0 ? g_theme->success : g_theme->error);
    if (rc == 0 && a->kind == CK_THEME) notify_push("CareHub", "Open Installed, then Apply, to wear this theme", g_theme->info);
    store_scan(s);
}

/* Apply an installed theme package: its theme.ctheme payload recolours the desktop (and is remembered). */
static void apply_theme_pkg(const char *name) {
    char p[96]; kstrcpy(p, "/apps/"); kstrcat(p, name); kstrcat(p, "/theme.ctheme");
    fs_node_t *f = vfs_resolve_path(p);
    theme_pkg_t t;
    if (!f || f->type != FS_FILE || !theme_pkg_parse(vfs_file_str(f), f->size, &t)) {
        notify_push("CareHub", "That theme package is damaged", g_theme->error);
        return;
    }
    theme_apply_custom(&t);
    theme_custom_remember(&t);
    notify_push("CareHub", "Theme applied. Reset it from Theme Studio.", g_theme->success);
}

/* -- Drawing ----------------------------------------------------------------------- */
#include "tokens.h"
typedef struct { u32 body, side, line, ink, ink2, muted, sel, field, card; bool dark; } ppal_t;
static ppal_t ppal(void) {
    ppal_t p;
    p.dark = g_theme->is_dark;
    /* CareOS Next roles. */
    p.body = g_theme->window_body; p.side = g_theme->pane;
    p.line = g_theme->line;
    p.ink = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->tx3;
    p.sel = tk_soft(p.side);
    p.field = g_theme->field;
    p.card = g_theme->card;
    return p;
}


static bool has(const char *h, const char *n) {
    for (; *h; h++) {
        const char *a = h, *b = n;
        while (*a && *b && (*a | 32) == *b) { a++; b++; }
        if (!*b) return true;
    }
    return false;
}

/* Packages carry no artwork yet, so pick the closest system icon from what the
 * name and category say; the generic store icon is the last resort. */
static ui_icon_t pkg_icon(const char *name, const char *cat) {
    if (has(name, "calc") || has(name, "counter")) return UI_ICON_CALC;
    if (has(name, "clock") || has(name, "watch") || has(name, "timer")) return UI_ICON_CLOCK;
    if (has(name, "studio") || has(name, "edit") || has(name, "code")) return UI_ICON_EDITOR;
    if (has(name, "paint") || has(name, "draw")) return UI_ICON_PAINT;
    if (has(name, "note")) return UI_ICON_NOTES;
    if (has(name, "music") || has(name, "radio")) return UI_ICON_MUSIC;
    if (has(name, "photo") || has(name, "image")) return UI_ICON_PHOTOS;
    if (has(name, "term") || has(name, "shell")) return UI_ICON_TERMINAL;
    if (has(cat, "game")) return UI_ICON_GAMES;
    if (has(cat, "dev")) return UI_ICON_EDITOR;
    if (has(cat, "demo")) return UI_ICON_PAINT;
    if (has(cat, "util")) return UI_ICON_SETTINGS;
    return UI_ICON_STORE;
}

/* A small button (28 px, 8 radius), right-aligned at x in the 34 px slot the
 * v10 pill had; returns its width. */
static i32 pill(i32 x, i32 y, const char *label, u32 bg, u32 fg) {
    i32 w = gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 20, h = TK_BTN_SM_H;
    i32 by = y + (34 - h) / 2;
    i32 mx, my; wm_pointer(&mx, &my);
    bool hot = rect_contains(rect_make(x - w, by, w, h), mx, my);
    gfx_rect_rounded(x - w, by, w, h, TK_R_CONTROL, hot && bg == g_theme->card ? g_theme->hover2 : bg);
    if (bg == g_theme->card || bg == g_theme->hover2) gfx_rect_rounded_outline(x - w, by, w, h, TK_R_CONTROL, tk_hair(bg));
    else if (hot) gfx_rect_rounded_blend(x - w, by, w, h, TK_R_CONTROL, CD_WHITE, 20);
    gfx_str_role(x - w + 10, gfx_role_label_y(by, h, FONT_ROLE_UI, 1, FONT_W_BOLD), label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
    return w;
}

/* One package card; returns nothing, registers the action. kind: 0 get, 1 update, 2 remove, 3 installed (no action) */
static void pkg_card(pstate_t *s, const ppal_t *p, i32 x, i32 y, i32 w, const char *name, const char *ver,
                     const char *desc, const char *cat, u32 kind, i32 arg, u32 ckind) {
    i32 h = 76;
    gfx_rect_rounded_outline(x, y, w, h, TK_R_WINDOW, p->line);         /* a row in a group, not a filled card */
    ui_app_icon(pkg_icon(name, cat), x + 14, y + 18, 40);
    const char *lab = kind == 0 ? "Get" : kind == 1 ? "Update" : kind == 2 ? (s->remove_armed == arg && timer_ms() - s->remove_ms < 3000 ? "Sure?" : "Remove") : "Installed";
    u32 bg = kind == 0 ? g_theme->care : kind == 1 ? g_theme->card : kind == 2 ? (lab[0] == 'S' ? g_theme->error : (g_theme->card)) : 0;
    u32 fg = kind == 0 ? g_theme->on_care : kind == 1 ? g_theme->ink : kind == 2 ? (lab[0] == 'S' ? (g_theme->is_dark ? CD_DANGER_INK : CD_WHITE) : p->ink) : 0;
    i32 bw;
    if (kind == 3) {
        bw = gfx_str_role_width(lab, FONT_ROLE_UI, 1, FONT_W_BOLD) + 24;
        ui_glyph(UI_GLYPH_CHECK, x + w - 14 - bw, y + (h - 16) / 2, 16, g_theme->success);
        gfx_str_role(x + w - 14 - bw + 20, gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_BOLD), lab, g_theme->success, FONT_ROLE_UI, 1, FONT_W_BOLD);
    } else {
        bw = pill(x + w - 14, y + (h - 34) / 2, lab, bg, fg);
        hit(s, rect_make(x + w - 14 - bw, y + (h - 34) / 2, bw, 34), kind == 0 ? PA_GET : kind == 1 ? PA_UPDATE : PA_REMOVE, arg);
    }
    if (ckind == CK_THEME && (kind == 2 || kind == 3)) {          /* an installed theme can be worn */
        i32 aw = pill(x + w - 14 - bw - 8, y + (h - 34) / 2, "Apply", g_theme->care, g_theme->on_care);
        hit(s, rect_make(x + w - 14 - bw - 8 - aw, y + (h - 34) / 2, aw, 34), PA_APPLY, arg);
        bw += aw + 8;
    }
    i32 tx = x + 68, tmax = w - 68 - bw - 26;
    gfx_str_role_fit(tx, y + 12, tmax, name, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    i32 nw = gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD);
    if (nw + 60 < tmax) gfx_str_role(tx + nw + 8, y + 12 + (lh(1) - lh(0)) / 2 + 1, ver, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role_fit(tx, y + 12 + lh(1) + 1, tmax, desc[0] ? desc : "No description", p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    {   /* kind tag under the description */
        const char *kl = catalog_kind_id(ckind);
        i32 kw = gfx_str_role_width(kl, FONT_ROLE_UI, 0, FONT_W_BOLD) + 12;
        gfx_rect_rounded(tx, y + h - 6 - lh(0) - 2, kw, lh(0) + 2, TK_R_TINY, g_theme->card);
        gfx_str_role(tx + 6, y + h - 6 - lh(0) - 1, kl, p->muted, FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
}

static void section_title(const ppal_t *p, i32 x, i32 y, const char *t) {
    gfx_str_role(x, y, t, p->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
}

void app_pkgmgr_init(window_t *w){
    w->pkgmgr_tab = 0; w->pkgmgr_sel = 0;
    w->input_buf[0] = '\0'; w->input_len = 0;
    kstrcpy(w->pkgmgr_status, "Ready");
    pstate_t *s = pst(w);
    if (s) { s->cat = -1; s->kind = CK_ANY; store_scan(s); }
}

void app_pkgmgr_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    pstate_t *s = pst(w);
    ppal_t p = ppal();
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.body);
    if (!s) return;
    s->nhits = 0;
    if (timer_ms() - s->scan_ms > 3000) store_scan(s);         /* new files appear on their own */
    store_counts_t c = counts(s);

    /* Sidebar */
    i32 sbw = cr.w >= 820 ? 200 : TK_SIDE_W;
    gfx_rect(cr.x, cr.y, sbw, cr.h, p.side);
    gfx_vline(cr.x + sbw, cr.y, cr.h, p.line);
    i32 sx = cr.x + 8, sw = sbw - 16, y = cr.y + 10;
    i32 pmx, pmy; wm_pointer(&pmx, &pmy);
    {
        rect_t r = rect_make(sx, y, sw, TK_FIELD_H);
        ui_field_frame(r, TK_R_BUTTON, s->search_focus);
        ui_glyph(UI_GLYPH_SEARCH, r.x + 10, r.y + (r.h - 14) / 2, 14, p.muted);
        i32 ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (s->search_len) gfx_str_role_fit(r.x + 30, ty, r.w - 38, s->search, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        else gfx_str_role_fit(r.x + 30, ty, r.w - 38, "Search CareHub", p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (s->search_focus && ((timer_ms() / 500) & 1) == 0) {
            i32 cx = r.x + 30 + (s->search_len ? gfx_str_role_width(s->search, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0);
            if (cx < r.x + r.w - 8) gfx_rect(cx, ty + 1, 2, lh(1) - 2, g_theme->ac);
        }
        hit(s, r, PA_SEARCH, 0);
        y += TK_FIELD_H + 8;
    }
    struct { const char *label; u32 view; i32 cat; u32 badge; } rows[32];
    u32 nr = 0;
    rows[nr].label = "Discover"; rows[nr].view = V_DISCOVER; rows[nr].cat = -1; rows[nr].badge = 0; nr++;
    for (u32 k = 0; k < CK_COUNT; k++) { rows[nr].label = catalog_kind_label(k); rows[nr].view = V_KIND; rows[nr].cat = (i32)k; rows[nr].badge = 0; nr++; }
    u32 sep = nr;
    rows[nr].label = "Installed"; rows[nr].view = V_INSTALLED; rows[nr].cat = -1; rows[nr].badge = 0; nr++;
    if (c.updates) { rows[nr].label = "Updates"; rows[nr].view = V_UPDATES; rows[nr].cat = -1; rows[nr].badge = c.updates; nr++; }
    u32 sep2 = nr;
    for (u32 i = 0; i < s->ncats && nr < 30; i++) { rows[nr].label = s->cats[i]; rows[nr].view = V_CATEGORY; rows[nr].cat = (i32)i; rows[nr].badge = 0; nr++; }
    for (u32 i = 0; i < nr; i++) {
        if (i == sep || i == sep2) { gfx_hline(sx + 6, y + 5, sw - 12, p.line); y += 11; }
        if (y + TK_ROW_H > cr.y + cr.h - 56) break;             /* small window: the rest scroll out of view, kinds stay first */
        bool on = s->view == rows[i].view && (rows[i].view == V_CATEGORY ? s->cat == rows[i].cat : rows[i].view == V_KIND ? s->kind == rows[i].cat : true);
        rect_t r = rect_make(sx, y, sw, TK_ROW_H);
        ui_glyph_t g = rows[i].view == V_DISCOVER ? UI_GLYPH_SPARK : rows[i].view == V_INSTALLED ? UI_GLYPH_CHECK
                     : rows[i].view == V_UPDATES ? UI_GLYPH_DOWNLOAD : rows[i].view == V_KIND ? UI_GLYPH_BOX : UI_GLYPH_FOLDER;
        ui_row(r, g, rows[i].label, rect_contains(r, pmx, pmy), on, p.side);
        if (rows[i].badge) {
            char b[8]; kutoa(rows[i].badge, b, 10);
            i32 bw = gfx_str_role_width(b, FONT_ROLE_UI, 0, FONT_W_BOLD) + 12; if (bw < 20) bw = 20;
            gfx_rect_rounded(sx + sw - 8 - bw, y + 7, bw, 20, 10, g_theme->ac);
            gfx_str_role(sx + sw - 8 - bw + (bw - gfx_str_role_width(b, FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2, gfx_role_label_y(y + 7, 20, FONT_ROLE_UI, 0, FONT_W_BOLD), b, g_theme->ac_ink, FONT_ROLE_UI, 0, FONT_W_BOLD);
        }
        hit(s, r, rows[i].view == V_CATEGORY ? PA_CAT : rows[i].view == V_KIND ? PA_KIND : PA_VIEW,
            rows[i].view == V_CATEGORY || rows[i].view == V_KIND ? rows[i].cat : (i32)rows[i].view);
        y += TK_ROW_H + 2;
    }
    {   /* New package (template) */
        rect_t r = rect_make(sx, cr.y + cr.h - 10 - TK_ROW_H, sw, TK_ROW_H);
        ui_row(r, UI_GLYPH_PLUS, "New package", rect_contains(r, pmx, pmy), false, p.side);
        hit(s, r, PA_NEWPKG, 0);
    }

    /* Main */
    i32 mx = cr.x + sbw + 30, mw = cr.w - sbw - 60, my = cr.y + 26;
    gfx_set_clip(cr.x + sbw + 1, cr.y, cr.w - sbw - 1, cr.h);
    i32 cols = mw >= 900 ? 3 : mw >= 560 ? 2 : 1;
    i32 cw = (mw - (cols - 1) * 12) / cols;
    if (s->view == V_DISCOVER && !s->search_len) {
        /* Hero: how packages work here (there is no online store) */
        i32 hh = 216;   /* the wrapped blurb is two lines; the button sits below it */
        gfx_rect_rounded(mx, my, mw, hh, TK_R_POP, g_theme->card);
        gfx_rect_rounded_outline(mx, my, mw, hh, TK_R_POP, tk_hair(g_theme->card));
        if (mw >= 640) ui_care_logo(mx + mw - 34 - 96, my + 22, 96);
        gfx_str_role(mx + 34, my + 30, "CAREHUB", g_theme->ac_tx, FONT_ROLE_UI, 0, FONT_W_BOLD);
        gfx_str_role_fit(mx + 34, my + 30 + lh(0) + 8, mw - 220, "Apps, themes and more.", g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        gfx_str_role_wrap(mx + 34, my + 30 + lh(0) + 8 + gfx_role_line_h(FONT_ROLE_DISPLAY, 2) + 6, mw - 260,
                          "Apps, Pip extensions, widgets, themes and developer tools from the built-in catalog or a repository (Check repository). Any .care file in Downloads, your home folder or /tmp shows up too.",
                          g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2);
        i32 bw = gfx_str_role_width("See installed", FONT_ROLE_UI, 1, FONT_W_BOLD) + 28;
        pill(mx + 34 + bw, my + hh - 26 - 34, "See installed", g_theme->hover2, g_theme->ink);
        hit(s, rect_make(mx + 34, my + hh - 26 - 34, bw, 34), PA_SHOW_INSTALLED, 0);
        {   /* Check repository: fetches the index (blocks until the network answers) */
            i32 cw2 = gfx_str_role_width("Check repository", FONT_ROLE_UI, 1, FONT_W_BOLD) + 28;
            pill(mx + 34 + bw + 10 + cw2, my + hh - 26 - 34, "Check repository", g_theme->care, g_theme->on_care);
            hit(s, rect_make(mx + 34 + bw + 10, my + hh - 26 - 34, cw2, 34), PA_REPO_SYNC, 0);
        }
        my += hh + 22;
        /* Updates banner, only with real updates */
        if (store_state(c) == STORE_UPDATES) {
            i32 bh = 68;
            gfx_rect_rounded(mx, my, mw, bh, TK_R(18), g_theme->card);
            gfx_rect_rounded(mx + 14, my + 14, 40, 40, TK_R(12), g_theme->care);
            ui_glyph(UI_GLYPH_RESTART, mx + 24, my + 24, 20, g_theme->on_care);
            char t[48]; kutoa(c.updates, t, 10); kstrcat(t, c.updates == 1 ? " update ready" : " updates ready");
            gfx_str_role(mx + 68, my + 14, t, p.ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
            gfx_str_role(mx + 68, my + 14 + lh(2) + 2, "Newer versions in the repository or in .care files", p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            i32 uw = gfx_str_role_width("Update all", FONT_ROLE_UI, 2, FONT_W_BOLD) + 36;
            gfx_rect_rounded(mx + mw - 14 - uw, my + 14, uw, 40, TK_R(12), g_theme->card);
            gfx_str_role(mx + mw - 14 - uw + 18, gfx_role_label_y(my + 14, 40, FONT_ROLE_UI, 2, FONT_W_BOLD), "Update all", g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
            hit(s, rect_make(mx + mw - 14 - uw, my + 14, uw, 40), PA_UPDATE_ALL, 0);
            my += bh + 22;
        }
        section_title(&p, mx, my, "Ready to install");
        my += gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 12;
        u32 k = 0;
        for (u32 i = 0; i < s->navail; i++) {
            if (s->avail[i].rel != PKG_NEW) continue;
            pkg_card(s, &p, mx + (i32)(k % (u32)cols) * (cw + 12), my + (i32)(k / (u32)cols) * 88, cw,
                     s->avail[i].m.name, s->avail[i].m.version, s->avail[i].m.description, s->avail[i].m.category, 0, (i32)i, s->avail[i].kind);
            k++;
        }
        if (!k) {
            gfx_str_role_wrap(mx, my, mw, store_state(c) == STORE_EMPTY
                ? "Nothing here yet. Download a .care file, or make one with New package."
                : "Everything found is already installed. New .care files will show up here.",
                p.muted, FONT_ROLE_UI, 2, FONT_W_REGULAR, 2);
        }
    } else {
        const char *title = s->search_len ? "Search" : s->view == V_INSTALLED ? "Installed" : s->view == V_UPDATES ? "Updates"
                          : s->view == V_KIND ? catalog_kind_label((u32)s->kind)
                          : (s->cat >= 0 && (u32)s->cat < s->ncats ? s->cats[s->cat] : "CareHub");
        gfx_str_role(mx, my, title, p.ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        my += gfx_role_line_h(FONT_ROLE_DISPLAY, 2) + 16;
        u32 k = 0;
        bool show_inst = s->view != V_UPDATES;
        bool show_avail = s->view != V_INSTALLED;
        if (show_inst) {
            for (u32 i = 0; i < carepkg_count(); i++) {
                char n[32], v[16], d[128], ct[32]; bool inst;
                if (!carepkg_get_info(i, n, v, d, ct, &inst) || !inst) continue;
                u32 ik; char itags[48];
                installed_meta(n, ct, &ik, itags, sizeof itags);
                if (!matches(s, n, d, ct, itags, ik)) continue;
                pkg_card(s, &p, mx + (i32)(k % (u32)cols) * (cw + 12), my + (i32)(k / (u32)cols) * 88, cw, n, v, d, ct,
                         s->view == V_INSTALLED ? 2u : 3u, (i32)i, ik);
                k++;
            }
        }
        if (show_avail) {
            for (u32 i = 0; i < s->navail; i++) {
                avail_t *a = &s->avail[i];
                if (a->rel == PKG_SAME || a->rel == PKG_OLDER) continue;
                if (s->view == V_UPDATES && a->rel != PKG_UPDATE) continue;
                if ((s->view == V_CATEGORY || s->view == V_KIND) && a->rel == PKG_UPDATE) continue;   /* the installed card covers it */
                if (!matches(s, a->m.name, a->m.description, a->m.category, a->m.tags, a->kind)) continue;
                pkg_card(s, &p, mx + (i32)(k % (u32)cols) * (cw + 12), my + (i32)(k / (u32)cols) * 88, cw,
                         a->m.name, a->m.version, a->m.description, a->m.category, a->rel == PKG_UPDATE ? 1u : 0u, (i32)i, a->kind);
                k++;
            }
        }
        if (!k) gfx_str_role(mx, my, s->search_len ? "No packages match." : "Nothing here.", p.muted, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    }
    gfx_clear_clip();

    /* New package sheet */
    if (s->sheet) {
        s->nhits = 0;
        i32 bx = cr.x + sbw + 1, bw2 = cr.w - sbw - 1;
        gfx_rect_rounded_blend(bx, cr.y, bw2, cr.h, 0, p.dark ? CD_BLACK : theme_neutral(CD_VEIL_LIGHT), p.dark ? 90 : 40);
        i32 shw = bw2 - 60 < 440 ? bw2 - 60 : 440, shh = 196;
        i32 shx = bx + (bw2 - shw) / 2, shy = cr.y + (cr.h - shh) / 3;
        gfx_shadow_soft(shx, shy, shw, shh, 20);
        gfx_rect_rounded(shx, shy, shw, shh, TK_R(20), p.card);
        gfx_str_role(shx + 22, shy + 20, "New package", p.ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role_fit(shx + 22, shy + 20 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 2, shw - 44,
                         "Makes a .care template in /tmp to edit and install.", p.muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        rect_t f = rect_make(shx + 22, shy + 78, shw - 44, 44);
        gfx_rect_rounded(f.x, f.y, f.w, f.h, TK_R(12), p.field);
        gfx_rect_rounded_outline(f.x, f.y, f.w, f.h, TK_R(12), g_theme->care);
        i32 ty = gfx_role_label_y(f.y, 44, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        if (s->pname_len) gfx_str_role_fit(f.x + 12, ty, f.w - 24, s->pname, p.ink, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        else gfx_str_role(f.x + 12, ty, "package-name", p.muted, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        i32 by = shy + shh - 22 - 40;
        i32 okw = gfx_str_role_width("Create", FONT_ROLE_UI, 2, FONT_W_BOLD) + 32, cnw = gfx_str_role_width("Cancel", FONT_ROLE_UI, 2, FONT_W_BOLD) + 32;
        gfx_rect_rounded(shx + shw - 22 - okw, by, okw, 40, TK_R(12), g_theme->care);
        gfx_str_role(shx + shw - 22 - okw + 16, gfx_role_label_y(by, 40, FONT_ROLE_UI, 2, FONT_W_BOLD), "Create", g_theme->on_care, FONT_ROLE_UI, 2, FONT_W_BOLD);
        gfx_rect_rounded(shx + shw - 30 - okw - cnw, by, cnw, 40, TK_R(12), g_theme->card);
        gfx_str_role(shx + shw - 30 - okw - cnw + 16, gfx_role_label_y(by, 40, FONT_ROLE_UI, 2, FONT_W_BOLD), "Cancel", p.ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        hit(s, rect_make(shx + shw - 22 - okw, by, okw, 40), PA_SHEET_OK, 0);
        hit(s, rect_make(shx + shw - 30 - okw - cnw, by, cnw, 40), PA_SHEET_CANCEL, 0);
    }
}

static void make_template(pstate_t *s) {
    if (!s->pname_len) return;
    carepkg_run("create", s->pname);
    char msg[80]; kstrcpy(msg, "Template: /tmp/"); kstrcat(msg, s->pname); kstrcat(msg, ".care");
    notify_push("CareHub", msg, g_theme->success);
    s->sheet = false; s->pname_len = 0; s->pname[0] = '\0';
    store_scan(s);
}

void app_pkgmgr_key(window_t *w, char c){
    pstate_t *s = pst(w);
    if (!s) return;
    char *buf = s->sheet ? s->pname : s->search;
    u32 *len = s->sheet ? &s->pname_len : &s->search_len;
    u32 cap = s->sheet ? sizeof s->pname : sizeof s->search;
    if (!s->sheet && !s->search_focus) { if (c == 0x06) s->search_focus = true; return; }
    if (c == 0x1B) { if (s->sheet) s->sheet = false; else { *len = 0; buf[0] = '\0'; s->search_focus = false; } return; }
    if (c == '\n') { if (s->sheet) make_template(s); else s->search_focus = false; return; }
    if (c == '\b') { if (*len) buf[--*len] = '\0'; return; }
    bool ok = c >= 32 && c < 127 && (!s->sheet || c == '-' || c == '_' || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'));
    if (ok && *len + 1 < cap) { buf[(*len)++] = c; buf[*len] = '\0'; }
    (void)w;
}

void app_pkgmgr_click(window_t *w, i32 x, i32 y){
    pstate_t *s = pst(w);
    if (!s) return;
    for (u32 i = s->nhits; i-- > 0;) {
        const phit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act != PA_SEARCH) s->search_focus = false;
        if (h->act != PA_REMOVE) s->remove_armed = -1;
        switch (h->act) {
        case PA_VIEW:   s->view = (u32)h->arg; s->cat = -1; s->kind = CK_ANY; break;
        case PA_KIND:   s->view = V_KIND; s->kind = h->arg; s->cat = -1; break;
        case PA_APPLY: {
            char n[32], v[16], d[128], ct[32]; bool inst;
            if (carepkg_get_info((u32)h->arg, n, v, d, ct, &inst)) apply_theme_pkg(n);
            break;
        }
        case PA_CAT:    s->view = V_CATEGORY; s->cat = h->arg; break;
        case PA_SHOW_INSTALLED: s->view = V_INSTALLED; break;
        case PA_REPO_SYNC: {
            int rc = pkgrepo_sync();
            notify_push("CareHub", rc == 0 ? "Repository checked" : pkgrepo_last_error(), rc == 0 ? g_theme->success : g_theme->error);
            store_scan(s);
            if (rc == 0) { store_counts_t cc = counts(s); if (cc.updates) s->view = V_UPDATES; }
            break;
        }
        case PA_SEARCH: s->search_focus = true; break;
        case PA_GET:    do_install(w, s, (u32)h->arg, false); break;
        case PA_UPDATE: do_install(w, s, (u32)h->arg, true); break;
        case PA_UPDATE_ALL:
            for (u32 k = 0; k < s->navail; k++) if (s->avail[k].rel == PKG_UPDATE) do_install(w, s, k, true);
            break;
        case PA_REMOVE: {
            char n[32], v[16], d[128], ct[32]; bool inst;
            if (!carepkg_get_info((u32)h->arg, n, v, d, ct, &inst)) break;
            if (s->remove_armed == h->arg && timer_ms() - s->remove_ms < 3000) {
                int rc = carepkg_remove(n);
                notify_push("CareHub", rc == 0 ? "Removed" : "Couldn't remove that package", rc == 0 ? g_theme->success : g_theme->error);
                s->remove_armed = -1;
                store_scan(s);
            } else { s->remove_armed = h->arg; s->remove_ms = timer_ms(); }
            break;
        }
        case PA_NEWPKG: s->sheet = true; s->pname_len = 0; s->pname[0] = '\0'; break;
        case PA_SHEET_OK: make_template(s); break;
        case PA_SHEET_CANCEL: s->sheet = false; break;
        default: break;
        }
        return;
    }
    s->search_focus = false;
}
