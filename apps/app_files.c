/* CareOS v9 -- apps/app_files.c -- Files (CareOS Next)
 *
 * Title bar: "Files" and the place, or tabs once there are two (Ctrl+T,
 * Ctrl+W, Ctrl+Tab). Toolbar: back, forward, up, a breadcrumb (click a crumb
 * to jump there, click the empty part to type a path), search, grid / list,
 * + Folder (Empty Trash inside the Trash). Sidebar: Favorites (the standard
 * folders plus folders the user pinned, kept in ~/.places), Locations (Trash,
 * the disk) and Recent files. Body: tiles or a list with several selected
 * items, or search results (names, and the text of text files, below this
 * folder). A preview pane (Space) shows pictures, the first lines of text,
 * and the file's properties. Copies, moves and deletes run a little each
 * frame (apps/files_jobs.c) with a progress row and Stop. Right-click opens
 * a menu; every action has a key. Draw records every clickable rect per
 * window, and clicks look the point up there. */
#include "../gui/wallpics.h"
#include "apps_common.h"
#include "appdb.h"
#include "image.h"
#include "icon.h"
#include "ui.h"
#include "care_syntax.h"
#include "fpath.h"
#include "files_jobs.h"
#include "files_places.h"
#include "../kernel/ext2.h"
#include "../kernel/recovery.h"

/* fm_mode stored in w->tab */
#define FM_MODE_BROWSE   0
#define FM_MODE_RENAME   1
#define FM_MODE_NEWFILE  2
#define FM_MODE_NEWFOLD  3
#define FM_MODE_CONFIRM  4     /* delete for good? */

void app_terminal_run(window_t *w, const char *cmd);

/* -- Per-window state (w->app_state) ---------------------------------------- */
enum {
    FA_NONE = 0, FA_PLACE, FA_ITEM, FA_BACK, FA_FWD, FA_CRUMB, FA_SEARCH, FA_VIEW,
    FA_NEW, FA_MENU_FOLDER, FA_MENU_FILE, FA_OPEN, FA_RUN, FA_SHEET_OK, FA_SHEET_CANCEL, FA_UP, FA_TRASH,
    FA_TAB, FA_TAB_CLOSE, FA_TAB_NEW, FA_PATH, FA_JOB_STOP, FA_EMPTY_TRASH, FA_RESTORE, FA_RESULT,
    FA_SEARCH_STOP, FA_RECENT, FA_CTX, FA_PREVIEW_CLOSE, FA_UNDO
};
typedef struct { rect_t r; u8 act; i16 arg; } fhit_t;
#include "tokens.h"
#define FHITS 128
#define FHIST 8
#define FPATH 128
#define FTABS 6

typedef struct {
    char path[FS_PATH_MAX];
    char back[FHIST][FPATH]; u32 nback;
    char fwd[FHIST][FPATH];  u32 nfwd;
    u32  scroll;
} ftab_t;

/* Context menu entries */
enum {
    MA_OPEN = 1, MA_OPEN_WITH, MA_OPEN_TAB, MA_RUN, MA_CUT, MA_COPY, MA_PASTE, MA_PASTE_INTO, MA_RENAME,
    MA_PIN, MA_UNPIN, MA_TRASH, MA_DELETE, MA_PROPS, MA_NEW_FOLDER, MA_NEW_FILE, MA_SELECT_ALL,
    MA_VIEW, MA_PREVIEW, MA_EMPTY_TRASH, MA_RESTORE, MA_SHOW_IN_FOLDER, MA_UNDO, MA_WALL
};
typedef struct { u8 act; bool sep; ui_glyph_t g; const char *label; const char *key; } fmenu_item_t;
#define FMENU_MAX 16

typedef struct {
    fhit_t hits[FHITS]; u32 nhits;          /* client area, as last drawn */
    fhit_t tb[24];      u32 ntb;            /* title-bar toolbar */
    ftab_t *tabs; u32 ntab, ctab;
    fp_crumb_t crumb[10]; u32 ncrumb;
    char   place[24][FS_PATH_MAX]; u32 nplace;  /* sidebar targets, as last drawn */
    char   search[40]; u32 search_len; bool search_focus;
    bool   grid, menu_open;
    rect_t new_btn;
    u32    vis[FS_DIR_MAX]; u32 nvis;               /* children shown */
    i32    cols;                            /* grid columns, as last drawn */
    i32    mx, my;                          /* pointer, for hover states */
    image_t *img; char img_path[FS_PATH_MAX];
    rect_t up_btn, filter, seg, folder_btn;
    /* selection: a bit per child index; fm_sel is the anchor */
    u32    selm[FS_DIR_MAX / 32];
    u32    gen;                             /* files_gen() the selection belongs to */
    fs_node_t *gen_dir;
    bool   preview;
    /* typing a path into the bar */
    bool   path_edit; char path_buf[FS_PATH_MAX]; u32 path_len;
    bool   path_fresh;                      /* the whole path is selected: typing replaces it */
    /* context menu */
    bool   ctx; i32 ctx_x, ctx_y; u32 ctx_n; i32 ctx_hi;
    fmenu_item_t ctx_item[FMENU_MAX];
    char   ctx_path[FS_PATH_MAX];           /* sidebar or search result the menu is for */
    /* search below this folder */
    fsearch_t *srch; u32 rsel; u32 rscroll; u32 srch_gen;
    /* delete for good: what was selected when we asked */
    char  (*confirm)[FS_PATH_MAX]; u32 nconfirm;
    /* double-click, type-ahead, F-keys */
    u32    last_click_ms; i32 last_click_idx;
    char   ahead[24]; u32 ahead_len, ahead_ms;
    bool   f2_down, f5_down;
} fstate_t;

#define FM_NONE 0xFFFFFFFFu
#define TAB(s) (&(s)->tabs[(s)->ctab])

/* Picture thumbnails for the grid: 72x50, cropped to fill, made once per
 * file and kept (a couple per frame are decoded, so a folder of photos does
 * not stall the desktop). Shared by every Files window. */
#define TH_W 72
#define TH_H 50
#define TH_N 24
typedef struct { char path[FPATH]; u32 px[TH_W * TH_H]; bool ok, used; u32 tick; } fthumb_t;
static fthumb_t *s_th;
static u32 s_th_tick;
static fthumb_t *thumb_get(const char *path, u32 *budget, bool *pending) {
    if (!s_th) { s_th = (fthumb_t *)kmalloc(sizeof(fthumb_t) * TH_N); if (!s_th) return NULL; kmemset(s_th, 0, sizeof(fthumb_t) * TH_N); }
    for (u32 i = 0; i < TH_N; i++)
        if (s_th[i].used && !kstrcmp(s_th[i].path, path)) { s_th[i].tick = ++s_th_tick; return s_th[i].ok ? &s_th[i] : NULL; }
    if (!*budget) { *pending = true; return NULL; }
    (*budget)--;
    u32 v = 0;
    for (u32 i = 0; i < TH_N; i++) {
        if (!s_th[i].used) { v = i; break; }
        if (s_th[i].tick < s_th[v].tick) v = i;
    }
    fthumb_t *t = &s_th[v];
    kmemset(t, 0, sizeof *t);
    kstrncpy(t->path, path, FPATH - 1);
    t->used = true; t->tick = ++s_th_tick;
    image_t *im = image_load(path);
    if (im && im->width && im->height && im->pixels) {
        u32 sw = im->width, sh = im->height, cw = sw, ch = sw * TH_H / TH_W;
        if (ch > sh) { ch = sh; cw = sh * TH_W / TH_H; }
        if (!cw) cw = 1;
        if (!ch) ch = 1;
        u32 ox = (sw - cw) / 2, oy = (sh - ch) / 2;
        for (u32 y = 0; y < TH_H; y++) {
            u32 sy = oy + (y * 2 + 1) * ch / (TH_H * 2);
            for (u32 x = 0; x < TH_W; x++) {
                u32 sx = ox + (x * 2 + 1) * cw / (TH_W * 2);
                t->px[y * TH_W + x] = im->pixels[sy * sw + sx] | 0xFF000000u;
            }
        }
        t->ok = true;
    }
    if (im) image_free(im);
    return t->ok ? t : NULL;
}

