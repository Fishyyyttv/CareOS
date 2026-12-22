/* =============================================================================
 * CareOS gui/fassoc_ui.c -- "Open with" chooser and "Default apps" overlay
 * Both are modal overlays driven from gui_run() like the clipboard popup.
 * ============================================================================= */
#include "fassoc.h"
#include "ui.h"
#include "careshell.h"
#include "webopen.h"
#include "wl/wl_apps.h"

enum { UI_NONE = 0, UI_CHOOSER, UI_DEFAULTS };

static int   s_mode = UI_NONE;
static char  s_path[FS_PATH_MAX];
static char  s_name[FS_NAME_MAX];
static app_id_t s_cand[8];
static u32   s_ncand = 0;
static u32   s_sel = 0, s_scroll = 0;
static bool  s_always = false;

#define DEF_ROWS 9

bool fassoc_ui_visible(void) { return s_mode != UI_NONE; }

static const char *app_name(app_id_t a) { return a == APP_BROWSER ? wl_prog_name(webopen_firefox()) : fassoc_app_name(a); }     /* only Firefox opens files */
static const char *ext_in(const char *name) {
    const char *d = kstrrchr(name, '.');
    return (d && d[1]) ? d + 1 : NULL;
}

void fassoc_chooser_open(const char *path) {
    if (!path || !path[0]) return;
    kstrncpy(s_path, path, sizeof s_path - 1); s_path[sizeof s_path - 1] = '\0';
    const char *b = kstrrchr(s_path, '/');
    kstrncpy(s_name, b ? b + 1 : s_path, sizeof s_name - 1); s_name[sizeof s_name - 1] = '\0';
    s_ncand = fassoc_handlers(s_name, s_cand, 8);
    static const app_id_t generic[] = { APP_EDITOR, APP_NOTES, APP_PHOTOS, APP_TERMINAL };
    bool known = s_ncand > 0;
    for (u32 g = 0; g < 4 && !known; g++) s_cand[s_ncand++] = generic[g];
    s_sel = 0; s_always = false; s_mode = UI_CHOOSER;
}

void fassoc_defaults_toggle(void) {
    if (s_mode == UI_DEFAULTS) { s_mode = UI_NONE; return; }
    s_mode = UI_DEFAULTS; s_sel = 0; s_scroll = 0;
}

/* -- Geometry -------------------------------------------------------------- */
static rect_t panel(void) {
    i32 w = s_mode == UI_CHOOSER ? 420 : 560;
    if (w > (i32)SCREEN_W - 32) w = (i32)SCREEN_W - 32;
    i32 h;
    if (s_mode == UI_CHOOSER) h = 96 + (i32)s_ncand * 46 + 44;
    else h = 96 + DEF_ROWS * 38 + 36;
    i32 x = ((i32)SCREEN_W - w) / 2;
    rect_t f = shell_free();
    i32 y = f.y + (f.h - h) / 2;
    if (y < TOPBAR_H + 8) y = TOPBAR_H + 8;
    return rect_make(x, y, w, h);
}
static rect_t crow(rect_t p, u32 i) { return rect_make(p.x + 12, p.y + 84 + (i32)i * 46, p.w - 24, 42); }
static rect_t drow(rect_t p, u32 v) { return rect_make(p.x + 12, p.y + 74 + (i32)v * 38, p.w - 24, 34); }
static rect_t always_rect(rect_t p) { return rect_make(p.x + 14, p.y + p.h - 40, p.w - 28, 30); }

/* -- Actions --------------------------------------------------------------- */
static void chooser_launch(u32 i) {
    if (i >= s_ncand) return;
    app_id_t a = s_cand[i];
    if (s_always) {
        const char *e = ext_in(s_name);
        if (e) { fassoc_register(e, NULL, NULL, a); fassoc_set_default(e, a); }
    }
    s_mode = UI_NONE;
    if (!fassoc_open_with(s_path, a)) notify_push("Open with", "That app can't open this file", COL_YELLOW);
}

