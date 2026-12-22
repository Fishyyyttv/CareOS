/* gui/alttab.c -- the Alt+Tab switcher. See alttab.h.
 *
 * The list is built once when Alt+Tab first arrives: this Flow's windows,
 * minimized ones too, most recently used first (focus raises z, so z order is
 * the MRU order). The first Tab already selects the second window, so a quick
 * Alt+Tab swaps the two most recent windows. The panel only appears after
 * ALTTAB_SHOW_MS, so that quick swap does not flash it. Letting go of Alt
 * focuses the pick (a minimized one comes back). Drawing is a popover of cards
 * (icon, app name, title) centred on the screen; nothing is rendered per frame
 * beyond those cards, so stepping stays as fast as a key press. */
#include "alttab.h"
#include "wl/wl_apps.h"
#include "canvas.h"
#include "ui.h"
#include "careshell.h"
#include "tokens.h"
#include "damage.h"

#define AT_MAX      MAX_WINDOWS
#define AT_CARD_W   184
#define AT_CARD_H   148
#define AT_GAP      TK_SP_3
#define AT_PAD      TK_SP_4
#define AT_ICON     56
#define ALTTAB_SHOW_MS 110

const char *shell_app_name(app_id_t app);    /* gui/taskbar.c */

static struct {
    bool on, shown;
    u32  t0;
    u32  flow;
    u32  n;
    u32  id[AT_MAX];             /* instance ids, MRU first */
    u32  sel;
    int  hover;
} S;

bool alttab_active(void) { return S.on; }

typedef struct { rect_t panel; rect_t card[AT_MAX]; u32 n; } at_layout_t;

static void at_layout(at_layout_t *L) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    i32 per = (sw - 160 - 2 * AT_PAD + AT_GAP) / (AT_CARD_W + AT_GAP);
    if (per < 1) per = 1;
    i32 n = (i32)S.n;
    i32 cols = n < per ? n : per;
    i32 rows = (n + per - 1) / per;
    i32 pw = 2 * AT_PAD + cols * AT_CARD_W + (cols - 1) * AT_GAP;
    i32 ph = 2 * AT_PAD + rows * AT_CARD_H + (rows - 1) * AT_GAP;
    rect_t f = shell_free();
    L->panel = rect_make((sw - pw) / 2, f.y + (f.h - ph) / 2, pw, ph);
    L->n = S.n;
    for (i32 i = 0; i < n; i++) {
        i32 row = i / per, col = i % per;
        i32 in_row = row == rows - 1 ? n - row * per : per;
        i32 rw = in_row * AT_CARD_W + (in_row - 1) * AT_GAP;
        i32 x0 = L->panel.x + (pw - rw) / 2;
        L->card[i] = rect_make(x0 + col * (AT_CARD_W + AT_GAP), L->panel.y + AT_PAD + row * (AT_CARD_H + AT_GAP),
                               AT_CARD_W, AT_CARD_H);
    }
}

static void at_damage(void) {
    at_layout_t L; at_layout(&L);
    gui_damage(L.panel.x - 24, L.panel.y - 24, L.panel.w + 48, L.panel.h + 48);   /* shadow included */
}

static void at_close(void) {
    if (!S.on) return;
    if (S.shown) gui_damage_full();
    S.on = false; S.shown = false;
}

bool alttab_tab(bool back) {
    if (S.on && S.flow == g_current_desktop) {
        S.sel = back ? (S.sel + S.n - 1) % S.n : (S.sel + 1) % S.n;
        if (S.shown) at_damage();
        return true;
    }
    window_t *list[MAX_WINDOWS]; u32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || !wm_on_current_desktop(w) || w->anim_kind == WM_ANIM_CLOSE) continue;
        list[n++] = w;
    }
    if (!n) return false;
    /* MRU first; minimized windows after the visible ones, as they were left. */
    for (u32 a = 1; a < n; a++)
        for (u32 b = a; b > 0; b--) {
            window_t *x = list[b], *y = list[b - 1];
            bool before = (x->minimized != y->minimized) ? !x->minimized : x->z_order > y->z_order;
            if (!before) break;
            list[b] = y; list[b - 1] = x;
        }
    S.n = n;
    for (u32 i = 0; i < n; i++) S.id[i] = list[i]->instance_id;
    /* The focused window is first when it is the most recent; start on the next one. */
    S.sel = n == 1 ? 0 : (back ? n - 1 : 1);
    if (!list[0]->focused && !back) S.sel = 0;
    S.flow = g_current_desktop;
    S.t0 = timer_ms();
    S.on = true; S.shown = false; S.hover = -1;
    return true;
}