static fstate_t *fst(window_t *w) {
    if (!w->app_state) {
        fstate_t *s = (fstate_t *)kmalloc(sizeof(fstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        s->tabs = (ftab_t *)kmalloc(sizeof(ftab_t) * FTABS);
        if (!s->tabs) { kfree(s); return NULL; }
        kmemset(s->tabs, 0, sizeof(ftab_t) * FTABS);
        s->ntab = 1;
        s->grid = true;
        s->preview = true;
        s->last_click_idx = -1;
        s->ctx_hi = -1;
        w->app_state = s;
    }
    return (fstate_t *)w->app_state;
}

void app_files_close(window_t *w) {
    fstate_t *s = (fstate_t *)w->app_state;
    if (!s) return;
    if (s->img) { image_free(s->img); s->img = NULL; }
    if (s->tabs) { kfree(s->tabs); s->tabs = NULL; }
    if (s->srch) { kfree(s->srch); s->srch = NULL; }
    if (s->confirm) { kfree(s->confirm); s->confirm = NULL; }
}

static void hit(fhit_t *list, u32 *n, u32 cap, rect_t r, u8 act, i16 arg) {
    if (*n < cap) { list[*n].r = r; list[*n].act = act; list[*n].arg = arg; (*n)++; }
}
#define CHIT(s, r, a, g) hit((s)->hits, &(s)->nhits, FHITS, (r), (a), (g))
#define THIT(s, r, a, g) hit((s)->tb, &(s)->ntb, 24, (r), (a), (g))

/* -- Palette ---------------------------------------------------------------- */
typedef struct { u32 body, side, pane, line, ink, ink2, muted, sel, field; bool dark; } fpal_t;
static fpal_t fpal(void) {
    fpal_t p;
    p.dark = g_theme->is_dark;
    p.body = g_theme->window_body;
    p.side = g_theme->pane;
    p.pane = g_theme->pane;
    p.line = g_theme->line;
    p.ink = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->tx3;
    p.sel = g_theme->ac_soft;
    p.field = g_theme->field;
    return p;
}
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static i32 sw_(const char *s, u32 slot, bool bold) { return gfx_str_role_width(s, FONT_ROLE_UI, slot, bold ? FONT_W_BOLD : FONT_W_REGULAR); }

/* -- File kinds --------------------------------------------------------------- */
typedef struct { const char *ext; const char *kind; u32 col, ink; bool text; } fkind_t;
static const fkind_t KINDS[] = {
    { ".cl",   "Care language script", CD_CARE, CD_CARE_INK, true  },
    { ".asm",  "Assembly source",      CD_KIND_ASM, CD_KIND_ASM_INK, true  },
    { ".s",    "Assembly source",      CD_KIND_ASM, CD_KIND_ASM_INK, true  },
    { ".md",   "Markdown text",        CD_KIND_NOTE, CD_KIND_NOTE_INK, true  },
    { ".c",    "C source",             CD_KIND_C, CD_KIND_C_INK, true  },
    { ".h",    "C header",             CD_KIND_C, CD_KIND_C_INK, true  },
    { ".txt",  "Text file",            CD_KIND_TEXT, CD_KIND_TEXT_INK, true  },
    { ".log",  "Log file",             CD_KIND_TEXT, CD_KIND_TEXT_INK, true  },
    { ".json", "JSON data",            CD_KIND_C, CD_KIND_C_INK, true  },
    { ".care", "CareOS package",       CD_KIND_PACKAGE, CD_KIND_PACKAGE_INK, false },
    { ".deb",  "App package",           CD_KIND_PACKAGE, CD_KIND_PACKAGE_INK, false },
    { ".iso",  "Disk image",           CD_KIND_PACKAGE, CD_KIND_PACKAGE_INK, false },
    { ".png",  "PNG image",            CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".bmp",  "Bitmap image",         CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".tga",  "TGA image",            CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".cri",  "CareOS image",         CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".qoi",  "QOI image",            CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".jpg",  "JPEG image",           CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".jpeg", "JPEG image",           CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
    { ".gif",  "GIF image",            CD_KIND_IMAGE, CD_KIND_IMAGE_INK, false },
};
static const fkind_t KIND_MAKE  = { "",  "Makefile", CD_KIND_MAKE, CD_KIND_MAKE_INK, true };
static const fkind_t KIND_OTHER = { "",  "File",     CD_KIND_OTHER, CD_KIND_OTHER_INK, false };

static const fkind_t *fm_kind(const char *name) {
    if (!kstrcmp(name, "Makefile") || !kstrcmp(name, "makefile")) return &KIND_MAKE;
    const char *dot = kstrrchr(name, '.');
    if (dot && dot != name)
        for (u32 i = 0; i < sizeof KINDS / sizeof KINDS[0]; i++)
            if (!kstrcmp(dot, KINDS[i].ext)) return &KINDS[i];
    return &KIND_OTHER;
}
static bool fm_is_image(const fkind_t *k) { return k->col == CD_KIND_IMAGE; }

/* Plain text by content: no NULs or stray control bytes in the first 512. */
static bool fm_looks_text(const fs_node_t *n) {
    char b[512];
    u32 m = vfs_peek(n, b, sizeof b);
    for (u32 i = 0; i < m; i++) {
        u8 c = (u8)b[i];
        if (c == 0 || (c < 32 && c != '\n' && c != '\r' && c != '\t')) return false;
    }
    return true;
}
static bool fm_is_text(const fs_node_t *n) {
    if (n->type == FS_DIR) return false;
    const fkind_t *k = fm_kind(n->name);
    return k->text || (k == &KIND_OTHER && fm_looks_text(n));
}

typedef struct { const char *label; const char *sub; ui_glyph_t g; } fav_t;
static const fav_t FAVS[] = {
    { "Home",      "",          UI_GLYPH_HOME },
    { "Desktop",   "Desktop",   UI_GLYPH_LAYERS },
    { "Documents", "Documents", UI_GLYPH_DOC },
    { "Projects",  "Projects",  UI_GLYPH_CODE },
    { "Pictures",  "Pictures",  UI_GLYPH_IMAGE },
    { "Downloads", "Downloads", UI_GLYPH_DOWNLOAD },
};

static bool fm_ext_in(const char *name, const char *const *list) {
    const char *dot = kstrrchr(name, '.');
    if (!dot) return false;
    for (; *list; list++) {
        const char *a = dot + 1, *b = *list;
        while (*a && *b && ((*a >= 'A' && *a <= 'Z') ? *a + 32 : *a) == *b) { a++; b++; }
        if (!*a && !*b) return true;
    }
    return false;
}
static ui_glyph_t fm_glyph_name(const char *name, bool dir, bool text) {
    static const char *const IMG[] = { "png", "bmp", "tga", "qoi", "jpg", "jpeg", "gif", "webp", "svg", NULL };
    static const char *const CODE[] = { "cl", "care", "c", "h", "js", "py", "sh", "json", "html", "css", "asm", "mk", NULL };
    if (dir) return UI_GLYPH_FOLDER;
    if (fm_ext_in(name, IMG)) return UI_GLYPH_IMAGE;
    if (fm_ext_in(name, CODE)) return UI_GLYPH_CODE;
    return text ? UI_GLYPH_DOC : UI_GLYPH_FILE;
}
static ui_glyph_t fm_glyph(const fs_node_t *n) { return fm_glyph_name(n->name, n->type == FS_DIR, fm_kind(n->name)->text); }

/* A file or folder as the canvas draws it (".fico"): a plate holding one
 * stroke glyph. Folders take the accent tint; notes, code and pictures their
 * kind colour at 16 %; other files stay neutral. */
static void fm_kind_cols_name(const char *name, bool dir, u32 *bg, u32 *fg) {
    static const char *const NOTE[] = { "md", "txt", NULL };
    static const char *const IMG[]  = { "png", "bmp", "tga", "qoi", "jpg", "jpeg", "gif", "webp", "svg", "cri", NULL };
    static const char *const CODE[] = { "cl", "care", "c", "h", "js", "py", "sh", "json", "html", "css", "asm", "s", "mk", NULL };
    bool dk = g_theme->is_dark;
    u32 body = g_theme->window_body, c;
    if (dir) { *bg = g_theme->ac_soft; *fg = g_theme->ac_tx; return; }
    if (fm_ext_in(name, NOTE)) c = CD_PAPER_NOTE;
    else if (fm_ext_in(name, IMG)) c = dk ? CD_SYN_BUILTIN_D : CD_SYN_BUILTIN_L;     /* --cf */
    else if (fm_ext_in(name, CODE)) c = dk ? CD_SYN_KEYWORD_D : CD_SYN_KEYWORD_L;    /* --ck */
    else { *bg = g_theme->card; *fg = g_theme->ink2; return; }
    *bg = ui_mix(body, c, 41);
    *fg = c;
}
static void fm_plate_name(i32 x, i32 y, i32 w, i32 h, i32 r, i32 g, const char *name, bool dir, bool text) {
    u32 bg, fg; fm_kind_cols_name(name, dir, &bg, &fg);
    gfx_rect_rounded(x, y, w, h, r, bg);
    ui_glyph(fm_glyph_name(name, dir, text), x + (w - g) / 2, y + (h - g) / 2, g, fg);
}
static void fm_plate(i32 x, i32 y, i32 w, i32 h, i32 r, i32 g, const fs_node_t *n) {
    fm_plate_name(x, y, w, h, r, g, n->name, n->type == FS_DIR, fm_kind(n->name)->text);
}

/* "~/x" inside the home folder, else the absolute path. */
static void fm_pretty(const char *p, char *out, u32 max) {
    char home[64]; app_home_path(home);
    u32 hl = (u32)kstrlen(home);
    char t[FS_PATH_MAX + 2];
    if (!kstrncmp(p, home, hl) && (p[hl] == '\0' || p[hl] == '/')) { t[0] = '~'; kstrncpy(t + 1, p + hl, FS_PATH_MAX - 1); t[FS_PATH_MAX] = '\0'; }
    else { kstrncpy(t, p[0] ? p : "/", FS_PATH_MAX - 1); t[FS_PATH_MAX - 1] = '\0'; }
    kstrncpy(out, t, max - 1); out[max - 1] = '\0';
}
static void fm_pretty_path(const fs_node_t *n, char *out) {
    char p[FS_PATH_MAX]; vfs_get_path((fs_node_t *)n, p, sizeof p);
    fm_pretty(p, out, FS_PATH_MAX);
}
static void node_path(fs_node_t *n, char *out) { vfs_get_path(n, out, FS_PATH_MAX); if (!out[0]) kstrcpy(out, "/"); }
static bool in_trash_dir(window_t *w) { return w->fm_dir && !kstrcmp(w->fm_dir->name, ".Trash"); }

/* -- Selection ----------------------------------------------------------------- */
static void sel_none(fstate_t *s) { kmemset(s->selm, 0, sizeof s->selm); }
static void sel_add(fstate_t *s, u32 i) { if (i < FS_DIR_MAX) s->selm[i / 32] |= 1u << (i % 32); }
static void sel_clear(window_t *w, fstate_t *s) { sel_none(s); w->fm_sel = FM_NONE; }
static void sel_only(window_t *w, fstate_t *s, u32 idx) { sel_none(s); sel_add(s, idx); w->fm_sel = idx; }
static bool is_sel(window_t *w, fstate_t *s, u32 idx) { return idx < FS_DIR_MAX && ((s->selm[idx / 32] >> (idx % 32)) & 1u) && w->fm_dir && idx < w->fm_dir->child_count; }
static u32 sel_count(window_t *w, fstate_t *s) {
    u32 n = 0;
    for (u32 i = 0; w->fm_dir && i < w->fm_dir->child_count; i++) if (is_sel(w, s, i)) n++;
    return n;
}
static u32 sel_nodes(window_t *w, fstate_t *s, fs_node_t **out, u32 max) {
    u32 n = 0;
    for (u32 k = 0; k < s->nvis && n < max; k++) if (is_sel(w, s, s->vis[k])) out[n++] = w->fm_dir->children[s->vis[k]];
    if (!n && w->fm_dir && w->fm_sel < w->fm_dir->child_count) out[n++] = w->fm_dir->children[w->fm_sel];
    return n;
}
static void sel_range(window_t *w, fstate_t *s, u32 to) {
    i32 a = -1, b = -1;
    for (u32 k = 0; k < s->nvis; k++) { if (s->vis[k] == w->fm_sel) a = (i32)k; if (s->vis[k] == to) b = (i32)k; }
    if (a < 0) { sel_only(w, s, to); return; }
    if (b < 0) return;
    if (a > b) { i32 t = a; a = b; b = t; }
    sel_none(s);
    for (i32 k = a; k <= b; k++) sel_add(s, s->vis[k]);
}
static void sel_all(window_t *w, fstate_t *s) {
    sel_none(s);
    for (u32 k = 0; k < s->nvis; k++) sel_add(s, s->vis[k]);
    if (s->nvis && w->fm_sel == FM_NONE) w->fm_sel = s->vis[0];
}

/* -- Navigation and tabs ------------------------------------------------------- */
static void search_stop(fstate_t *s) {
    s->search[0] = '\0'; s->search_len = 0; s->search_focus = false;
    if (s->srch) s->srch->running = false;
    s->rsel = 0; s->rscroll = 0;
}

static void push_hist(char (*stack)[FPATH], u32 *n, const char *p) {
    if (*n == FHIST) { for (u32 i = 1; i < FHIST; i++) kstrcpy(stack[i - 1], stack[i]); (*n)--; }
    kstrncpy(stack[*n], p, FPATH - 1); stack[*n][FPATH - 1] = '\0';
    (*n)++;
}

static void fm_go(window_t *w, fs_node_t *d, bool record) {
    fstate_t *s = fst(w);
    if (!d || d->type != FS_DIR) return;
    char p[FS_PATH_MAX]; node_path(d, p);
    fs_node_t *r = vfs_resolve_path(p); if (r) d = r;               /* loads ext2 children */
    if (d == w->fm_dir) { if (s) search_stop(s); return; }
    if (s && record && w->fm_dir) {
        char cur[FS_PATH_MAX]; node_path(w->fm_dir, cur);
        push_hist(TAB(s)->back, &TAB(s)->nback, cur);
        TAB(s)->nfwd = 0;
    }
    w->fm_dir = d; w->fm_sel = FM_NONE; w->scroll = 0;
    if (s) {
        sel_none(s);
        search_stop(s);
        s->path_edit = false;
        kstrncpy(TAB(s)->path, p, FS_PATH_MAX - 1);
    }
}

/* A Linux program changed what dir holds; leaves: the file or folder about to go. */
void files_outside(fs_node_t *dir, fs_node_t *leaves) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->app != APP_FILES || !w->fm_dir) continue;
        if (leaves && w->fm_dir == leaves) fm_go(w, dir, false);
        else if (w->fm_dir != dir) continue;
        if (leaves) { fstate_t *s = fst(w); if (s) sel_none(s); w->fm_sel = FM_NONE; }      /* the places after it change */
        wm_touch(w);
    }
}

static void fm_back(window_t *w, bool forward) {
    fstate_t *s = fst(w);
    if (!s) return;
    ftab_t *t = TAB(s);
    u32 *n = forward ? &t->nfwd : &t->nback;
    if (*n == 0) return;
    char target[FPATH]; kstrcpy(target, (forward ? t->fwd : t->back)[*n - 1]);
    (*n)--;
    fs_node_t *d = vfs_resolve_path(target);
    if (!d || d->type != FS_DIR) { notify_push("Files", "That folder is no longer there", g_theme->warning); return; }
    char cur[FS_PATH_MAX]; node_path(w->fm_dir, cur);
    if (forward) push_hist(t->back, &t->nback, cur); else push_hist(t->fwd, &t->nfwd, cur);
    fm_go(w, d, false);
}

static void fm_up(window_t *w) { if (w->fm_dir && w->fm_dir->parent) fm_go(w, w->fm_dir->parent, true); }

static void tab_save(window_t *w, fstate_t *s) {
    if (w->fm_dir) node_path(w->fm_dir, TAB(s)->path);
    TAB(s)->scroll = w->scroll;
}
static void tab_show(window_t *w, fstate_t *s, u32 i) {
    if (i >= s->ntab) return;
    tab_save(w, s);
    s->ctab = i;
    fs_node_t *d = vfs_resolve_path(TAB(s)->path);
    if (!d || d->type != FS_DIR) { char home[64]; app_home_path(home); d = vfs_resolve_path(home); }
    if (!d) d = vfs_root();
    w->fm_dir = d; w->scroll = TAB(s)->scroll;
    sel_clear(w, s);
    search_stop(s);
    s->path_edit = false;
}
static void tab_new(window_t *w, fstate_t *s, fs_node_t *at) {
    if (s->ntab >= FTABS) { notify_push("Files", "Six tabs is the most a window can have", g_theme->muted); return; }
    tab_save(w, s);
    ftab_t *t = &s->tabs[s->ntab];
    kmemset(t, 0, sizeof *t);
    node_path(at ? at : w->fm_dir, t->path);
    s->ntab++;
    tab_show(w, s, s->ntab - 1);
}
static void tab_close(window_t *w, fstate_t *s, u32 i) {
    if (i >= s->ntab) return;
    if (s->ntab == 1) { wm_close(w); return; }
    tab_save(w, s);
    for (u32 k = i + 1; k < s->ntab; k++) s->tabs[k - 1] = s->tabs[k];
    s->ntab--;
    u32 next = s->ctab;
    if (i < s->ctab || next >= s->ntab) next = next ? next - 1 : 0;
    s->ctab = next;
    /* tab_show saves the current tab first: point it at the one we keep. */
    fs_node_t *d = vfs_resolve_path(TAB(s)->path);
    if (!d || d->type != FS_DIR) d = vfs_root();
    w->fm_dir = d; w->scroll = TAB(s)->scroll;
    sel_clear(w, s); search_stop(s);
}

/* -- Opening ---------------------------------------------------------------------- */
static void fm_open_file(fs_node_t *ch) {
    if (!appdb_find("carestudio")) {                        /* the editor is a store package now */
        notify_push("CareStudio", "Install it from Packages to edit code files.", COL_ACCENT);
        wm_open(APP_PKGMGR, "CareHub", 60, 40, (i32)SCREEN_W * 60 / 100, (i32)SCREEN_H * 70 / 100);
        return;
    }
    window_t *ew = wm_open(APP_EDITOR, "CareStudio", 60, 40, (i32)SCREEN_W * 65 / 100, (i32)SCREEN_H * 70 / 100);
    if (!ew) return;
    vfs_get_path(ch, ew->editor_path, FS_PATH_MAX);
    win_clear(ew);
    if (ch->size > 0) win_append(ew, vfs_file_str(ch));
    ew->editor_modified = false;
}

static void fm_open_node(window_t *w, fs_node_t *ch) {
    if (!ch) return;
    if (ch->type == FS_DIR) { fm_go(w, ch, true); return; }
    char tp[FS_PATH_MAX]; vfs_get_path(ch, tp, FS_PATH_MAX);
    timeline_note(TL_FILE, "Files", tp);
    const char *dot = kstrrchr(ch->name, '.');
    if (dot && !kstrcmp(dot, ".ctheme")) { app_themestudio_open_pkg(tp); return; }
    if (fassoc_open(tp)) return;                             /* the user's default app per type */
    const fkind_t *k = fm_kind(ch->name);
    if (fm_is_image(k)) { app_photos_open(tp); shell_recent_note(tp); }
    else if (k->text || fm_looks_text(ch)) { fm_open_file(ch); shell_recent_note(tp); }
    else notify_push("Files", "No app opens this kind of file yet", g_theme->warning);
}
static void fm_open(window_t *w, u32 idx) {
    if (!w->fm_dir || idx >= w->fm_dir->child_count) return;
    fm_open_node(w, w->fm_dir->children[idx]);
}

static void fm_run_node(fs_node_t *n) {
    char path[FS_PATH_MAX], cmd[FS_PATH_MAX + 8];
    vfs_get_path(n, path, sizeof path);
    if (!fassoc_line(cmd, sizeof cmd, "care \"", path)) return;
    window_t *tw = wm_open(APP_TERMINAL, "Terminal", 120, 80, (i32)SCREEN_W * 55 / 100, (i32)SCREEN_H * 60 / 100);
    if (tw) app_terminal_run(tw, cmd);
}

/* -- Sheets: rename, new, delete for good --------------------------------------- */
static void fm_begin_input(window_t *w, u32 mode) {
    fstate_t *s = fst(w);
    if (s) { s->ctx = false; s->search_focus = false; s->path_edit = false; }
    w->tab = mode;
    w->input_buf[0] = '\0'; w->input_len = 0;
    if (mode == FM_MODE_RENAME && w->fm_dir && w->fm_sel < w->fm_dir->child_count) {
        kstrncpy(w->input_buf, w->fm_dir->children[w->fm_sel]->name, 63);
        w->input_buf[63] = '\0';
        w->input_len = (u32)kstrlen(w->input_buf);
    }
}

static bool name_ok(const char *nm) {
    if (!nm[0] || !kstrcmp(nm, ".") || !kstrcmp(nm, "..")) return false;
    for (const char *p = nm; *p; p++) if (*p == '/') return false;
    return true;
}

