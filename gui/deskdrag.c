/* CareOS gui/deskdrag.c -- see deskdrag.h. */
#include "deskdrag.h"
#include "canvas.h"
#include "ctxmenu.h"
#include "ui.h"
#include "fassoc.h"
#include "../apps/apps_common.h"
#include "../apps/settings_index.h"

#include "webopen.h"
const char *shell_app_name(app_id_t app);                /* gui/taskbar.c */
void app_home_path(char *out);

#define DD_SLOP 5            /* pixels before a press becomes a drag */
#define DD_MIN_W 240         /* a box smaller than this is a click (right) */
#define DD_MIN_H 160

enum { DD_IDLE, DD_LPEND, DD_LBOX, DD_RPEND, DD_RBOX };
static int    s_st;
static i32    s_x0, s_y0, s_x1, s_y1;        /* screen */
static rect_t s_open_world;                  /* the box a picked app fills */

bool deskdrag_active(void) { return s_st != DD_IDLE; }

static rect_t box_screen(void) {
    i32 x0 = s_x0 < s_x1 ? s_x0 : s_x1, x1 = s_x0 < s_x1 ? s_x1 : s_x0;
    i32 y0 = s_y0 < s_y1 ? s_y0 : s_y1, y1 = s_y0 < s_y1 ? s_y1 : s_y0;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static bool overlaps(rect_t a, rect_t b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* -- Selection ------------------------------------------------------------ */
void deskdrag_select_none(void) {
    bool any = false;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->selected) { w->selected = false; any = true; }
    }
    if (any) gui_damage_full();
}
u32 deskdrag_selected(void) {
    u32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->active && w->selected) n++;
    }
    return n;
}
static void select_in(rect_t screen) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w->active) continue;
        bool in = !w->minimized && wm_shown(w) && overlaps(canvas_rect(w->rect), screen);
        if (w->selected != in) { w->selected = in; gui_damage_full(); }
    }
}
static void select_all_shown(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->active && !w->minimized && wm_shown(w)) w->selected = true;
    }
    gui_damage_full();
}

/* -- New files on the desktop -------------------------------------------- */
/* ~/Desktop, made when missing. */
static fs_node_t *desktop_dir(char *path_out) {
    char home[64]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) return NULL;
    fs_node_t *d = vfs_find(h, "Desktop");
    if (!d) d = vfs_mkdir(h, "Desktop");
    if (path_out) { kstrcpy(path_out, home); kstrcat(path_out, "/Desktop"); }
    return d;
}
/* "base.ext", or "base 2.ext", ... : the first name not taken in dir. */
static void free_name(fs_node_t *dir, const char *base, const char *ext, char *out) {
    for (u32 n = 1; n < 100; n++) {
        kstrcpy(out, base);
        if (n > 1) { char num[12]; kutoa(n, num, 10); kstrcat(out, " "); kstrcat(out, num); }
        kstrcat(out, ext);
        if (!vfs_find(dir, out)) return;
    }
}
static void reveal_in_files(fs_node_t *dir, fs_node_t *n) {
    shell_launch(APP_FILES, shell_app_name(APP_FILES));
    window_t *w = wm_find_app(APP_FILES);
    if (!w || !dir) return;
    w->fm_dir = dir; w->fm_sel = 0;
    for (u32 i = 0; i < dir->child_count; i++) if (dir->children[i] == n) { w->fm_sel = i; break; }
    wm_touch(w);
}
static void new_folder(void) {
    char path[96]; fs_node_t *d = desktop_dir(path);
    if (!d) { notify_push("Desktop", "Couldn't reach your Desktop folder", g_theme->error); return; }
    char name[48]; free_name(d, "New folder", "", name);
    fs_node_t *n = vfs_mkdir(d, name);
    if (!n) { notify_push("Desktop", "Couldn't make the folder", g_theme->error); return; }
    reveal_in_files(d, n);
    notify_push("New folder", name, g_theme->accent);
}
static void new_text_file(void) {
    char path[96]; fs_node_t *d = desktop_dir(path);
    if (!d) { notify_push("Desktop", "Couldn't reach your Desktop folder", g_theme->error); return; }
    char name[48]; free_name(d, "New text file", ".txt", name);
    fs_node_t *n = vfs_mkfile(d, name);
    if (!n) { notify_push("Desktop", "Couldn't make the file", g_theme->error); return; }
    kstrcat(path, "/"); kstrcat(path, name);
    if (!fassoc_open(path)) reveal_in_files(d, n);
}
static void new_note(void) {
    shell_launch(APP_NOTES, shell_app_name(APP_NOTES));
    window_t *w = wm_find_app(APP_NOTES);
    if (w) wm_handle_key(0x0E, w);                            /* Ctrl+N: a new note */
}