static void at_commit(u32 i) {
    window_t *w = i < S.n ? wm_find_instance(S.id[i]) : NULL;
    at_close();
    if (!w || !w->active || w->desktop != g_current_desktop) return;
    if (w->minimized || w->anim_kind == WM_ANIM_MINIMIZE) wm_minimize(w);   /* toggles back out of the Shelf */
    else { wm_focus(w); canvas_reveal(w); }
    gui_damage_full();
}

bool alttab_poll(void) {
    if (!S.on) return false;
    if (S.flow != g_current_desktop || launcher_open) { at_close(); return true; }
    if (!keyboard_alt_held()) { at_commit(S.sel); return true; }
    if (!S.shown && timer_ms() - S.t0 >= ALTTAB_SHOW_MS) { S.shown = true; at_damage(); return true; }
    return false;
}

bool alttab_key(char c) {
    if (!S.on) return false;
    u8 k = (u8)c;
    if (c == 27) { at_close(); return true; }
    if (c == '\n' || c == 13) { at_commit(S.sel); return true; }
    if (k == KEY_NAV_RIGHT || k == KEY_NAV_DOWN) { S.sel = (S.sel + 1) % S.n; if (S.shown) at_damage(); return true; }
    if (k == KEY_NAV_LEFT || k == KEY_NAV_UP) { S.sel = (S.sel + S.n - 1) % S.n; if (S.shown) at_damage(); return true; }
    return true;                               /* nothing else reaches the apps while Alt is down for the switcher */
}

bool alttab_mouse(mouse_t *m) {
    if (!S.on || !S.shown) return false;
    at_layout_t L; at_layout(&L);
    int h = -1;
    for (u32 i = 0; i < L.n; i++) if (rect_contains(L.card[i], m->x, m->y)) { h = (int)i; break; }
    if (h != S.hover) { S.hover = h; at_damage(); }
    if (m->left_clicked) {
        if (h >= 0) at_commit((u32)h);
        else at_close();
        return true;
    }
    return rect_contains(L.panel, m->x, m->y);
}

void alttab_draw(void) {
    if (!S.on || !S.shown) return;
    at_layout_t L; at_layout(&L);
    ui_pop(L.panel);
    u32 pop = g_theme->pop;
    for (u32 i = 0; i < L.n; i++) {
        window_t *w = wm_find_instance(S.id[i]);
        if (!w) continue;
        rect_t r = L.card[i];
        bool sel = i == S.sel, hot = (int)i == S.hover;
        if (sel)      gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, tk_soft(pop));
        else if (hot) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, tk_hover(pop));
        if (sel) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, tk_line(pop));
        i32 lh1 = gfx_role_line_h(FONT_ROLE_UI, 1), lh0 = gfx_role_line_h(FONT_ROLE_UI, 0);
        i32 y = r.y + (r.h - (AT_ICON + TK_SP_3 + lh1 + lh0)) / 2;
        shell_win_icon(w, r.x + (r.w - AT_ICON) / 2, y, AT_ICON);
        if (w->minimized) ui_glyph(UI_GLYPH_MINUS, r.x + r.w - 26, r.y + 10, 16, g_theme->tx3);
        y += AT_ICON + TK_SP_3;
        const char *name = shell_win_name(w);
        i32 nw = gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (nw > r.w - 20) nw = r.w - 20;
        gfx_str_role_fit(r.x + (r.w - nw) / 2, y, r.w - 20, name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        y += lh1;
        if (kstrcmp(w->title, name) != 0) {          /* no "Terminal / Terminal" */
            i32 tw = gfx_str_role_width(w->title, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            if (tw > r.w - 20) tw = r.w - 20;
            gfx_str_role_fit(r.x + (r.w - tw) / 2, y, r.w - 20, w->title, sel ? g_theme->dim : g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
    }
}