static void fm_commit_input(window_t *w) {
    fstate_t *s = fst(w);
    if (w->tab == FM_MODE_CONFIRM) {
        if (s && s->confirm) {
            static fs_node_t *src[FO_MAXSRC]; u32 n = 0;
            for (u32 i = 0; i < s->nconfirm; i++) { fs_node_t *x = vfs_resolve_path(s->confirm[i]); if (x) src[n++] = x; }
            if (n) fjob_start(FO_DELETE, src, n, NULL);
            sel_clear(w, s);
        }
    } else if (w->input_len > 0 && w->fm_dir) {
        if (!name_ok(w->input_buf)) { notify_push("Files", "A name can't contain / or be . or ..", g_theme->warning); return; }
        if (w->tab == FM_MODE_RENAME && w->fm_sel < w->fm_dir->child_count) {
            fs_node_t *n = w->fm_dir->children[w->fm_sel];
            fs_node_t *other = vfs_find(w->fm_dir, w->input_buf);
            if (other && other != n) { notify_push("Files", "Something here already has that name", g_theme->warning); return; }
            if (vfs_rename(n, w->input_buf) != 0) notify_push("Files", "Couldn't rename that", g_theme->error);
        } else if (w->tab == FM_MODE_NEWFILE || w->tab == FM_MODE_NEWFOLD) {
            if (vfs_find(w->fm_dir, w->input_buf)) { notify_push("Files", "Something here already has that name", g_theme->warning); return; }
            fs_node_t *nn = w->tab == FM_MODE_NEWFILE ? vfs_mkfile(w->fm_dir, w->input_buf) : vfs_mkdir(w->fm_dir, w->input_buf);
            if (!nn) notify_push("Files", w->tab == FM_MODE_NEWFILE ? "Couldn't create the file here" : "Couldn't create the folder here", g_theme->error);
            else if (s) {
                for (u32 i = 0; i < w->fm_dir->child_count; i++) if (w->fm_dir->children[i] == nn) { sel_only(w, s, i); break; }
                s->gen = files_gen(); s->gen_dir = w->fm_dir;
            }
        }
    }
    w->tab = FM_MODE_BROWSE;
    w->input_buf[0] = '\0'; w->input_len = 0;
}

/* Delete: to the Trash, or (inside the Trash, or with Shift) for good after asking. */
static void fm_delete(window_t *w, fstate_t *s, bool permanent) {
    static fs_node_t *src[FO_MAXSRC];
    u32 n = sel_nodes(w, s, src, FO_MAXSRC);
    if (!n) return;
    bool trashed_already = trash_is_inside(src[0]);
    if (!permanent && !trashed_already) {
        u32 ok = ftrash_put(src, n);
        if (ok) sel_clear(w, s);
        s->gen = files_gen(); s->gen_dir = w->fm_dir;
        return;
    }
    if (s->confirm) kfree(s->confirm);
    s->nconfirm = 0;
    s->confirm = (char (*)[FS_PATH_MAX])kmalloc(n * FS_PATH_MAX);
    if (!s->confirm) return;
    s->nconfirm = n;
    for (u32 i = 0; i < n; i++) node_path(src[i], s->confirm[i]);
    fm_begin_input(w, FM_MODE_CONFIRM);
}

static void fm_copy_sel(window_t *w, fstate_t *s, bool cut) {
    static fs_node_t *src[FO_MAXSRC];
    u32 n = sel_nodes(w, s, src, FO_MAXSRC);
    if (!n) return;
    fclip_set(src, n, cut);
    char b[48];
    if (n == 1) kstrncpy(b, src[0]->name, sizeof b - 1), b[sizeof b - 1] = '\0'; else ksprintf(b, "%u items", n);
    notify_push(cut ? "Cut" : "Copied", b, COL_ACCENT);
}

static void fm_paste(window_t *w, fs_node_t *into) {
    if (clip_kind() == CLIP_FILE) { fclip_paste(into ? into : w->fm_dir); return; }
    if (clip_kind() == CLIP_TEXT) {                        /* text becomes a new file */
        u32 pl = 0; const char *pt = clip_text(&pl);
        fs_node_t *d = into ? into : w->fm_dir;
        char nm[40]; kstrcpy(nm, "Clipping.txt");
        for (u32 n = 2; vfs_find(d, nm) && n < 99; n++) ksprintf(nm, "Clipping (%u).txt", n);
        fs_node_t *nf = vfs_mkfile(d, nm);
        if (nf && pt && vfs_write(nf, pt, pl) >= 0) { notify_push("Files", "Pasted text as a new file", g_theme->success); files_touch(); }
        else notify_push("Files", "Paste failed", g_theme->error);
    }
}

/* -- Init ----------------------------------------------------------------------- */
void app_files_init(window_t *w) {
    char home[64]; app_home_path(home);
    w->fm_dir = vfs_resolve_path(home);
    if (!w->fm_dir) w->fm_dir = vfs_root();
    w->fm_sel  = FM_NONE;
    w->tab     = FM_MODE_BROWSE;
    w->input_buf[0] = '\0';
    w->input_len = 0;
    fstate_t *s = fst(w);
    if (s) node_path(w->fm_dir, TAB(s)->path);
}

/* -- Title bar: "Files" and the place, or the tabs ------------------------------ */
static void place_name_of(const char *path, const char *leaf, char *out) {
    char home[64]; app_home_path(home);
    if (!path[0] || !kstrcmp(path, "/")) kstrcpy(out, "CareOS disk");
    else if (!kstrcmp(path, home)) kstrcpy(out, "Home");
    else if (!kstrcmp(leaf, ".Trash")) kstrcpy(out, "Trash");
    else { kstrncpy(out, leaf, 63); out[63] = '\0'; }
}
static void tab_title(window_t *w, fstate_t *s, u32 i, char *out) {
    char p[FS_PATH_MAX];
    if (i == s->ctab && w->fm_dir) node_path(w->fm_dir, p); else kstrcpy(p, s->tabs[i].path);
    const char *leaf = kstrrchr(p, '/'); leaf = leaf ? leaf + 1 : p;
    place_name_of(p, leaf, out);
}