/* -- The desktop menu ----------------------------------------------------- */
enum {
    DM_NEW_FOLDER = 1, DM_NEW_TEXT, DM_NEW_NOTE, DM_BACKGROUND, DM_TERMINAL, DM_ARRANGE,
    DM_SEE_ALL, DM_SELECT_ALL, DM_DISPLAY
};
static const cm_item_t NEW_ITEMS[] = {
    { "Folder",    NULL, UI_GLYPH_FOLDER, DM_NEW_FOLDER, 0, 0, 0 },
    { "Text file", NULL, UI_GLYPH_DOC,    DM_NEW_TEXT,   0, 0, 0 },
    { "Note",      NULL, UI_GLYPH_EDIT,   DM_NEW_NOTE,   0, 0, 0 },
};

static void open_settings_appearance(void) {
    shell_launch(APP_SETTINGS, shell_app_name(APP_SETTINGS));
    window_t *w = wm_find_app(APP_SETTINGS);
    if (w) { w->settings_tab = SET_APPEARANCE; w->scroll = 0; w->input_buf[0] = 0; w->input_len = 0; wm_touch(w); }
}

static void desk_pick(void *ctx, u16 id) {
    (void)ctx;
    switch (id) {
    case DM_NEW_FOLDER: new_folder(); break;
    case DM_NEW_TEXT:   new_text_file(); break;
    case DM_NEW_NOTE:   new_note(); break;
    case DM_BACKGROUND: open_settings_appearance(); break;
    case DM_DISPLAY:    open_settings_appearance(); break;
    case DM_TERMINAL:   shell_launch(APP_TERMINAL, shell_app_name(APP_TERMINAL)); break;
    case DM_ARRANGE:    if (canvas_on()) canvas_tidy(); else wm_tile_all(); break;
    case DM_SEE_ALL:    canvas_see_all(); break;
    case DM_SELECT_ALL: select_all_shown(); break;
    default: break;
    }
    gui_damage_full();
}

static void desk_menu(i32 x, i32 y) {
    cm_item_t it[8]; u32 n = 0;
    it[n++] = (cm_item_t){ "New",               NULL, UI_GLYPH_PLUS,    0, CM_SUB, 3, NEW_ITEMS };
    it[n++] = (cm_item_t){ "Change background", NULL, UI_GLYPH_PALETTE, DM_BACKGROUND, CM_SEP, 0, 0 };
    it[n++] = (cm_item_t){ "Open Terminal",     NULL, UI_GLYPH_TERM,    DM_TERMINAL, 0, 0, 0 };
    it[n++] = (cm_item_t){ canvas_on() ? "Tidy up windows" : "Arrange windows", NULL, UI_GLYPH_ARRANGE, DM_ARRANGE, CM_SEP, 0, 0 };
    if (canvas_on()) it[n++] = (cm_item_t){ "Show everything", NULL, UI_GLYPH_OVERVIEW, DM_SEE_ALL, 0, 0, 0 };
    it[n++] = (cm_item_t){ "Select all windows", "drag", UI_GLYPH_GRID, DM_SELECT_ALL, 0, 0, 0 };
    it[n++] = (cm_item_t){ "Display settings",   NULL,   UI_GLYPH_DISPLAY, DM_DISPLAY, CM_SEP, 0, 0 };
    ctxmenu_open(x, y, it, n, desk_pick, NULL);
}

/* -- Open an app in a drawn box ------------------------------------------ */
static const struct { app_id_t app; ui_glyph_t g; } PICK[] = {
    { APP_TERMINAL, UI_GLYPH_TERM },  { APP_FILES,    UI_GLYPH_FOLDER }, { APP_NOTES,    UI_GLYPH_EDIT },
    { APP_BROWSER,  UI_GLYPH_GLOBE }, { APP_EDITOR,   UI_GLYPH_CODE },   { APP_CALC,     UI_GLYPH_CALC },
    { APP_CLOCK,    UI_GLYPH_CLOCK }, { APP_CALENDAR, UI_GLYPH_CALENDAR }, { APP_PHOTOS, UI_GLYPH_IMAGE },
    { APP_PAINT,    UI_GLYPH_PALETTE }, { APP_SYSMON, UI_GLYPH_CPU },    { APP_SETTINGS, UI_GLYPH_SLIDERS },
};
#define NPICK ((u32)(sizeof PICK / sizeof PICK[0]))