static void defaults_cycle(u32 ti, bool reset) {
    const char *ext, *mime, *label; app_id_t def;
    if (!fassoc_type_at(ti, &ext, &mime, &label, &def)) return;
    char probe[16]; kstrcpy(probe, "x."); kstrncpy(probe + 2, ext, 8);
    app_id_t hs[FASSOC_MAX_HANDLERS];
    u32 n = fassoc_handlers(probe, hs, FASSOC_MAX_HANDLERS);
    if (!n) return;
    if (reset) { fassoc_set_default(ext, APP_NONE); return; }
    u32 cur = 0;
    for (u32 k = 0; k < n; k++) if (hs[k] == def) cur = k;
    fassoc_set_default(ext, hs[(cur + 1) % n]);
}

void fassoc_ui_handle_key(char c) {
    u8 k = (u8)c;
    if (c == 0x1B) { s_mode = UI_NONE; return; }
    if (s_mode == UI_CHOOSER) {
        if (k == KEY_NAV_UP)        { if (s_sel) s_sel--; }
        else if (k == KEY_NAV_DOWN) { if (s_sel + 1 < s_ncand) s_sel++; }
        else if (c == 'a' || c == 'A') s_always = !s_always;
        else if (c == '\n' || c == '\r') chooser_launch(s_sel);
        else if (c >= '1' && c <= '8') chooser_launch((u32)(c - '1'));
    } else if (s_mode == UI_DEFAULTS) {
        u32 n = fassoc_type_count();
        if (k == KEY_NAV_UP)        { if (s_sel) s_sel--; }
        else if (k == KEY_NAV_DOWN) { if (s_sel + 1 < n) s_sel++; }
        else if (c == '\n' || c == ' ') defaults_cycle(s_sel, false);
        else if (c == 'r' || c == 'R') defaults_cycle(s_sel, true);
        if (s_sel < s_scroll) s_scroll = s_sel;
        if (s_sel >= s_scroll + DEF_ROWS) s_scroll = s_sel - DEF_ROWS + 1;
    }
}

bool fassoc_ui_handle_mouse(mouse_t *m) {
    if (s_mode == UI_NONE) return false;
    rect_t p = panel();
    if (s_mode == UI_CHOOSER) {
        for (u32 i = 0; i < s_ncand; i++) if (rect_contains(crow(p, i), m->x, m->y)) s_sel = i;
        if (m->left_clicked) {
            if (!rect_contains(p, m->x, m->y)) { s_mode = UI_NONE; return true; }
            if (rect_contains(always_rect(p), m->x, m->y)) { s_always = !s_always; return true; }
            for (u32 i = 0; i < s_ncand; i++) if (rect_contains(crow(p, i), m->x, m->y)) { chooser_launch(i); return true; }
        }
    } else {
        u32 n = fassoc_type_count();
        if (m->scroll_delta) {
            if (m->scroll_delta < 0 && s_scroll + DEF_ROWS < n) s_scroll++;
            else if (m->scroll_delta > 0 && s_scroll > 0) s_scroll--;
        }
        for (u32 v = 0; v < DEF_ROWS && s_scroll + v < n; v++)
            if (rect_contains(drow(p, v), m->x, m->y)) s_sel = s_scroll + v;
        if (m->left_clicked) {
            if (!rect_contains(p, m->x, m->y)) { s_mode = UI_NONE; return true; }
            for (u32 v = 0; v < DEF_ROWS && s_scroll + v < n; v++)
                if (rect_contains(drow(p, v), m->x, m->y)) defaults_cycle(s_scroll + v, false);
        }
    }
    return true;
}

/* -- Drawing --------------------------------------------------------------- */
static void text_at(i32 x, i32 y, const char *s, u32 col, u32 slot, font_weight_t w) {
    gfx_str_role(x, y, s, col, FONT_ROLE_UI, slot, w);
}