bool app_files_toolbar(window_t *w, rect_t bar) {
    fstate_t *s = fst(w);
    if (!s) return false;
    s->ntb = 0;
    i32 mx, my; wm_pointer(&mx, &my);
    if (s->ntab <= 1) {
        u32 tc = w->focused ? g_theme->ink : g_theme->tx3;
        gfx_str_role_fit(bar.x, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 1, FONT_W_BOLD), bar.w, "Files", tc, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 tw = sw_("Files", 1, true);
        char sub[64]; tab_title(w, s, 0, sub);
        i32 plus_x = bar.x + bar.w - TK_IB;
        if (tw + 9 + 20 < plus_x - 8 - bar.x)
            gfx_str_role_fit(bar.x + tw + 9, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), plus_x - 8 - bar.x - tw - 9, sub,
                             g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        rect_t pr = rect_make(plus_x, bar.y + (bar.h - TK_IB) / 2, TK_IB, TK_IB);
        if (rect_contains(pr, mx, my)) gfx_rect_rounded(pr.x, pr.y, pr.w, pr.h, TK_R_CONTROL, g_theme->hover);
        ui_glyph(UI_GLYPH_PLUS, pr.x + 8, pr.y + 8, 14, g_theme->ink2);
        THIT(s, pr, FA_TAB_NEW, 0);
        return true;
    }
    i32 plus = s->ntab < FTABS ? 40 : 0;
    i32 tw = (bar.w - plus) / (i32)s->ntab - 4;
    if (tw > 200) tw = 200;
    if (tw < 70) tw = 70;
    i32 x = bar.x, ty = bar.y + 8, th = bar.h - 12;
    for (u32 i = 0; i < s->ntab && x + tw <= bar.x + bar.w - plus; i++) {
        bool on = i == s->ctab;
        rect_t r = rect_make(x, ty, tw, th);
        if (on) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->window_body);
        else if (rect_contains(r, mx, my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->hover);
        char t[64]; tab_title(w, s, i, t);
        ui_glyph(UI_GLYPH_FOLDER, x + 10, ty + (th - 14) / 2, 14, on ? g_theme->ac : g_theme->tx3);
        gfx_str_role_fit(x + 30, gfx_role_label_y(ty, th, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR), tw - 30 - 28, t,
                         on ? g_theme->ink : g_theme->ink2, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
        rect_t xr = rect_make(x + tw - 26, ty + (th - 20) / 2, 20, 20);
        if (rect_contains(xr, mx, my)) gfx_rect_rounded(xr.x, xr.y, xr.w, xr.h, TK_R_TINY, g_theme->hover2);
        ui_glyph(UI_GLYPH_CLOSE, xr.x + 4, xr.y + 4, 12, g_theme->tx3);
        THIT(s, xr, FA_TAB_CLOSE, (i16)i);
        THIT(s, r, FA_TAB, (i16)i);
        x += tw + 4;
    }
    if (plus) {
        rect_t pr = rect_make(x + 2, bar.y + (bar.h - TK_IB) / 2, TK_IB, TK_IB);
        if (rect_contains(pr, mx, my)) gfx_rect_rounded(pr.x, pr.y, pr.w, pr.h, TK_R_CONTROL, g_theme->hover);
        ui_glyph(UI_GLYPH_PLUS, pr.x + 8, pr.y + 8, 14, g_theme->ink2);
        THIT(s, pr, FA_TAB_NEW, 0);
    }
    return true;
}

bool app_files_toolbar_click(window_t *w, i32 x, i32 y) {
    fstate_t *s = fst(w);
    if (!s) return false;
    s->ctx = false;
    for (u32 i = 0; i < s->ntb; i++) {
        const fhit_t *h = &s->tb[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (w->tab != FM_MODE_BROWSE) return true;          /* a sheet is open */
        switch (h->act) {
        case FA_TAB:       tab_show(w, s, (u32)h->arg); break;
        case FA_TAB_CLOSE: tab_close(w, s, (u32)h->arg); break;
        case FA_TAB_NEW:   tab_new(w, s, NULL); break;
        default: break;
        }
        return true;
    }
    return false;
}

/* -- Main toolbar (44 px): back, forward, up, breadcrumb, search, view, + Folder */
static void icon_btn(fstate_t *s, rect_t b, ui_glyph_t g, bool ok, u8 act) {
    fpal_t p = fpal();
    if (ok && rect_contains(b, s->mx, s->my)) gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R_CONTROL, g_theme->hover);
    ui_glyph(g, b.x + (b.w - 16) / 2, b.y + (b.h - 16) / 2, 16, ok ? p.ink2 : p.muted);
    if (ok) CHIT(s, b, act, 0);
}

static void fm_tbar(window_t *w, fstate_t *s, const fpal_t *p, i32 bx, i32 by, i32 bw) {
    i32 h = TK_BTN_SM_H, y = by + (TK_TBAR_H - h) / 2;
    i32 x = bx + 8;
    gfx_hline(bx, by + TK_TBAR_H - 1, bw, p->line);
    i32 iy = by + (TK_TBAR_H - TK_IB) / 2;
    icon_btn(s, rect_make(x, iy, TK_IB, TK_IB), UI_GLYPH_CHEVRON_L, TAB(s)->nback > 0, FA_BACK); x += TK_IB;
    icon_btn(s, rect_make(x, iy, TK_IB, TK_IB), UI_GLYPH_CHEVRON_R, TAB(s)->nfwd > 0, FA_FWD); x += TK_IB;
    icon_btn(s, rect_make(x, iy, TK_IB, TK_IB), UI_GLYPH_CHEVRON_U, w->fm_dir && w->fm_dir->parent, FA_UP); x += TK_IB + 4;

    /* right side, right to left: + Folder (or Empty Trash), grid / list, Search */
    i32 rx = bx + bw - 10;
    bool trash = in_trash_dir(w);
    const char *bl = trash ? "Empty Trash" : "Folder";
    i32 nw = (trash ? 12 : 10 + 14 + 8) + sw_(bl, 1, true) + 12;
    rx -= nw;
    {
        rect_t r = rect_make(rx, y, nw, h);
        bool can = !trash || (w->fm_dir->child_count > (vfs_find(w->fm_dir, ".trashinfo") ? 1u : 0u));
        u32 nbg = can && rect_contains(r, s->mx, s->my) ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, nbg);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hair(nbg));
        if (!trash) ui_glyph(UI_GLYPH_PLUS, rx + 10, y + (h - 14) / 2, 14, p->ink);
        gfx_str_role(rx + (trash ? 12 : 32), gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_BOLD), bl, can ? p->ink : p->muted, FONT_ROLE_UI, 1, FONT_W_BOLD);
        s->new_btn = r;
        if (can) CHIT(s, r, trash ? FA_EMPTY_TRASH : FA_MENU_FOLDER, 0);
    }
    i32 segw = 3 + 34 + 2 + 34 + 3;
    rx -= 6 + segw;
    gfx_rect_rounded(rx, y, segw, h, TK_R_BUTTON, g_theme->card);
    for (i32 i = 0; i < 2; i++) {
        bool on = (i == 0) == s->grid;
        i32 sbx = rx + 3 + i * 36;
        if (on) {
            gfx_rect_rounded(sbx, y + 3, 34, h - 6, TK_R(7), g_theme->surface);
            gfx_rect_rounded_outline(sbx, y + 3, 34, h - 6, TK_R(7), tk_hair(g_theme->surface));
        }
        ui_glyph(i == 0 ? UI_GLYPH_TILE : UI_GLYPH_LIST, sbx + 10, y + (h - 14) / 2, 14, on ? p->ink : p->ink2);
        CHIT(s, rect_make(sbx, y, 34, h), FA_VIEW, (i16)i);
    }
    /* Search field: names here and below, and the text inside text files. */
    i32 fw = 180;
    if (rx - 6 - fw < x + 140) fw = rx - 6 - (x + 140);
    if (fw >= 90) {
        rx -= 6 + fw;
        rect_t r = rect_make(rx, y, fw, h);
        ui_field_frame(r, TK_R_CONTROL, s->search_focus);
        ui_glyph(UI_GLYPH_SEARCH, r.x + 9, y + (h - 14) / 2, 14, p->muted);
        i32 ty = gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 tx = r.x + 9 + 14 + 7, tw = r.w - (tx - r.x) - (s->search_len ? 26 : 10);
        if (s->search_len) gfx_str_role_fit(tx, ty, tw, s->search, p->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        else gfx_str_role_fit(tx, ty, tw, "Search", p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (s->search_focus && ((timer_ms() / 500) & 1) == 0) {
            i32 cx = tx + (s->search_len ? sw_(s->search, 1, false) : 0);
            if (cx < r.x + r.w - 8) gfx_rect(cx, ty + 1, 2, lh(1) - 2, g_theme->ac);
        }
        CHIT(s, r, FA_SEARCH, 0);
        if (s->search_len) {
            rect_t xr = rect_make(r.x + r.w - 24, y + (h - 18) / 2, 18, 18);
            ui_glyph(UI_GLYPH_CLOSE, xr.x + 3, xr.y + 3, 12, rect_contains(xr, s->mx, s->my) ? p->ink : p->muted);
            CHIT(s, xr, FA_SEARCH_STOP, 0);
        }
        s->filter = r;
    }
    /* Breadcrumb, or the path being typed. */
    i32 limit = rx - 8;
    rect_t area = rect_make(x, y, limit - x, h);
    if (area.w < 40) return;
    if (s->path_edit) {
        ui_field_frame(area, TK_R_CONTROL, true);
        i32 ty = gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 avail = area.w - 20;
        const char *shown = s->path_buf;
        while (*shown && sw_(shown, 1, false) > avail) shown++;      /* keep the end in view */
        if (s->path_fresh && *shown) gfx_rect_rounded(area.x + 8, ty - 1, sw_(shown, 1, false) + 4, lh(1) + 2, 3, g_theme->ac_soft);
        gfx_str_role(area.x + 10, ty, shown, p->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (((timer_ms() / 500) & 1) == 0) gfx_rect(area.x + 10 + sw_(shown, 1, false), ty + 1, 2, lh(1) - 2, g_theme->ac);
        CHIT(s, area, FA_PATH, 0);
        return;
    }
    CHIT(s, area, FA_PATH, 0);                     /* empty space: type a path (crumbs below win) */
    char path[FS_PATH_MAX], home[64];
    node_path(w->fm_dir, path);
    app_home_path(home);
    s->ncrumb = fp_crumbs(path, home, s->crumb, 10);
    i32 slw = sw_("/", 1, false);
    u32 first = 0;
    for (;;) {
        i32 tw = 0;
        for (u32 i = first; i < s->ncrumb; i++) {
            const char *nm = (i == 0 && in_trash_dir(w) && s->ncrumb == 1) ? "Trash" : s->crumb[i].label;
            tw += (i ? 6 + slw + 6 : 0) + sw_(nm, 1, true) + 14;
        }
        if (first > 0) tw += 24;
        if (x + tw <= limit || first + 1 >= s->ncrumb) break;
        first++;
    }
    i32 ty = gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (first > 0) { gfx_str_role(x + 6, ty, "...", p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR); x += 24; }
    for (u32 i = first; i < s->ncrumb && x < limit; i++) {
        bool last = i + 1 == s->ncrumb;
        const char *nm = !kstrcmp(s->crumb[i].label, ".Trash") ? "Trash" : s->crumb[i].label;
        if (i) {
            gfx_str_role(x + 6, ty, "/", p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            x += 6 + slw + 6;
        }
        i32 cw = sw_(nm, 1, true) + 14;
        if (x + cw > limit) cw = limit - x;
        if (cw < 20) break;
        rect_t c = rect_make(x, y, cw, h);
        if (!last && rect_contains(c, s->mx, s->my)) gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R(7), g_theme->hover);
        gfx_str_role_fit(x + 7, gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_BOLD), cw - 14, nm, last ? p->ink : p->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (!last) CHIT(s, c, FA_CRUMB, (i16)i);
        x += cw;
    }
}

/* -- Sidebar: Favorites, Locations, Recent ---------------------------------------- */
/* What the folder shows: dot-files (the shell's own) are hidden. */
static u32 shown_count(const fs_node_t *d) {
    u32 n = 0;
    for (u32 i = 0; i < d->child_count; i++) if (d->children[i]->name[0] != '.') n++;
    return n;
}
static void side_count(rect_t r, u32 n) {
    if (!n) return;
    char cnt[12]; kutoa(n, cnt, 10);
    gfx_str_role(r.x + r.w - 10 - sw_(cnt, 0, false), gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), cnt, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

static void fm_sidebar(window_t *w, fstate_t *s, const fpal_t *p, rect_t cr, i32 sbw) {
    gfx_rect(cr.x, cr.y, sbw, cr.h, p->side);
    gfx_vline(cr.x + sbw, cr.y, cr.h, p->line);
    i32 x = cr.x + 8, iw = sbw - 16, y = cr.y + 10;
    i32 bottom = cr.y + cr.h - 8 - lh(0) - 6 - TK_METER_H - 14;
    char cur[FS_PATH_MAX]; node_path(w->fm_dir, cur);
    char home[64]; app_home_path(home);
    s->nplace = 0;
    ui_label(x + 10, y + 6, "Favorites");
    y += 6 + lh(0) + 6;
    for (u32 i = 0; i < sizeof FAVS / sizeof FAVS[0] && y + TK_ROW_H <= bottom; i++) {
        char path[FS_PATH_MAX]; kstrcpy(path, home);
        if (FAVS[i].sub[0]) { kstrcat(path, "/"); kstrcat(path, FAVS[i].sub); }
        fs_node_t *d = vfs_resolve_path(path);
        if (!d || d->type != FS_DIR) continue;
        rect_t r = rect_make(x, y, iw, TK_ROW_H);
        ui_row(r, FAVS[i].g, FAVS[i].label, rect_contains(r, s->mx, s->my), !kstrcmp(cur, path), p->side);
        side_count(r, shown_count(d));
        if (s->nplace < 24) { kstrcpy(s->place[s->nplace], path); CHIT(s, r, FA_PLACE, (i16)s->nplace); s->nplace++; }
        y += TK_ROW_H + 2;
    }
    {   /* pinned folders */
        char pins[8][FS_PATH_MAX];
        u32 np = fplaces_pins(pins, 8);
        for (u32 i = 0; i < np && y + TK_ROW_H <= bottom; i++) {
            fs_node_t *d = vfs_resolve_path(pins[i]);
            if (!d || d->type != FS_DIR) continue;
            rect_t r = rect_make(x, y, iw, TK_ROW_H);
            const char *leaf = kstrrchr(pins[i], '/'); leaf = leaf && leaf[1] ? leaf + 1 : pins[i];
            ui_row(r, UI_GLYPH_FOLDER, leaf, rect_contains(r, s->mx, s->my), !kstrcmp(cur, pins[i]), p->side);
            side_count(r, shown_count(d));
            if (s->nplace < 24) { kstrcpy(s->place[s->nplace], pins[i]); CHIT(s, r, FA_PLACE, (i16)s->nplace); s->nplace++; }
            y += TK_ROW_H + 2;
        }
    }
    if (y + 6 + lh(0) + 6 + TK_ROW_H <= bottom) {
        y += 8;
        ui_label(x + 10, y + 6, "Locations");
        y += 6 + lh(0) + 6;
        char tp[FS_PATH_MAX]; ksprintf(tp, "%s/.Trash", home);
        fs_node_t *t = vfs_resolve_path(tp);
        if (t && t->type == FS_DIR && y + TK_ROW_H <= bottom) {
            rect_t r = rect_make(x, y, iw, TK_ROW_H);
            ui_row(r, UI_GLYPH_TRASH, "Trash", rect_contains(r, s->mx, s->my), !kstrcmp(cur, tp), p->side);
            side_count(r, shown_count(t));
            if (s->nplace < 24) { kstrcpy(s->place[s->nplace], tp); CHIT(s, r, FA_PLACE, (i16)s->nplace); s->nplace++; }
            y += TK_ROW_H + 2;
        }
        if (y + TK_ROW_H <= bottom) {
            rect_t r = rect_make(x, y, iw, TK_ROW_H);
            ui_row(r, UI_GLYPH_DISK, "CareOS disk", rect_contains(r, s->mx, s->my), !kstrcmp(cur, "/"), p->side);
            if (s->nplace < 24) { kstrcpy(s->place[s->nplace], "/"); CHIT(s, r, FA_PLACE, (i16)s->nplace); s->nplace++; }
            y += TK_ROW_H + 2;
        }
    }
    {   /* recent files, as room allows */
        char rec[5][FS_PATH_MAX];
        u32 nr = fplaces_recent(rec, 5);
        if (nr && y + 8 + 6 + lh(0) + 6 + TK_ROW_H <= bottom) {
            y += 8;
            ui_label(x + 10, y + 6, "Recent");
            y += 6 + lh(0) + 6;
            for (u32 i = 0; i < nr && y + TK_ROW_H <= bottom; i++) {
                rect_t r = rect_make(x, y, iw, TK_ROW_H);
                const char *leaf = kstrrchr(rec[i], '/'); leaf = leaf ? leaf + 1 : rec[i];
                ui_row(r, fm_glyph_name(leaf, false, true), leaf, rect_contains(r, s->mx, s->my), false, p->side);
                if (s->nplace < 24) { kstrcpy(s->place[s->nplace], rec[i]); CHIT(s, r, FA_RECENT, (i16)s->nplace); s->nplace++; }
                y += TK_ROW_H + 2;
            }
        }
    }
    /* Storage, pinned to the bottom of the sidebar: a meter and "free of". */
    {
        i32 by = cr.y + cr.h - 8 - lh(0) - 6 - TK_METER_H - 8;
        u64 total = 0, freeb = 0;
        if (ext2_space(&total, &freeb) && total) {
            u32 pct = (u32)((total - freeb) * 100u / total);
            ui_progress(rect_make(x + 10, by, iw - 20, TK_METER_H), pct, g_theme->ac);
            char a[16], b[16], line[48];
            fp_size(freeb, a); fp_size(total, b);
            ksprintf(line, "%s free of %s", a, b);
            gfx_str_role_fit(x + 10, by + TK_METER_H + 6, iw - 20, line, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        } else {
            gfx_str_role_fit(x + 10, by + TK_METER_H + 6, iw - 20, "In memory only", p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
    }
}

/* -- Preview pane: picture or the first lines of text, then properties -------- */
static void tree_total(fs_node_t *n, u32 depth, u32 *items, u64 *bytes) {
    if (depth > 12) return;
    for (u32 i = 0; i < n->child_count; i++) {
        fs_node_t *c = n->children[i];
        (*items)++;
        if (c->type == FS_DIR) tree_total(c, depth + 1, items, bytes); else *bytes += c->size;
    }
}

static void fm_preview(window_t *w, fstate_t *s, const fpal_t *p, i32 x, i32 y, i32 pw, i32 ph) {
    gfx_rect(x, y, pw, ph, p->pane);
    gfx_vline(x, y, ph, p->line);
    i32 ix = x + 16, iw = pw - 32, iy = y + 14;
    {   /* close the pane (Space toggles it) */
        rect_t xr = rect_make(x + pw - 30, y + 8, 22, 22);
        if (rect_contains(xr, s->mx, s->my)) gfx_rect_rounded(xr.x, xr.y, xr.w, xr.h, TK_R_TINY, g_theme->hover);
        ui_glyph(UI_GLYPH_CLOSE, xr.x + 5, xr.y + 5, 12, p->muted);
        CHIT(s, xr, FA_PREVIEW_CLOSE, 0);
    }
    u32 nsel = sel_count(w, s);
    if (nsel > 1) {
        static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC);
        u32 items = 0; u64 bytes = 0;
        for (u32 i = 0; i < n; i++) { items++; if (src[i]->type == FS_DIR) tree_total(src[i], 0, &items, &bytes); else bytes += src[i]->size; }
        ui_glyph(UI_GLYPH_LAYERS, ix + (iw - 30) / 2, iy + 22, 30, p->ink2);
        iy += 22 + 30 + 14;
        char t[32]; ksprintf(t, "%u selected", n);
        i32 tw = sw_(t, 2, true);
        gfx_str_role(ix + (iw - tw) / 2, iy, t, p->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        iy += lh(2) + 10;
        char sz[24], line[64]; fp_size(bytes, sz);
        ksprintf(line, "%s in %u item%s", sz, items, items == 1 ? "" : "s");
        tw = sw_(line, 1, false);
        gfx_str_role_fit(ix + (tw < iw ? (iw - tw) / 2 : 0), iy, iw, line, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    if (!w->fm_dir || w->fm_sel >= w->fm_dir->child_count) {
        const char *m = "Select something to see it here.";
        i32 tw = sw_(m, 1, false);
        gfx_str_role_fit(ix + (tw < iw ? (iw - tw) / 2 : 0), y + ph / 2 - lh(1), iw, m, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    fs_node_t *n = w->fm_dir->children[w->fm_sel];
    bool dir = n->type == FS_DIR;
    const fkind_t *k = fm_kind(n->name);
    bool text = fm_is_text(n);
    char path[FS_PATH_MAX]; node_path(n, path);
    i32 btn_block = TK_BTN_H * 2 + 8 + 16;

    bool art = false;
    if (!dir && fm_is_image(k)) {
        if (kstrcmp(s->img_path, path)) {
            if (s->img) { image_free(s->img); s->img = NULL; }
            kstrcpy(s->img_path, path);
            s->img = image_load(path);
        }
        if (s->img && s->img->width && s->img->height) {
            i32 bw = iw, bh = 150;
            u32 sx = (u32)bw * 65536u / s->img->width, sy = (u32)bh * 65536u / s->img->height;
            u32 sc = sx < sy ? sx : sy; if (sc > 65536u) sc = 65536u;
            i32 dw = (i32)((s->img->width * sc) >> 16), dh = (i32)((s->img->height * sc) >> 16);
            i32 cx = ix + iw / 2, top = iy + 18;
            gfx_blit_argb_scaled(cx, top + dh / 2, s->img->pixels, (i32)s->img->width, (i32)s->img->height, sc, 255);
            gfx_rect_rounded_outline(cx - dw / 2, top, dw, dh, TK_R(9), g_theme->line2);
            iy = top + dh + 12;
            art = true;
        }
    }
    if (!art && text && n->size) {
        /* The first lines, in the code face, on a card. */
        i32 mlh = gfx_role_line_h(FONT_ROLE_MONO, 0);
        i32 room = (y + ph - btn_block) - (iy + 18) - (lh(2) + 12) - 7 * (lh(1) + 5) - 12;
        i32 nl = room / mlh; if (nl > 14) nl = 14;
        if (nl >= 3) {
            rect_t card = rect_make(ix, iy + 18, iw, nl * mlh + 16);
            gfx_rect_rounded(card.x, card.y, card.w, card.h, TK_R_CONTROL, g_theme->window_body);
            gfx_rect_rounded_outline(card.x, card.y, card.w, card.h, TK_R_CONTROL, tk_hair(g_theme->window_body));
            const char *d = vfs_file_str(n); u32 len = n->data ? n->size : 0, pos = 0;
            for (i32 li = 0; li < nl && pos < len; li++) {
                char line[96]; u32 o = 0;
                while (pos < len && d[pos] != '\n') {
                    char c = d[pos++];
                    if (c == '\t') { for (int t = 0; t < 4 && o + 1 < sizeof line; t++) line[o++] = ' '; }
                    else if (c != '\r' && o + 1 < sizeof line) line[o++] = ((u8)c < 32) ? ' ' : c;
                }
                line[o] = '\0';
                pos++;
                gfx_str_role_fit(card.x + 10, card.y + 8 + li * mlh, card.w - 20, line, p->ink2, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
            }
            iy = card.y + card.h + 12;
            art = true;
        }
    }
    if (!art) {
        fm_plate(ix + (iw - 64) / 2, iy + 18, 64, 56, TK_R_BUTTON, 30, n);
        iy += 18 + 56 + 12;
    }
    {
        i32 nw = sw_(n->name, 2, true);
        if (nw > iw) nw = iw;
        gfx_str_role_fit(ix + (iw - nw) / 2, iy, iw, n->name, p->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        iy += lh(2) + 12;
    }
    /* Properties */
    char kind[40], size[40], loc[FS_PATH_MAX], mod[20] = "", made[20] = "", owner[40], perm[48], from[FS_PATH_MAX] = "";
    if (dir) {
        u32 items = 0; u64 bytes = 0; tree_total(n, 0, &items, &bytes);
        char b[16]; fp_size(bytes, b);
        kstrcpy(kind, "Folder");
        ksprintf(size, "%u item%s, %s", items, items == 1 ? "" : "s", b);
    } else { kstrcpy(kind, text && k == &KIND_OTHER ? "Text file" : k->kind); fp_size(n->size, size); }
    fm_pretty_path(w->fm_dir, loc);
    {
        u32 mt = 0, ct = 0;
        if (vfs_node_times(n, &mt, &ct)) {           /* stamps are UTC: show them in the desktop's time zone */
            i32 off = settings_get()->tz_offset_min * 60;
            fp_date(mt ? (u32)((i64)mt + off) : 0, mod); fp_date(ct ? (u32)((i64)ct + off) : 0, made);
        }
    }
    {
        user_t *u = (user_t *)user_get_by_uid(n->uid);
        if (u && u->name[0]) kstrncpy(owner, u->name, sizeof owner - 1), owner[sizeof owner - 1] = '\0';
        else if (n->uid == 0) kstrcpy(owner, "system");
        else ksprintf(owner, "user %u", n->uid);
        char pm[10]; fp_perms(n->permissions, pm);
        ksprintf(perm, "%s, %s", pm, user_can_write(n) ? "you can change it" : "read only for you");
    }
    if (trash_is_inside(n)) { char o[FS_PATH_MAX]; if (ftrash_origin(n->name, o, sizeof o)) fm_pretty(o, from, sizeof from); }
    const char *lab[8]; const char *val[8]; u32 nr = 0;
    lab[nr] = "Kind"; val[nr++] = kind;
    lab[nr] = dir ? "Holds" : "Size"; val[nr++] = size;
    if (mod[0]) { lab[nr] = "Modified"; val[nr++] = mod; }
    if (made[0] && kstrcmp(made, mod)) { lab[nr] = "Created"; val[nr++] = made; }
    lab[nr] = "Owner"; val[nr++] = owner;
    lab[nr] = "Access"; val[nr++] = perm;
    if (from[0]) { lab[nr] = "From"; val[nr++] = from; } else { lab[nr] = "Where"; val[nr++] = loc; }
    i32 lw = sw_("Modified", 1, false) + 10;
    for (u32 i = 0; i < nr && iy + lh(1) < y + ph - btn_block; i++) {
        gfx_str_role(ix, iy, lab[i], g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role_fit(ix + lw, iy, iw - lw, val[i], p->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        iy += lh(1) + 5;
    }
    /* Buttons: Open / Put back, then Move to Trash / Delete. */
    bool in_trash = trash_is_inside(n);
    bool opens = !in_trash && (dir || text || fm_is_image(k));
    bool care = !in_trash && !dir && care_syntax_lang(n->name) == CS_LANG_CARE;
    i32 bh = TK_BTN_H;
    i32 by = y + ph - 16 - 2 * bh - 8;
    if (by < iy + 8) by = iy + 8;
    if (in_trash) {
        rect_t ob = rect_make(ix, by, iw, bh);
        ui_button(ob, "Put back", UI_BTN_PRIMARY, rect_contains(ob, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
        CHIT(s, ob, FA_RESTORE, 0);
    } else if (opens || care) {
        i32 half = care && opens ? (iw - 8) / 2 : iw;
        if (opens) {
            rect_t ob = rect_make(ix, by, half, bh);
            ui_button(ob, "Open", UI_BTN_PRIMARY, rect_contains(ob, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
            CHIT(s, ob, FA_OPEN, 0);
        }
        if (care) {
            rect_t rb = rect_make(opens ? ix + half + 8 : ix, by, opens ? iw - half - 8 : iw, bh);
            ui_button(rb, "Run", UI_BTN_SECONDARY, rect_contains(rb, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
            CHIT(s, rb, FA_RUN, 0);
        }
    }
    by += bh + 8;
    {
        rect_t tb = rect_make(ix, by, iw, bh);
        const char *tl = in_trash ? "Delete for good" : "Move to Trash";
        ui_button(tb, "", UI_BTN_SECONDARY, rect_contains(tb, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
        i32 tw = 14 + 8 + sw_(tl, 1, true);
        i32 tx = ix + (iw - tw) / 2;
        ui_glyph(UI_GLYPH_TRASH, tx, by + (bh - 14) / 2, 14, p->ink);
        gfx_str_role(tx + 22, gfx_role_label_y(by, bh, FONT_ROLE_UI, 1, FONT_W_BOLD), tl, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        CHIT(s, tb, FA_TRASH, 0);
    }
}

static void fm_sheet(window_t *w, fstate_t *s, const fpal_t *p, i32 x, i32 y, i32 mw, i32 mh) {
    i32 cw = mw - 60 < 440 ? mw - 60 : 440, ch = 176;
    i32 cx = x + (mw - cw) / 2, cy = y + (mh - ch) / 3;
    gfx_rect_rounded_blend(x, y, mw, mh, 0, p->dark ? CD_BLACK : theme_neutral(CD_VEIL_LIGHT), p->dark ? 90 : 40);
    gfx_shadow_soft(cx, cy, cw, ch, 20);
    gfx_rect_rounded(cx, cy, cw, ch, TK_R_DIALOG, g_theme->card);
    bool confirm = w->tab == FM_MODE_CONFIRM;
    const char *title = w->tab == FM_MODE_RENAME ? "Rename" : w->tab == FM_MODE_NEWFILE ? "New file" :
                        confirm ? "Delete for good?" : "New folder";
    gfx_str_role(cx + 22, cy + 20, title, p->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    i32 fy = cy + 20 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 10;
    if (confirm) {
        char m[FS_NAME_MAX + 64];
        if (s->nconfirm == 1) {
            const char *leaf = kstrrchr(s->confirm[0], '/'); leaf = leaf ? leaf + 1 : s->confirm[0];
            ksprintf(m, "\"%s\" will be deleted. This can't be undone.", leaf);
        } else ksprintf(m, "%u items will be deleted. This can't be undone.", s->nconfirm);
        gfx_str_role_fit(cx + 22, fy + 4, cw - 44, m, p->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    } else {
        rect_t f = rect_make(cx + 22, fy, cw - 44, 44);
        ui_field_frame(f, TK_R_BUTTON, true);
        i32 ty = gfx_role_label_y(f.y, f.h, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        gfx_str_role_fit(f.x + 12, ty, f.w - 24, w->input_buf, p->ink, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        if (((timer_ms() / 500) & 1) == 0) {
            i32 cxp = f.x + 12 + sw_(w->input_buf, 2, false);
            if (cxp < f.x + f.w - 8) gfx_rect(cxp, ty, 2, lh(2), g_theme->ac);
        }
    }
    i32 by = cy + ch - 22 - TK_BTN_H;
    const char *ok = w->tab == FM_MODE_RENAME ? "Rename" : confirm ? "Delete" : "Create";
    i32 okw = sw_(ok, 1, true) + 32;
    i32 cnw = sw_("Cancel", 1, true) + 32;
    i32 okx = cx + cw - 22 - okw, cnx = okx - 8 - cnw;
    rect_t okr = rect_make(okx, by, okw, TK_BTN_H), cnr = rect_make(cnx, by, cnw, TK_BTN_H);
    ui_button(okr, ok, confirm ? UI_BTN_DANGER : UI_BTN_PRIMARY, rect_contains(okr, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
    ui_button(cnr, "Cancel", UI_BTN_SECONDARY, rect_contains(cnr, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
    gfx_str_role_fit(cx + 22, gfx_role_label_y(by, TK_BTN_H, FONT_ROLE_UI, 0, FONT_W_REGULAR), cnx - cx - 30, confirm ? "Enter to delete, Esc to keep" : "Enter to confirm", p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    CHIT(s, okr, FA_SHEET_OK, 0);
    CHIT(s, cnr, FA_SHEET_CANCEL, 0);
}

/* -- Context menu ---------------------------------------------------------------- */
#define CTX_W 240
#define CTX_PAD 6
#define CTX_SEP 11
static void ctx_add(fstate_t *s, u8 act, ui_glyph_t g, const char *label, const char *key, bool sep) {
    if (s->ctx_n >= FMENU_MAX) return;
    fmenu_item_t *m = &s->ctx_item[s->ctx_n++];
    m->act = act; m->g = g; m->label = label; m->key = key; m->sep = sep && s->ctx_n > 1;
}
static i32 ctx_h(fstate_t *s) {
    i32 h = 2 * CTX_PAD;
    for (u32 i = 0; i < s->ctx_n; i++) h += TK_ROW_H + (s->ctx_item[i].sep ? CTX_SEP : 0);
    return h;
}
static rect_t ctx_row(fstate_t *s, u32 i) {
    i32 y = s->ctx_y + CTX_PAD;
    for (u32 k = 0; k < i; k++) y += TK_ROW_H + (s->ctx_item[k].sep ? CTX_SEP : 0);
    if (s->ctx_item[i].sep) y += CTX_SEP;
    return rect_make(s->ctx_x + CTX_PAD, y, CTX_W - 2 * CTX_PAD, TK_ROW_H);
}
static void ctx_draw(fstate_t *s, rect_t cr) {
    if (!s->ctx) return;
    i32 h = ctx_h(s);
    if (s->ctx_x + CTX_W > cr.x + cr.w - 4) s->ctx_x = cr.x + cr.w - 4 - CTX_W;
    if (s->ctx_y + h > cr.y + cr.h - 4) s->ctx_y = cr.y + cr.h - 4 - h;
    if (s->ctx_x < cr.x + 4) s->ctx_x = cr.x + 4;
    if (s->ctx_y < cr.y + 4) s->ctx_y = cr.y + 4;
    rect_t r = rect_make(s->ctx_x, s->ctx_y, CTX_W, h);
    ui_pop(r);
    for (u32 i = 0; i < s->ctx_n; i++) {
        rect_t row = ctx_row(s, i);
        if (s->ctx_item[i].sep) gfx_hline(r.x + 12, row.y - CTX_SEP / 2 - 1, r.w - 24, tk_hair(g_theme->pop));
        bool hov = rect_contains(row, s->mx, s->my) || (i32)i == s->ctx_hi;
        ui_row(row, s->ctx_item[i].g, s->ctx_item[i].label, hov, false, g_theme->pop);
        if (s->ctx_item[i].key) {
            const char *k = s->ctx_item[i].key;
            gfx_str_role(row.x + row.w - 10 - sw_(k, 0, false), gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), k, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
        CHIT(s, row, FA_CTX, (i16)i);
    }
}

/* -- Progress row for the running copy / move / delete -------------------------- */
static i32 job_row(fstate_t *s, const fpal_t *p, i32 x, i32 y, i32 w) {
    fjob_view_t v;
    if (!fjob_view(&v)) return 0;
    i32 h = 46;
    gfx_rect(x, y, w, h, p->pane);
    gfx_hline(x, y, w, p->line);
    static const char *const VERB[] = { "", "Copying", "Moving", "Deleting" };
    char t[120], d[96], a[16], b[16];
    ksprintf(t, "%s %s", VERB[v.op < 4 ? v.op : 0], v.current);
    const char *it = v.items_total == 1 ? "item" : "items";
    if (v.bytes_total) { fp_size(v.bytes_done, a); fp_size(v.bytes_total, b); ksprintf(d, "%u of %u %s, %s of %s", v.items_done, v.items_total, it, a, b); }
    else ksprintf(d, "%u of %u %s", v.items_done, v.items_total, it);
    if (v.queued) { char q[24]; ksprintf(q, ", %u waiting", v.queued); kstrcat(d, q); }
    ui_glyph(v.op == FO_DELETE ? UI_GLYPH_TRASH : UI_GLYPH_COPY, x + 14, y + (h - 16) / 2, 16, g_theme->ac);
    i32 sw = sw_("Stop", 1, true) + 28;
    rect_t stop = rect_make(x + w - 12 - sw, y + (h - TK_BTN_SM_H) / 2, sw, TK_BTN_SM_H);
    i32 tx = x + 40, tw = stop.x - 12 - tx;
    gfx_str_role_fit(tx, y + 6, tw / 2, t, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role_fit(tx + tw / 2 + 8, y + 6, tw / 2 - 8, d, p->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    ui_progress(rect_make(tx, y + h - 14, tw, TK_METER_H), v.pct, g_theme->ac);
    ui_button(stop, "Stop", UI_BTN_SECONDARY, rect_contains(stop, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
    CHIT(s, stop, FA_JOB_STOP, 0);
    return h;
}

/* -- Search results ---------------------------------------------------------------- */
static void results_draw(window_t *w, fstate_t *s, const fpal_t *p, i32 mx, i32 gy0, i32 gw, i32 gh) {
    fsearch_t *q = s->srch;
    i32 lx = mx + 8, lw = gw - 16, y = gy0 + 8;
    char head[96], where[64];
    tab_title(w, s, s->ctab, where);
    if (!q || (!q->running && !q->done)) ksprintf(head, "Searching in %s", where);
    else if (q->running) ksprintf(head, "Searching in %s ... %u found, %u files read", where, q->nhits, q->files);
    else ksprintf(head, "%u%s result%s in %s", q->nhits, q->more ? "+" : "", q->nhits == 1 ? "" : "s", where);
    gfx_str_role_fit(lx + 12, gfx_role_label_y(y, 26, FONT_ROLE_UI, 1, FONT_W_BOLD), lw - 24 - 90, head, p->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
    if (q && q->running) {
        i32 bw = sw_("Stop", 1, true) + 24;
        rect_t b = rect_make(lx + lw - bw - 4, y, bw, 26);
        ui_button(b, "Stop", UI_BTN_GHOST, rect_contains(b, s->mx, s->my) ? UI_HOVER : UI_NORMAL);
        CHIT(s, b, FA_SEARCH_STOP, 1);
    }
    y += 26 + 4;
    if (!q) return;
    if (!q->nhits && q->done) {
        const char *m = "Nothing matches. Try a shorter word.";
        i32 tw = sw_(m, 1, false);
        gfx_str_role(mx + (gw - tw) / 2, gy0 + gh / 2 - lh(1), m, p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    i32 rh = 46;
    u32 vis = (u32)((gy0 + gh - y) / rh);
    if (vis < 1) vis = 1;
    if (s->rsel >= q->nhits && q->nhits) s->rsel = q->nhits - 1;
    if (s->rsel < s->rscroll) s->rscroll = s->rsel;
    if (s->rsel >= s->rscroll + vis) s->rscroll = s->rsel - vis + 1;
    char base[FS_PATH_MAX]; node_path(w->fm_dir, base);
    u32 bl = (u32)kstrlen(base);
    for (u32 i = s->rscroll; i < q->nhits && y + rh <= gy0 + gh; i++) {
        fsearch_hit_t *hh = &q->hit[i];
        rect_t r = rect_make(lx, y, lw, rh - 2);
        if (i == s->rsel) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, p->sel);
        else if (rect_contains(r, s->mx, s->my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->hover);
        const char *leaf = kstrrchr(hh->path, '/'); leaf = leaf ? leaf + 1 : hh->path;
        fm_plate_name(r.x + 12, r.y + (r.h - 22) / 2, 24, 22, 6, 14, leaf, hh->dir, true);
        gfx_str_role_fit(r.x + 46, r.y + 5, r.w / 2 - 46, leaf, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        /* where it is, relative to this folder */
        char rel[FS_PATH_MAX];
        const char *in = hh->path;
        if (!kstrncmp(in, base, bl) && (in[bl] == '/' || bl == 1)) in += (bl == 1 ? 0 : bl);
        kstrcpy(rel, *in ? in : "/");
        char *slash = kstrrchr(rel, '/'); if (slash) *slash = '\0';
        const char *loc = rel[0] ? rel + (rel[0] == '/' ? 1 : 0) : "";
        char locl[FS_PATH_MAX + 8]; ksprintf(locl, loc[0] ? "in %s" : "here", loc);
        gfx_str_role_fit(r.x + 46, r.y + 5 + lh(1) + 1, r.w / 2 - 46, locl, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        if (hh->content) gfx_str_role_fit(r.x + r.w / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_MONO, 0, FONT_W_REGULAR), r.w / 2 - 12, hh->snip, p->ink2, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
        CHIT(s, r, FA_RESULT, (i16)i);
        y += rh;
    }
}

static void search_sync(window_t *w, fstate_t *s) {
    if (!s->search_len) return;
    if (!s->srch) { s->srch = (fsearch_t *)kmalloc(sizeof(fsearch_t)); if (!s->srch) return; kmemset(s->srch, 0, sizeof(fsearch_t)); }
    if (kstrcmp(s->srch->q, s->search) || s->srch_gen != files_gen()) {
        fsearch_begin(s->srch, w->fm_dir, s->search);
        s->srch_gen = files_gen();
        s->rsel = 0; s->rscroll = 0;
    }
}

/* -- Draw ------------------------------------------------------------------------------ */
void app_files_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    fstate_t *s = fst(w);
    fpal_t p = fpal();
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.body);
    if (!s) return;
    s->nhits = 0;
    wm_pointer(&s->mx, &s->my);
    if (!w->fm_dir || !fnode_valid(w->fm_dir)) { char home[64]; app_home_path(home); w->fm_dir = vfs_resolve_path(home); if (!w->fm_dir) w->fm_dir = vfs_root(); }
    /* A change made through Files (a copy finishing, a trash) moves indexes:
     * drop a selection that may now point at something else. */
    if (s->gen != files_gen() || s->gen_dir != w->fm_dir) {
        if (s->gen_dir != w->fm_dir || s->gen != files_gen()) { sel_none(s); w->fm_sel = FM_NONE; }
        s->gen = files_gen(); s->gen_dir = w->fm_dir;
    }

    i32 sbw = TK_SIDE_W;
    fm_sidebar(w, s, &p, cr, sbw);

    s->nvis = 0;
    for (u32 i = 0; i < w->fm_dir->child_count && s->nvis < FS_DIR_MAX; i++) {
        const char *nm = w->fm_dir->children[i]->name;
        if (nm[0] == '.') continue;          /* dot-files (.flows, .trashinfo, ...) stay out of the way */
        s->vis[s->nvis++] = i;
    }
    if (w->fm_sel != FM_NONE && w->fm_sel >= w->fm_dir->child_count) w->fm_sel = FM_NONE;
    if (w->fm_sel != FM_NONE) sel_add(s, w->fm_sel);
    bool searching = s->search_len > 0;
    if (searching) search_sync(w, s);

    i32 mx = cr.x + sbw + 1, mw = cr.w - sbw - 1;
    i32 pw = s->preview && !searching && mw >= 600 ? 236 : 0;
    i32 gw = mw - pw;
    fm_tbar(w, s, &p, mx, cr.y, gw);
    i32 status_h = TK_SBAR_H;
    i32 jh = 0;
    {   fjob_view_t v; if (fjob_view(&v)) jh = 46; }
    i32 gy0 = cr.y + TK_TBAR_H, gh = cr.h - TK_TBAR_H - status_h - jh;

    i32 pad = 14;
    i32 ax = mx + pad, aw = gw - 2 * pad, ay = gy0 + pad;
    gfx_set_clip(mx, gy0, gw, gh);
    if (searching) {
        results_draw(w, s, &p, mx, gy0, gw, gh);
    } else if (s->nvis == 0) {
        bool trash = in_trash_dir(w);
        const char *msg = trash ? "Trash is empty" : "This folder is empty";
        const char *sub = trash ? "Things you delete wait here until you empty it." : "Use + Folder, paste with Ctrl+V, or drop files here.";
        i32 cy = gy0 + gh / 2 - 40;
        ui_glyph(trash ? UI_GLYPH_TRASH : UI_GLYPH_FOLDER, mx + (gw - 30) / 2, cy, 30, p.ink2);
        cy += 30 + 8;
        i32 tw = sw_(msg, 2, true);
        gfx_str_role(mx + (gw - tw) / 2, cy, msg, p.ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        cy += lh(2) + 8;
        tw = sw_(sub, 1, false);
        gfx_str_role_fit(mx + (gw - tw) / 2 > mx + 24 ? mx + (gw - tw) / 2 : mx + 24, cy, gw - 48, sub, p.ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    } else if (s->grid) {
        i32 gap = 6, th = 98;
        i32 cols = (aw + gap) / (96 + gap); if (cols < 1) cols = 1;
        s->cols = cols;
        i32 tw = (aw - (cols - 1) * gap) / cols;
        i32 rows_vis = (gh - pad) / (th + gap); if (rows_vis < 1) rows_vis = 1;
        u32 rows = (s->nvis + (u32)cols - 1) / (u32)cols;
        u32 maxs = rows > (u32)rows_vis ? rows - (u32)rows_vis : 0;
        if (w->scroll > maxs) w->scroll = maxs;
        u32 budget = 2; bool pending = false;
        i32 nlh = lh(1);
        for (u32 k = 0; k < s->nvis; k++) {
            i32 row = (i32)(k / (u32)cols) - (i32)w->scroll, col = (i32)(k % (u32)cols);
            if (row < 0) continue;
            i32 tx = ax + col * (tw + gap), ty = ay + row * (th + gap);
            if (ty > gy0 + gh) break;
            u32 idx = s->vis[k];
            fs_node_t *n = w->fm_dir->children[idx];
            bool sel = is_sel(w, s, idx);
            bool cut = clip_is_cut() && clip_kind() == CLIP_FILE;
            if (sel) {
                gfx_rect_rounded(tx, ty, tw, th, TK_R_TILE, p.sel);
                gfx_rect_rounded_outline(tx, ty, tw, th, TK_R_TILE, g_theme->ac_line);
                gfx_rect_rounded_outline(tx + 1, ty + 1, tw - 2, th - 2, TK_R_TILE - 1, ui_mix(p.sel, g_theme->ac_line, 128));
            } else if (rect_contains(rect_make(tx, ty, tw, th), s->mx, s->my)) {
                gfx_rect_rounded(tx, ty, tw, th, TK_R_TILE, g_theme->hover);
            }
            (void)cut;
            fthumb_t *t = NULL;
            if (n->type != FS_DIR && fm_is_image(fm_kind(n->name))) {
                char ip[FS_PATH_MAX]; vfs_get_path(n, ip, sizeof ip);
                if (kstrlen(ip) < FPATH) t = thumb_get(ip, &budget, &pending);
            }
            i32 ah = t ? TH_H : 40, top = ty + (th - (ah + 8 + nlh)) / 2;
            if (t) {
                i32 x0 = tx + (tw - TH_W) / 2;
                gfx_shadow_soft(x0, top, TH_W, TH_H, 6);
                gfx_blit_argb_rounded(x0, top, t->px, TH_W, TH_H, 7);
                gfx_rect_rounded_outline(x0, top, TH_W, TH_H, TK_R(7), g_theme->line2);
            } else fm_plate(tx + (tw - 46) / 2, top, 46, 40, TK_R_BUTTON, 22, n);
            i32 nw = sw_(n->name, 1, false);
            i32 room = tw - 12;
            gfx_str_role_fit(tx + 6 + (nw < room ? (room - nw) / 2 : 0), top + ah + 8, room, n->name, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            CHIT(s, rect_make(tx, ty, tw, th), FA_ITEM, (i16)idx);
        }
        if (pending) gfx_dirty(mx, gy0, gw, gh);
    } else {
        /* list: 26 px header, 34 px rows, Name / Kind (or From, in the Trash) / Size */
        s->cols = 1;
        bool trash = in_trash_dir(w);
        i32 lx = mx + 8 + 12, lw = gw - 16 - 24, rh = TK_ROW_H;
        i32 sx = lx + lw - 80, kx = sx - 10 - (trash ? 200 : 120);
        bool kind_col = kx - lx > 160;
        i32 hy = gy0 + 8;
        ui_label(lx, gfx_role_label_y(hy, 26, FONT_ROLE_UI, 0, FONT_W_BOLD), "Name");
        if (kind_col) ui_label(kx, gfx_role_label_y(hy, 26, FONT_ROLE_UI, 0, FONT_W_BOLD), trash ? "From" : "Kind");
        ui_label(sx, gfx_role_label_y(hy, 26, FONT_ROLE_UI, 0, FONT_W_BOLD), "Size");
        i32 ly = hy + 26;
        i32 vis_rows = (gy0 + gh - ly) / rh; if (vis_rows < 1) vis_rows = 1;
        u32 maxs = s->nvis > (u32)vis_rows ? s->nvis - (u32)vis_rows : 0;
        if (w->scroll > maxs) w->scroll = maxs;
        for (u32 k = w->scroll; k < s->nvis && ly < gy0 + gh; k++) {
            u32 idx = s->vis[k];
            fs_node_t *n = w->fm_dir->children[idx];
            bool sel = is_sel(w, s, idx);
            rect_t r = rect_make(mx + 8, ly, gw - 16, rh);
            if (sel) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, p.sel);
            else if (rect_contains(r, s->mx, s->my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->hover);
            fm_plate(lx, ly + (rh - 22) / 2, 24, 22, 6, 14, n);
            gfx_str_role_fit(lx + 24 + 9, gfx_role_label_y(ly, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), (kind_col ? kx : sx) - lx - 24 - 9 - 10, n->name, p.ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            if (kind_col) {
                char col2[FS_PATH_MAX];
                if (trash) { char o[FS_PATH_MAX]; if (ftrash_origin(n->name, o, sizeof o)) fm_pretty(o, col2, sizeof col2); else kstrcpy(col2, "-"); }
                else kstrcpy(col2, n->type == FS_DIR ? "Folder" : fm_kind(n->name)->kind);
                gfx_str_role_fit(kx, gfx_role_label_y(ly, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), sx - kx - 10, col2, p.ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            }
            char sz[24];
            if (n->type == FS_DIR) ksprintf(sz, "%u item%s", n->child_count, n->child_count == 1 ? "" : "s");
            else fp_size(n->size, sz);
            gfx_str_role_fit(sx, gfx_role_label_y(ly, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), 80, sz, p.ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            CHIT(s, r, FA_ITEM, (i16)idx);
            ly += rh;
        }
    }
    gfx_clear_clip();

    if (jh) job_row(s, &p, mx, cr.y + cr.h - status_h - jh, gw);

    /* Status bar */
    {
        i32 sy = cr.y + cr.h - status_h;
        gfx_hline(mx, sy, gw, p.line);
        char st[96];
        u32 ns = sel_count(w, s);
        if (searching) ksprintf(st, "%u result%s", s->srch ? s->srch->nhits : 0, s->srch && s->srch->nhits == 1 ? "" : "s");
        else {
            ksprintf(st, "%u item%s", s->nvis, s->nvis == 1 ? "" : "s");
            if (ns) {
                static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC);
                u64 b = 0; bool files_only = true;
                for (u32 i = 0; i < n; i++) { if (src[i]->type == FS_DIR) files_only = false; else b += src[i]->size; }
                char x2[48];
                if (files_only) { char z[16]; fp_size(b, z); ksprintf(x2, ", %u selected (%s)", ns, z); }
                else ksprintf(x2, ", %u selected", ns);
                kstrcat(st, x2);
            }
        }
        i32 ty = gfx_role_label_y(sy, status_h, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(mx + 12, ty, st, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        const char *hint = searching ? "Enter opens, Esc clears" : in_trash_dir(w) ? "Right-click to put things back" : "Right-click for more";
        i32 hw = sw_(hint, 0, false);
        if (gw - hw - 36 > sw_(st, 0, false) + 24)
            gfx_str_role(mx + gw - 12 - hw, ty, hint, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    if (pw) fm_preview(w, s, &p, mx + gw, cr.y, pw, cr.h);

    if (w->tab != FM_MODE_BROWSE) {
        s->nhits = 0;                              /* the sheet is modal */
        s->ctx = false;
        fm_sheet(w, s, &p, mx, cr.y, mw, cr.h);
    }
    ctx_draw(s, cr);
}

/* -- Context menu: building and running ------------------------------------------- */
static void ctx_open_items(window_t *w, fstate_t *s, i32 x, i32 y) {
    s->ctx_n = 0; s->ctx_hi = -1; s->ctx_path[0] = '\0';
    s->ctx_x = x; s->ctx_y = y;
    u32 ns = sel_count(w, s);
    bool clip = clip_kind() == CLIP_FILE || clip_kind() == CLIP_TEXT;
    if (in_trash_dir(w)) {
        if (ns) {
            ctx_add(s, MA_RESTORE, UI_GLYPH_UNDO, "Put back", NULL, false);
            ctx_add(s, MA_DELETE, UI_GLYPH_TRASH, "Delete for good", "Del", false);
            if (ns == 1) ctx_add(s, MA_PROPS, UI_GLYPH_INFO, "Properties", "Space", true);
        } else {
            ctx_add(s, MA_EMPTY_TRASH, UI_GLYPH_TRASH, "Empty Trash", NULL, false);
            ctx_add(s, MA_VIEW, s->grid ? UI_GLYPH_LIST : UI_GLYPH_TILE, s->grid ? "Show as list" : "Show as tiles", NULL, true);
        }
        s->ctx = s->ctx_n > 0;
        return;
    }
    if (ns) {
        fs_node_t *n = (w->fm_sel < w->fm_dir->child_count) ? w->fm_dir->children[w->fm_sel] : NULL;
        bool dir = n && n->type == FS_DIR && ns == 1;
        ctx_add(s, MA_OPEN, ns > 1 ? UI_GLYPH_LAYERS : dir ? UI_GLYPH_FOLDER : UI_GLYPH_FILE, "Open", "Enter", false);
        if (dir) ctx_add(s, MA_OPEN_TAB, UI_GLYPH_PLUS, "Open in a new tab", NULL, false);
        if (n && !dir && ns == 1) ctx_add(s, MA_OPEN_WITH, UI_GLYPH_MORE, "Open with...", NULL, false);
        if (n && !dir && ns == 1 && care_syntax_lang(n->name) == CS_LANG_CARE) ctx_add(s, MA_RUN, UI_GLYPH_TERM, "Run in Terminal", NULL, false);
        if (n && !dir && ns == 1 && wallpics_is_image(n->name)) ctx_add(s, MA_WALL, UI_GLYPH_IMAGE, "Set as background", NULL, false);
        ctx_add(s, MA_CUT, UI_GLYPH_EDIT, "Cut", "Ctrl+X", true);
        ctx_add(s, MA_COPY, UI_GLYPH_COPY, "Copy", "Ctrl+C", false);
        if (dir && clip_kind() == CLIP_FILE) ctx_add(s, MA_PASTE_INTO, UI_GLYPH_DOWNLOAD, "Paste into folder", NULL, false);
        if (ns == 1) ctx_add(s, MA_RENAME, UI_GLYPH_EDIT, "Rename", "F2", false);
        if (dir) {
            char p[FS_PATH_MAX]; node_path(n, p);
            bool pinned = fplaces_is_pinned(p);
            ctx_add(s, pinned ? MA_UNPIN : MA_PIN, UI_GLYPH_PIN, pinned ? "Unpin from sidebar" : "Pin to sidebar", NULL, false);
        }
        ctx_add(s, MA_TRASH, UI_GLYPH_TRASH, "Move to Trash", "Del", true);
        ctx_add(s, MA_DELETE, UI_GLYPH_WARN, "Delete for good", "Shift+Del", false);
        if (ns == 1) ctx_add(s, MA_PROPS, UI_GLYPH_INFO, "Properties", "Space", true);
    } else {
        ctx_add(s, MA_NEW_FOLDER, UI_GLYPH_FOLDER, "New folder", "Ctrl+N", false);
        ctx_add(s, MA_NEW_FILE, UI_GLYPH_DOC, "New text file", NULL, false);
        if (clip) ctx_add(s, MA_PASTE, UI_GLYPH_DOWNLOAD, "Paste", "Ctrl+V", true);
        if (fundo_available()) ctx_add(s, MA_UNDO, UI_GLYPH_UNDO, "Undo", "Ctrl+Z", !clip);
        ctx_add(s, MA_SELECT_ALL, UI_GLYPH_CHECK, "Select all", "Ctrl+A", true);
        ctx_add(s, MA_VIEW, s->grid ? UI_GLYPH_LIST : UI_GLYPH_TILE, s->grid ? "Show as list" : "Show as tiles", NULL, false);
        ctx_add(s, MA_PREVIEW, UI_GLYPH_EYE, s->preview ? "Hide preview" : "Show preview", "Space", false);
        {
            char p[FS_PATH_MAX]; node_path(w->fm_dir, p);
            bool pinned = fplaces_is_pinned(p);
            ctx_add(s, pinned ? MA_UNPIN : MA_PIN, UI_GLYPH_PIN, pinned ? "Unpin this folder" : "Pin this folder", NULL, true);
            kstrcpy(s->ctx_path, p);
        }
    }
    s->ctx = s->ctx_n > 0;
}

/* Sidebar / search result menus act on a path. */
static void ctx_open_path(fstate_t *s, const char *path, bool result, i32 x, i32 y) {
    s->ctx_n = 0; s->ctx_hi = -1; s->ctx_x = x; s->ctx_y = y;
    kstrncpy(s->ctx_path, path, FS_PATH_MAX - 1); s->ctx_path[FS_PATH_MAX - 1] = '\0';
    fs_node_t *n = vfs_resolve_path(path);
    if (!n) return;
    ctx_add(s, MA_OPEN, n->type == FS_DIR ? UI_GLYPH_FOLDER : UI_GLYPH_FILE, "Open", NULL, false);
    if (n->type == FS_DIR) ctx_add(s, MA_OPEN_TAB, UI_GLYPH_PLUS, "Open in a new tab", NULL, false);
    else if (wallpics_is_image(n->name)) ctx_add(s, MA_WALL, UI_GLYPH_IMAGE, "Set as background", NULL, false);
    if (result) ctx_add(s, MA_SHOW_IN_FOLDER, UI_GLYPH_FOLDER, "Show in its folder", NULL, false);
    if (n->type == FS_DIR && !result && kstrcmp(path, "/")) {
        bool pinned = fplaces_is_pinned(path);
        ctx_add(s, pinned ? MA_UNPIN : MA_PIN, UI_GLYPH_PIN, pinned ? "Unpin from sidebar" : "Pin to sidebar", NULL, true);
    }
    s->ctx = s->ctx_n > 0;
}

static void ctx_run(window_t *w, fstate_t *s, u8 act) {
    s->ctx = false;
    fs_node_t *pn = s->ctx_path[0] ? vfs_resolve_path(s->ctx_path) : NULL;
    bool by_path = pn && act != MA_PIN && act != MA_UNPIN ? true : false;
    if (act == MA_PIN || act == MA_UNPIN) {
        const char *p = s->ctx_path;
        char sel[FS_PATH_MAX];
        if (!p[0] && w->fm_sel < w->fm_dir->child_count) { node_path(w->fm_dir->children[w->fm_sel], sel); p = sel; }
        if (!p[0]) return;
        if (!fplaces_pin(p, act == MA_PIN)) notify_push("Files", act == MA_PIN ? "The sidebar holds eight pinned folders" : "That folder wasn't pinned", g_theme->warning);
        return;
    }
    switch (act) {
    case MA_OPEN:
        if (by_path) { fm_open_node(w, pn); break; }
        {
            static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC);
            if (n == 1) fm_open_node(w, src[0]);
            else for (u32 i = 0; i < n; i++) if (src[i]->type == FS_FILE) fm_open_node(w, src[i]);
        }
        break;
    case MA_OPEN_TAB:
        if (by_path) tab_new(w, s, pn);
        else if (w->fm_sel < w->fm_dir->child_count) tab_new(w, s, w->fm_dir->children[w->fm_sel]);
        break;
    case MA_SHOW_IN_FOLDER:
        if (pn && pn->parent) {
            fs_node_t *par = pn->parent;
            fm_go(w, par, true);
            for (u32 i = 0; i < par->child_count; i++) if (par->children[i] == pn) sel_only(w, s, i);
        }
        break;
    case MA_OPEN_WITH:
        if (w->fm_sel < w->fm_dir->child_count) { char op[FS_PATH_MAX]; node_path(w->fm_dir->children[w->fm_sel], op); fassoc_chooser_open(op); }
        break;
    case MA_RUN: if (w->fm_sel < w->fm_dir->child_count) fm_run_node(w->fm_dir->children[w->fm_sel]); break;
    case MA_WALL: {
        char wp[FS_PATH_MAX];
        if (by_path) kstrcpy(wp, s->ctx_path);
        else if (w->fm_sel < w->fm_dir->child_count) node_path(w->fm_dir->children[w->fm_sel], wp);
        else break;
        if (!wallpics_use(wp)) notify_push("Files", "That picture can't be used as a background", g_theme->warning);
        break;
    }
    case MA_CUT: fm_copy_sel(w, s, true); break;
    case MA_COPY: fm_copy_sel(w, s, false); break;
    case MA_PASTE: fm_paste(w, NULL); break;
    case MA_PASTE_INTO: if (w->fm_sel < w->fm_dir->child_count) fm_paste(w, w->fm_dir->children[w->fm_sel]); break;
    case MA_RENAME: fm_begin_input(w, FM_MODE_RENAME); break;
    case MA_TRASH: fm_delete(w, s, false); break;
    case MA_DELETE: fm_delete(w, s, true); break;
    case MA_PROPS: s->preview = true; break;
    case MA_NEW_FOLDER: fm_begin_input(w, FM_MODE_NEWFOLD); break;
    case MA_NEW_FILE: fm_begin_input(w, FM_MODE_NEWFILE); break;
    case MA_SELECT_ALL: sel_all(w, s); break;
    case MA_VIEW: s->grid = !s->grid; w->scroll = 0; break;
    case MA_PREVIEW: s->preview = !s->preview; break;
    case MA_EMPTY_TRASH: ftrash_empty(); sel_clear(w, s); break;
    case MA_UNDO: fundo_run(); break;
    case MA_RESTORE: {
        static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC);
        char names[FO_MAXSRC][FS_NAME_MAX];
        for (u32 i = 0; i < n; i++) kstrcpy(names[i], src[i]->name);   /* restoring shifts the list */
        for (u32 i = 0; i < n; i++) ftrash_restore(names[i]);
        sel_clear(w, s);
        break;
    }
    default: break;
    }
}

/* -- Clicks -------------------------------------------------------------------------------- */
static bool click_item(window_t *w, fstate_t *s, u32 idx, mouse_t *m, i32 x, i32 y) {
    u32 now = timer_ms();
    bool dbl = s->last_click_idx == (i32)idx && (u32)(now - s->last_click_ms) < 450u;
    s->last_click_idx = (i32)idx; s->last_click_ms = now;
    if (keyboard_ctrl_held()) {
        if (idx < FS_DIR_MAX) s->selm[idx / 32] ^= 1u << (idx % 32);
        if (is_sel(w, s, idx)) w->fm_sel = idx;
        else if (w->fm_sel == idx) { w->fm_sel = FM_NONE; for (u32 k = 0; k < w->fm_dir->child_count; k++) if (is_sel(w, s, k)) { w->fm_sel = k; break; } }
        return true;
    }
    if (keyboard_shift_held() && w->fm_sel != FM_NONE) { u32 a = w->fm_sel; sel_range(w, s, idx); w->fm_sel = a; return true; }
    if (dbl) { s->last_click_idx = -1; fm_open(w, idx); return true; }
    if (!is_sel(w, s, idx) || sel_count(w, s) == 1) sel_only(w, s, idx);
    else w->fm_sel = idx;
    /* Arm a drag of this item (starts once the pointer moves). */
    if (m && m->left_clicked && idx < w->fm_dir->child_count) {
        static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC), at = 0;     /* the item is one of them */
        char *all = (char *)kmalloc((size_t)(n + 1) * FS_PATH_MAX);
        for (u32 i = 0; all && i < n; i++) { if (at) all[at++] = '\n'; vfs_get_path(src[i], all + at, FS_PATH_MAX); at += (u32)kstrlen(all + at); }
        if (all && n) dnd_arm_files(w, all, n, x, y);
        if (all) kfree(all);
    }
    return true;
}

void app_files_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    fstate_t *s = fst(w);
    if (!s) return;
    bool was_ctx = s->ctx;
    for (u32 i = s->nhits; i-- > 0;) {
        const fhit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (was_ctx && h->act != FA_CTX) { s->ctx = false; return; }   /* click-away closes */
        if (h->act != FA_SEARCH) s->search_focus = false;
        if (h->act != FA_PATH) s->path_edit = false;
        switch (h->act) {
        case FA_CTX: if ((u32)h->arg < s->ctx_n) ctx_run(w, s, s->ctx_item[h->arg].act); break;
        case FA_PLACE: if ((u32)h->arg < s->nplace) fm_go(w, vfs_resolve_path(s->place[h->arg]), true); break;
        case FA_RECENT: if ((u32)h->arg < s->nplace) { fs_node_t *f = vfs_resolve_path(s->place[h->arg]); if (f) fm_open_node(w, f); else notify_push("Files", "That file is no longer there", g_theme->warning); } break;
        case FA_ITEM: if (w->fm_dir && (u32)h->arg < w->fm_dir->child_count) click_item(w, s, (u32)h->arg, m, x, y); break;
        case FA_RESULT: {
            u32 now = timer_ms();
            bool dbl = s->rsel == (u32)h->arg && s->last_click_idx == -2 && (u32)(now - s->last_click_ms) < 450u;
            s->rsel = (u32)h->arg; s->last_click_idx = -2; s->last_click_ms = now;
            if (dbl && s->srch && s->rsel < s->srch->nhits) { fs_node_t *n = vfs_resolve_path(s->srch->hit[s->rsel].path); if (n) fm_open_node(w, n); }
            break;
        }
        case FA_OPEN: fm_open(w, w->fm_sel); break;
        case FA_TRASH: fm_delete(w, s, in_trash_dir(w)); break;
        case FA_RESTORE: ctx_run(w, s, MA_RESTORE); break;
        case FA_BACK:  fm_back(w, false); break;
        case FA_FWD:   fm_back(w, true); break;
        case FA_UP:    fm_up(w); break;
        case FA_CRUMB: if ((u32)h->arg < s->ncrumb) fm_go(w, vfs_resolve_path(s->crumb[h->arg].path), true); break;
        case FA_PATH:
            if (!s->path_edit) { s->path_edit = true; s->path_fresh = true; node_path(w->fm_dir, s->path_buf); s->path_len = (u32)kstrlen(s->path_buf); }
            break;
        case FA_SEARCH: s->search_focus = true; break;
        case FA_SEARCH_STOP:
            if (h->arg == 1 && s->srch) { s->srch->running = false; s->srch->done = true; }
            else search_stop(s);
            break;
        case FA_VIEW:  s->grid = h->arg == 0; w->scroll = 0; break;
        case FA_RUN:   if (w->fm_sel < w->fm_dir->child_count) fm_run_node(w->fm_dir->children[w->fm_sel]); break;
        case FA_MENU_FOLDER: fm_begin_input(w, FM_MODE_NEWFOLD); break;
        case FA_MENU_FILE:   fm_begin_input(w, FM_MODE_NEWFILE); break;
        case FA_EMPTY_TRASH: ftrash_empty(); sel_clear(w, s); break;
        case FA_JOB_STOP: fjob_cancel(); break;
        case FA_PREVIEW_CLOSE: s->preview = false; break;
        case FA_SHEET_OK:    fm_commit_input(w); break;
        case FA_SHEET_CANCEL: w->tab = FM_MODE_BROWSE; w->input_len = 0; w->input_buf[0] = '\0'; break;
        default: break;
        }
        return;
    }
    s->ctx = false;
    s->search_focus = false;
    s->path_edit = false;
    if (w->tab == FM_MODE_BROWSE && !keyboard_ctrl_held()) sel_clear(w, s);
}

/* Right-click: the item under the pointer joins the selection, then the menu. */
void app_files_rclick(window_t *w, i32 x, i32 y) {
    fstate_t *s = fst(w);
    if (!s || w->tab != FM_MODE_BROWSE) return;
    s->search_focus = false; s->path_edit = false;
    for (u32 i = s->nhits; i-- > 0;) {
        const fhit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act == FA_CTX) return;
        if (h->act == FA_ITEM && (u32)h->arg < w->fm_dir->child_count) {
            if (!is_sel(w, s, (u32)h->arg)) sel_only(w, s, (u32)h->arg); else w->fm_sel = (u32)h->arg;
            ctx_open_items(w, s, x, y);
            return;
        }
        if ((h->act == FA_PLACE) && (u32)h->arg < s->nplace) { ctx_open_path(s, s->place[h->arg], false, x, y); return; }
        if (h->act == FA_RESULT && s->srch && (u32)h->arg < s->srch->nhits) { s->rsel = (u32)h->arg; ctx_open_path(s, s->srch->hit[h->arg].path, true, x, y); return; }
        break;
    }
    rect_t cr = wm_client_rect(w);
    if (x < cr.x + TK_SIDE_W || s->search_len) { s->ctx = false; return; }
    sel_clear(w, s);
    ctx_open_items(w, s, x, y);
}

/* -- Keys ------------------------------------------------------------------------------------ */
static void fm_move(window_t *w, fstate_t *s, i32 delta, bool extend) {
    if (!s->nvis) return;
    i32 cur = -1;
    for (u32 k = 0; k < s->nvis; k++) if (s->vis[k] == w->fm_sel) cur = (i32)k;
    if (cur < 0) { sel_only(w, s, s->vis[0]); w->scroll = 0; return; }
    i32 nxt = cur + delta;
    if (nxt < 0) nxt = 0;
    if (nxt >= (i32)s->nvis) nxt = (i32)s->nvis - 1;
    if (extend) { u32 a = w->fm_sel; sel_add(s, s->vis[nxt]); w->fm_sel = s->vis[nxt]; (void)a; }
    else sel_only(w, s, s->vis[nxt]);
    i32 cols = s->cols > 0 ? s->cols : 1;
    u32 row = (u32)nxt / (u32)cols;
    if (row < w->scroll) w->scroll = row;
    else {
        rect_t cr = wm_client_rect(w);
        i32 per = s->grid ? (cr.h - TK_TBAR_H - TK_SBAR_H - 14) / 104 : (cr.h - TK_TBAR_H - TK_SBAR_H - 34) / TK_ROW_H;
        if (per < 1) per = 1;
        if (row >= w->scroll + (u32)per) w->scroll = row - (u32)per + 1;
    }
}

static void type_ahead(window_t *w, fstate_t *s, char c) {
    u32 now = timer_ms();
    if ((u32)(now - s->ahead_ms) > 900u) s->ahead_len = 0;
    s->ahead_ms = now;
    if (s->ahead_len + 1 < sizeof s->ahead) { s->ahead[s->ahead_len++] = c; s->ahead[s->ahead_len] = '\0'; }
    u32 start = 0;
    for (u32 k = 0; k < s->nvis; k++) if (s->vis[k] == w->fm_sel) start = s->ahead_len == 1 ? k + 1 : k;
    for (u32 t = 0; t < s->nvis; t++) {
        u32 k = (start + t) % s->nvis;
        const char *nm = w->fm_dir->children[s->vis[k]]->name;
        u32 i = 0;
        while (i < s->ahead_len && nm[i] && (nm[i] | 0x20) == (s->ahead[i] | 0x20)) i++;
        if (i == s->ahead_len) {
            i32 d = 0;
            i32 cur = -1;
            for (u32 q = 0; q < s->nvis; q++) if (s->vis[q] == w->fm_sel) cur = (i32)q;
            if (cur < 0) { sel_only(w, s, s->vis[0]); cur = 0; }
            d = (i32)k - cur;
            fm_move(w, s, d, false);
            return;
        }
    }
}

static void refresh(window_t *w) {
    if (w->fm_dir && w->fm_dir->inode_num) w->fm_dir->children_loaded = false;
    char p[FS_PATH_MAX]; node_path(w->fm_dir, p);
    fs_node_t *d = vfs_resolve_path(p);
    if (d) w->fm_dir = d;
    files_touch();
}

void app_files_key(window_t *w, char c) {
    fstate_t *s = fst(w);
    if (!w->fm_dir || !s) return;
    u8 k = (u8)c;
    if (w->tab != FM_MODE_BROWSE) {
        if (c == '\n') fm_commit_input(w);
        else if (c == 0x1B) { w->tab = FM_MODE_BROWSE; w->input_buf[0] = '\0'; w->input_len = 0; }
        else if (w->tab == FM_MODE_CONFIRM) {}
        else if (c == '\b') { if (w->input_len > 0) { w->input_len--; w->input_buf[w->input_len] = '\0'; } }
        else if (w->input_len < 63 && c >= 32 && c < 127) { w->input_buf[w->input_len++] = c; w->input_buf[w->input_len] = '\0'; }
        return;
    }
    if (s->ctx) {
        if (c == 0x1B) { s->ctx = false; return; }
        if (k == KEY_NAV_DOWN) { s->ctx_hi = (s->ctx_hi + 1) % (i32)s->ctx_n; return; }
        if (k == KEY_NAV_UP) { s->ctx_hi = s->ctx_hi <= 0 ? (i32)s->ctx_n - 1 : s->ctx_hi - 1; return; }
        if (c == '\n' && s->ctx_hi >= 0) { ctx_run(w, s, s->ctx_item[s->ctx_hi].act); return; }
        s->ctx = false;
    }
    if (s->path_edit) {
        if (c == 0x1B) { s->path_edit = false; return; }
        if (c == '\n') {
            char home[64], cur[FS_PATH_MAX], out[FS_PATH_MAX];
            app_home_path(home); node_path(w->fm_dir, cur);
            s->path_edit = false;
            fs_node_t *d = fp_resolve(cur, home, s->path_buf, out, sizeof out) ? vfs_resolve_path(out) : NULL;
            if (d && d->type == FS_DIR) fm_go(w, d, true);
            else if (d) { fm_go(w, d->parent, true); for (u32 i = 0; i < d->parent->child_count; i++) if (d->parent->children[i] == d) sel_only(w, s, i); }
            else notify_push("Files", "There is no folder at that path", g_theme->warning);
            return;
        }
        if (s->path_fresh && (c == '\b' || (c >= 32 && c < 127))) {      /* replace the selected path */
            s->path_fresh = false; s->path_len = 0; s->path_buf[0] = '\0';
            if (c == '\b') return;
        }
        if (c == '\b') { if (s->path_len) s->path_buf[--s->path_len] = '\0'; return; }
        if (c >= 32 && c < 127 && s->path_len + 1 < sizeof s->path_buf) { s->path_buf[s->path_len++] = c; s->path_buf[s->path_len] = '\0'; }
        return;
    }
    if (c == 0x06) { s->search_focus = true; return; }                      /* Ctrl+F */
    if (c == 0x0C) { s->path_edit = true; s->path_fresh = true; node_path(w->fm_dir, s->path_buf); s->path_len = (u32)kstrlen(s->path_buf); return; }   /* Ctrl+L */
    if (c == 0x14) { tab_new(w, s, NULL); return; }                         /* Ctrl+T */
    if (c == 0x17) { tab_close(w, s, s->ctab); return; }                     /* Ctrl+W */
    if (c == '\t' && keyboard_ctrl_held()) {                                 /* Ctrl+Tab, Ctrl+Shift+Tab */
        if (s->ntab > 1) tab_show(w, s, keyboard_shift_held() ? (s->ctab + s->ntab - 1) % s->ntab : (s->ctab + 1) % s->ntab);
        return;
    }
    if (s->search_focus) {
        if (c == 0x1B) { search_stop(s); return; }
        if (c == '\n' || k == KEY_NAV_DOWN) { s->search_focus = false; return; }
        if (c == '\b') { if (s->search_len) s->search[--s->search_len] = '\0'; return; }
        if (c >= 32 && c < 127) {
            if (s->search_len + 1 < sizeof s->search) { s->search[s->search_len++] = c; s->search[s->search_len] = '\0'; }
            return;
        }
    }
    if (s->search_len) {                                                     /* keys in the results */
        u32 n = s->srch ? s->srch->nhits : 0;
        if (c == 0x1B) { search_stop(s); return; }
        if (k == KEY_NAV_DOWN) { if (s->rsel + 1 < n) s->rsel++; return; }
        if (k == KEY_NAV_UP) { if (s->rsel) s->rsel--; else s->search_focus = true; return; }
        if (c == '\n' && s->rsel < n) { fs_node_t *f = vfs_resolve_path(s->srch->hit[s->rsel].path); if (f) fm_open_node(w, f); return; }
        if (c == '\b') { s->search_focus = true; if (s->search_len) s->search[--s->search_len] = '\0'; return; }
        if (c >= 32 && c < 127 && !keyboard_ctrl_held()) { s->search_focus = true; app_files_key(w, c); return; }
        return;
    }
    if (c == 0x1B) { if (sel_count(w, s)) sel_clear(w, s); return; }
    u32 cnt = w->fm_dir->child_count;
    i32 cols = s->grid && s->cols > 0 ? s->cols : 1;
    bool alt = keyboard_alt_held(), shift = keyboard_shift_held();
    switch (k) {
    case KEY_NAV_UP:    if (alt) fm_up(w); else fm_move(w, s, -cols, shift); return;
    case KEY_NAV_DOWN:  if (alt) { if (w->fm_sel < cnt && w->fm_dir->children[w->fm_sel]->type == FS_DIR) fm_open(w, w->fm_sel); } else fm_move(w, s, cols, shift); return;
    case KEY_NAV_LEFT:  if (alt) fm_back(w, false); else if (s->grid) fm_move(w, s, -1, shift); return;
    case KEY_NAV_RIGHT: if (alt) fm_back(w, true); else if (s->grid) fm_move(w, s, 1, shift); return;
    case KEY_NAV_HOME:  fm_move(w, s, -1000, shift); return;
    case KEY_NAV_END:   fm_move(w, s, 1000, shift); return;
    case KEY_NAV_PGUP:  fm_move(w, s, -cols * 4, shift); return;
    case KEY_NAV_PGDN:  fm_move(w, s, cols * 4, shift); return;
    case KEY_NAV_DELETE: fm_delete(w, s, shift || in_trash_dir(w)); return;
    default: break;
    }
    switch (c) {
    case '\n': {
        static fs_node_t *src[FO_MAXSRC]; u32 n = sel_nodes(w, s, src, FO_MAXSRC);
        if (n == 1) fm_open_node(w, src[0]);
        else for (u32 i = 0; i < n; i++) if (src[i]->type == FS_FILE) fm_open_node(w, src[i]);
        return;
    }
    case '\b': fm_up(w); return;
    case ' ':  s->preview = !s->preview; return;
    case 0x01: sel_all(w, s); return;                                         /* Ctrl+A */
    case 0x03: fm_copy_sel(w, s, false); return;                              /* Ctrl+C */
    case 0x18: fm_copy_sel(w, s, true); return;                               /* Ctrl+X */
    case 0x16: fm_paste(w, NULL); return;                                     /* Ctrl+V */
    case 0x1A: if (fundo_available()) fundo_run(); return;                    /* Ctrl+Z */
    case 0x0E: if (!in_trash_dir(w)) fm_begin_input(w, FM_MODE_NEWFOLD); return;   /* Ctrl+N */
    case 0x12: if (w->fm_sel < cnt && sel_count(w, s) <= 1) fm_begin_input(w, FM_MODE_RENAME); return;   /* Ctrl+R */
    case 0x0F: if (w->fm_sel < cnt && w->fm_dir->children[w->fm_sel]->type == FS_FILE) { char op[FS_PATH_MAX]; node_path(w->fm_dir->children[w->fm_sel], op); fassoc_chooser_open(op); } return;  /* Ctrl+O */
    case 0x04: fassoc_defaults_toggle(); return;                              /* Ctrl+D: default apps */
    default: break;
    }
    if (c > 32 && c < 127 && !keyboard_ctrl_held()) type_ahead(w, s, c);
}

/* Once a frame: the job queue, searches, and the F-keys (which reach us only
 * as key state, not as characters). True when something needs drawing. */
bool app_files_tick(void) {
    bool busy = fjob_tick();
    static u32 last_pct = 0xFFFFFFFFu, last_ms;
    bool draw = false;
    if (busy) {
        fjob_view_t v; fjob_view(&v);
        if (v.pct != last_pct || (u32)(timer_ms() - last_ms) > 150u) { draw = true; last_pct = v.pct; last_ms = timer_ms(); }
    } else if (last_pct != 0xFFFFFFFFu) { draw = true; last_pct = 0xFFFFFFFFu; }
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->app != APP_FILES || !w->app_state) continue;
        fstate_t *s = (fstate_t *)w->app_state;
        if (s->search_len && s->srch && s->srch->running) { fsearch_step(s->srch, 256u * 1024u); draw = true; }
        bool f2 = false, f5 = false;
        if (w->focused) { f2 = keyboard_key_held(0x3C); f5 = keyboard_key_held(0x3F); }
        if (f2 && !s->f2_down && w->tab == FM_MODE_BROWSE && w->fm_dir && w->fm_sel < w->fm_dir->child_count && sel_count(w, s) <= 1) { fm_begin_input(w, FM_MODE_RENAME); draw = true; }
        if (f5 && !s->f5_down) { refresh(w); draw = true; }
        s->f2_down = f2; s->f5_down = f5;
    }
    return draw;
}

/* -- Drag and drop target ------------------------------------------------------
 * Files and folders dropped here are moved into the folder under the pointer
 * (or this folder); hold Ctrl to copy instead. Text becomes a new .txt file. */
bool app_files_drop(window_t *w, const dnd_payload_t *p, i32 x, i32 y) {
    fstate_t *s = fst(w);
    if (!s || !w->fm_dir) return false;
    fs_node_t *dest = w->fm_dir;
    for (u32 i = s->nhits; i-- > 0;) {
        const fhit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act == FA_ITEM && (u32)h->arg < w->fm_dir->child_count && w->fm_dir->children[h->arg]->type == FS_DIR)
            dest = w->fm_dir->children[h->arg];
        if (h->act == FA_PLACE && (u32)h->arg < s->nplace) { fs_node_t *d = vfs_resolve_path(s->place[h->arg]); if (d && d->type == FS_DIR) dest = d; }
        break;
    }
    if (p->type == DND_FILE) {
        fs_node_t *src = vfs_resolve_path(p->data);
        if (!src) return false;
        if (src == dest) return false;
        if (src->parent == dest) { notify_push("Files", "Already in that folder", g_theme->muted); return true; }
        static fs_node_t *all[FO_MAXSRC]; u32 n = 1; all[0] = src;
        if (p->more) {
            n = 0;
            for (const char *q = p->more; *q && n < FO_MAXSRC;) {
                char path[FS_PATH_MAX]; u32 k = 0;
                while (q[k] && q[k] != '\n') { if (k < sizeof path - 1) path[k] = q[k]; k++; }
                path[k < sizeof path - 1 ? k : sizeof path - 1] = 0; q += k; if (*q) q++;
                fs_node_t *f = vfs_resolve_path(path);
                if (f && f != dest) all[n++] = f;
            }
        }
        return n && fjob_start(keyboard_ctrl_held() ? FO_COPY : FO_MOVE, all, n, dest);
    }
    if (p->type == DND_TEXT && p->data) {
        char nm[40]; kstrcpy(nm, "Dropped text.txt");
        for (u32 n = 2; vfs_find(dest, nm) && n < 99; n++) ksprintf(nm, "Dropped text (%u).txt", n);
        fs_node_t *nf = vfs_mkfile(dest, nm);
        if (nf && vfs_write(nf, p->data, p->len) >= 0) { notify_push("Files", "Saved dropped text", g_theme->success); files_touch(); return true; }
        return false;
    }
    return false;
}

/* For the session file: show this folder again after sign-in. */
bool app_files_open_dir(window_t *w, const char *path) {
    fs_node_t *d = path ? vfs_resolve_path(path) : NULL;
    if (!d || d->type != FS_DIR) return false;
    fm_go(w, d, false);
    return true;
}

/* Open a Files window on a folder (Settings > Storage "Show in Files"). */
window_t *app_files_open_path(const char *path) {
    window_t *w = wm_open_new(APP_FILES, "Files", 170, 80, 880, 560);
    if (!w) w = wm_open(APP_FILES, "Files", 170, 80, 880, 560);
    if (w) app_files_open_dir(w, path);
    return w;
}
#ifdef CAREOS_QA_WL
bool app_files_qa_at(window_t *w, u32 nth, rect_t *r) {      /* where the nth file of what it shows was drawn */
    fstate_t *s = fst(w); u32 k = 0;
    for (u32 i = 0; s && w->fm_dir && i < s->nhits; i++)
        if (s->hits[i].act == FA_ITEM && w->fm_dir->children[s->hits[i].arg]->type == FS_FILE && k++ == nth) { *r = s->hits[i].r; return true; }
    return false;
}
#endif