static void pick_app(void *ctx, u16 id) {
    (void)ctx;
    if (!id || id > NPICK) return;
    app_id_t app = PICK[id - 1].app;
    if (app == APP_BROWSER && webopen_is_firefox()) { webopen(""); return; }     /* it brings its own size */
    rect_t r = s_open_world;
    window_t *w = wm_open_new(app, shell_app_name(app), r.x, r.y, r.w, r.h);
    if (!w) return;
    /* An app that keeps one window comes back where it was: move it into the box. */
    if (w->rect.x != r.x || w->rect.y != r.y || w->rect.w != r.w || w->rect.h != r.h) {
        i32 mnw, mnh; app_min_size(app, &mnw, &mnh);
        if (r.w < mnw) r.w = mnw;
        if (r.h < mnh) r.h = mnh;
        wm_damage_window(w);
        w->maximized = false;
        w->rect = w->target_rect = r;
        w->animating = false;
        wm_touch(w);
    }
    wm_focus(w);
    gui_damage_full();
}

static void app_menu(i32 x, i32 y) {
    cm_item_t it[NPICK];
    for (u32 i = 0; i < NPICK; i++)
        it[i] = (cm_item_t){ shell_app_name(PICK[i].app), NULL, PICK[i].g, (u16)(i + 1), 0, 0, 0 };
    ctxmenu_open(x, y, it, NPICK, pick_app, NULL);
}

/* -- Events --------------------------------------------------------------- */
void deskdrag_press(const mouse_t *m) {
    if (m->left_clicked) { s_st = DD_LPEND; }
    else if (m->right_clicked) { s_st = DD_RPEND; }
    else return;
    s_x0 = s_x1 = m->x; s_y0 = s_y1 = m->y;
}

bool deskdrag_handle_mouse(mouse_t *m) {
    if (s_st == DD_IDLE) return false;
    bool left = s_st == DD_LPEND || s_st == DD_LBOX;
    s_x1 = m->x; s_y1 = m->y;
    if ((s_st == DD_LPEND || s_st == DD_RPEND) && (kabs(s_x1 - s_x0) > DD_SLOP || kabs(s_y1 - s_y0) > DD_SLOP)) {
        s_st = left ? DD_LBOX : DD_RBOX;
        if (left && !keyboard_shift_held() && !keyboard_ctrl_held()) deskdrag_select_none();
    }
    if (s_st == DD_LBOX || s_st == DD_RBOX) {
        gui_damage_full();
        if (s_st == DD_LBOX) select_in(box_screen());
    }
    bool released = left ? (m->left_released || !m->left) : (m->right_released || !m->right);
    if (!released) return s_st == DD_LBOX || s_st == DD_RBOX || s_st == DD_RPEND;
    int st = s_st;
    s_st = DD_IDLE;
    gui_damage_full();
    switch (st) {
    case DD_LPEND: deskdrag_select_none(); return false;     /* a plain click: the desktop has it */
    case DD_LBOX:  return true;
    case DD_RPEND: desk_menu(m->x, m->y); return true;
    case DD_RBOX: {
        rect_t b = box_screen();
        if (b.w < DD_MIN_W / 2 || b.h < DD_MIN_H / 2) { desk_menu(m->x, m->y); return true; }
        s_open_world = canvas_unrect(b);
        app_menu(m->x, m->y);
        return true;
    }
    }
    return false;
}

/* -- Drawing -------------------------------------------------------------- */
void deskdrag_draw(void) {
    u32 ac = g_theme->accent;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w->active || !w->selected || w->minimized || !wm_shown(w)) continue;
        rect_t r = canvas_rect(w->rect);
        gfx_rect_rounded_outline(r.x - 4, r.y - 4, r.w + 8, r.h + 8, TK_R_WINDOW + 4, ac);
        gfx_rect_rounded_outline(r.x - 3, r.y - 3, r.w + 6, r.h + 6, TK_R_WINDOW + 3, ac);
    }
    if (s_st != DD_LBOX && s_st != DD_RBOX) return;
    rect_t b = box_screen();
    gfx_rect_blend(b.x, b.y, b.w, b.h, ac, s_st == DD_RBOX ? 34 : 26);
    gfx_rect_rounded_outline(b.x, b.y, b.w, b.h, TK_R(6), ac);
    if (s_st == DD_RBOX && b.w > 120 && b.h > 40) {                /* what it will be: the size */
        rect_t wr = canvas_unrect(b);
        char t[32], n[12];
        kutoa((u32)wr.w, t, 10); kstrcat(t, " x "); kutoa((u32)wr.h, n, 10); kstrcat(t, n);
        i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 1, FONT_W_BOLD) + 20;
        i32 px = b.x + (b.w - tw) / 2, py = b.y + (b.h - 28) / 2;
        gfx_rect_rounded(px, py, tw, 28, TK_R(14), g_theme->pop);
        gfx_str_role(px + 10, gfx_role_label_y(py, 28, FONT_ROLE_UI, 1, FONT_W_BOLD), t, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
}