void fassoc_ui_draw(const mouse_t *m) {
    (void)m;
    if (s_mode == UI_NONE) return;
    rect_t p = panel();
    gfx_rect_blend(0, TOPBAR_H, (i32)SCREEN_W, (i32)SCREEN_H - TOPBAR_H, COL_BLACK, 70);
    gfx_shadow_soft(p.x, p.y, p.w, p.h, 18);
    gfx_rect_rounded(p.x, p.y, p.w, p.h, TK_R(18), COL_SURFACE);
    gfx_rect_rounded_outline(p.x, p.y, p.w, p.h, TK_R(18), COL_BORDER);

    if (s_mode == UI_CHOOSER) {
        gfx_str_role(p.x + 20, p.y + 14, "Open with", COL_TEXT, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        char sub[96]; kstrcpy(sub, s_name); kstrcat(sub, "  -  "); kstrcat(sub, fassoc_label_for(s_name));
        gfx_str_role_fit(p.x + 20, p.y + 54, p.w - 40, sub, COL_MUTED, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        app_id_t def = fassoc_default_app(s_name);
        for (u32 i = 0; i < s_ncand; i++) {
            rect_t r = crow(p, i);
            bool sel = i == s_sel;
            gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(12), sel ? COL_SELECTION : COL_SURFACE2);
            if (sel) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R(12), COL_ACCENT);
            bool ff = s_cand[i] == APP_BROWSER;             /* only Firefox opens files */
            if (ff) wl_prog_icon(webopen_firefox(), r.x + 8, r.y + (r.h - 32) / 2, 32);
            else ui_app_icon(ui_icon_for_app(s_cand[i]), r.x + 8, r.y + (r.h - 32) / 2, 32);
            text_at(r.x + 52, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR),
                    app_name(s_cand[i]), COL_TEXT, 1, FONT_W_REGULAR);
            if (s_cand[i] == def) {
                i32 tw = gfx_str_role_width("Default", FONT_ROLE_UI, 0, FONT_W_BOLD);
                text_at(r.x + r.w - tw - 14, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 0, FONT_W_REGULAR),
                        "Default", COL_ACCENT, 0, FONT_W_BOLD);
            }
        }
        rect_t ar = always_rect(p);
        gfx_rect_rounded(ar.x, ar.y + 5, 20, 20, TK_R(6), s_always ? COL_ACCENT : COL_SURFACE3);
        if (s_always) text_at(ar.x + 5, ar.y + 6, "x", COL_WHITE, 0, FONT_W_BOLD);
        text_at(ar.x + 30, ar.y + 6, "Always use this app (A)", COL_DIM, 0, FONT_W_REGULAR);
    } else {
        gfx_str_role(p.x + 20, p.y + 14, "Default apps", COL_TEXT, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        text_at(p.x + 20, p.y + 50, "Click a file type to switch its app. R resets.", COL_MUTED, 0, FONT_W_REGULAR);
        u32 n = fassoc_type_count();
        for (u32 v = 0; v < DEF_ROWS && s_scroll + v < n; v++) {
            const char *ext, *mime, *label; app_id_t def;
            fassoc_type_at(s_scroll + v, &ext, &mime, &label, &def);
            rect_t r = drow(p, v);
            bool sel = s_scroll + v == s_sel;
            gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(10), sel ? COL_SELECTION : COL_SURFACE2);
            char e[16]; kstrcpy(e, "."); kstrcat(e, ext);
            i32 ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            text_at(r.x + 12, ty, e, COL_TEXT, 1, FONT_W_BOLD);
            gfx_str_role_fit(r.x + 90, ty, r.w - 90 - 150, label, COL_DIM, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            i32 aw = gfx_str_role_width(app_name(def), FONT_ROLE_UI, 1, FONT_W_BOLD);
            gfx_rect_rounded(r.x + r.w - aw - 28, r.y + 4, aw + 20, r.h - 8, TK_R(8), COL_SURFACE3);
            text_at(r.x + r.w - aw - 18, ty, app_name(def), COL_ACCENT, 1, FONT_W_BOLD);
        }
    }
}
