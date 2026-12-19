/* gui/snap_assist.c -- Snap Assist. See snap_assist.h.
 *
 * When a window is snapped to a half (drag, arrange menu, Super+arrow, Ctrl+Alt
 * keys) and the other half is free, that half shows a popover with the Flow's
 * other windows (most recently used first): app icon, name and title. A click
 * or Enter snaps the pick into the half; Esc, a click outside, a Flow switch or
 * Home dismisses it. Nothing is guessed: no window, no picker. */
#include "snap_assist.h"
#include "snapmath.h"
#include "ui.h"
#include "careshell.h"
#include "tokens.h"
#include "damage.h"

#define SA_MAX     12
#define SA_GAP     TK_SP_4
#define SA_HEAD    56
#define SA_CARD_W  300
#define SA_CARD_H  200

const char *shell_app_name(app_id_t app);    /* gui/taskbar.c */

static struct {
    bool  on;
    u32   owner;                 /* instance id of the snapped window */
    u8    owner_snap;
    u32   flow;
    int   zone;                  /* SNAP_* the pick goes into */
    u32   n;
    u32   id[SA_MAX];            /* candidate instance ids, MRU first */
    int   sel, hover;
} S;

static rect_t sa_area(void) {
    rect_t f = shell_free();
    snap_rect_t z = snap_zone(S.zone, f.w, f.h);
    return rect_make(f.x + z.x + 6, f.y + z.y + 6, z.w - 12, z.h - 12);
}

static u32 sa_cards(rect_t *out) {
    rect_t a = sa_area();
    snap_rect_t inner = { a.x, a.y + SA_HEAD, a.w, a.h - SA_HEAD };
    snap_rect_t r[SA_MAX];
    u32 n = snap_assist_grid(inner, S.n, SA_GAP, SA_CARD_W, SA_CARD_H, r);
    for (u32 i = 0; i < n; i++) out[i] = rect_make(r[i].x, r[i].y, r[i].w, r[i].h);
    return n;
}

bool snap_assist_active(void) { return S.on; }
void snap_assist_close(void) { if (S.on) { S.on = false; gui_damage_full(); } }

void snap_assist_offer(window_t *snapped) {
    S.on = false;
    if (!snapped) return;
    int zone = snap_partner(snapped->snap);
    if (zone == SNAP_NONE) return;
    window_t *cand[MAX_WINDOWS]; u32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w == snapped || !wm_on_current_desktop(w) || w->fullscreen ||
            w->anim_kind == WM_ANIM_CLOSE) continue;
        if (!w->minimized && w->snap == (u8)zone) return;          /* that half is taken already */
        cand[n++] = w;
    }
    if (!n) return;
    /* Most recently used first: z order, highest first. */
    for (u32 a = 1; a < n; a++)
        for (u32 b = a; b > 0 && cand[b]->z_order > cand[b - 1]->z_order; b--) {
            window_t *t = cand[b]; cand[b] = cand[b - 1]; cand[b - 1] = t;
        }
    if (n > SA_MAX) n = SA_MAX;
    S.n = n;
    for (u32 i = 0; i < n; i++) S.id[i] = cand[i]->instance_id;
    S.owner = snapped->instance_id; S.owner_snap = snapped->snap;
    S.flow = g_current_desktop; S.zone = zone;
    S.sel = 0; S.hover = -1;
    S.on = true;
    gui_damage_full();
}

/* Still makes sense? The snapped window is where it was, the Flow is the same. */
static bool sa_valid(void) {
    if (!S.on) return false;
    window_t *o = wm_find_instance(S.owner);
    if (!o || o->minimized || o->snap != S.owner_snap || S.flow != g_current_desktop || launcher_open ||
        o->anim_kind == WM_ANIM_CLOSE) {
        S.on = false;
        gui_damage_full();
        return false;
    }
    return true;
}

static void sa_pick(int i) {
    if (i < 0 || (u32)i >= S.n) return;
    window_t *w = wm_find_instance(S.id[i]);
    int zone = S.zone;
    S.on = false;
    gui_damage_full();
    if (!w || !w->active) return;
    if (w->desktop != g_current_desktop) return;
    if (w->minimized) { w->minimized = false; w->opacity = 255; w->anim_kind = WM_ANIM_NONE; }
    wm_focus(w);
    shell_sound(2 /* UI_SND_SNAP */);
    wm_snap_window(w, zone, true);
}

void snap_assist_draw(void) {
    if (!sa_valid()) return;
    rect_t a = sa_area();
    ui_pop(a);
    u32 pop = g_theme->pop;
    gfx_str_role_fit(a.x + TK_SP_6, gfx_role_label_y(a.y + 8, SA_HEAD - 16, FONT_ROLE_UI, 2, FONT_W_BOLD), a.w - 2 * TK_SP_6 - 120,
                     "Choose a window for this side", g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    {
        i32 kw = gfx_str_role_width("Esc", FONT_ROLE_UI, 0, FONT_W_REGULAR) + 12;
        ui_kbd(a.x + a.w - TK_SP_6 - kw, a.y + 8 + (SA_HEAD - 16 - 20) / 2, "Esc");
    }
    rect_t c[SA_MAX];
    u32 n = sa_cards(c);
    for (u32 i = 0; i < n; i++) {
        window_t *w = wm_find_instance(S.id[i]);
        if (!w) continue;
        rect_t r = c[i];
        bool hot = (int)i == S.hover, sel = (int)i == S.sel;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, hot ? tk_hover(g_theme->card) : g_theme->card);
        ui_hairline(r, TK_R_WINDOW, pop);
        if (sel) ui_focus_ring(r, TK_R_WINDOW);
        i32 isz = r.h >= 150 ? 56 : r.h >= 100 ? 40 : 28;
        i32 lh1 = gfx_role_line_h(FONT_ROLE_UI, 1), lh0 = gfx_role_line_h(FONT_ROLE_UI, 0);
        i32 block = isz + TK_SP_3 + lh1 + lh0;
        i32 y = r.y + (r.h - block) / 2;
        ui_app_icon(ui_icon_for_app(w->app), r.x + (r.w - isz) / 2, y, isz);
        y += isz + TK_SP_3;
        const char *name = shell_app_name(w->app);
        i32 nw = gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (nw > r.w - 24) nw = r.w - 24;
        gfx_str_role_fit(r.x + (r.w - nw) / 2, y, r.w - 24, name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        y += lh1;
        if (kstrcmp(w->title, name) != 0) {          /* no "Terminal / Terminal" */
            i32 tw = gfx_str_role_width(w->title, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            if (tw > r.w - 24) tw = r.w - 24;
            gfx_str_role_fit(r.x + (r.w - tw) / 2, y, r.w - 24, w->title, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
        if (w->minimized) ui_glyph(UI_GLYPH_MINUS, r.x + r.w - 26, r.y + 10, 16, g_theme->tx3);
    }
}

bool snap_assist_mouse(mouse_t *m) {
    if (!sa_valid()) return false;
    rect_t c[SA_MAX];
    u32 n = sa_cards(c);
    int h = -1;
    for (u32 i = 0; i < n; i++) if (rect_contains(c[i], m->x, m->y)) { h = (int)i; break; }
    if (h != S.hover) { S.hover = h; if (h >= 0) S.sel = h; gui_damage_full(); }
    if (m->left_clicked) {
        if (h >= 0) sa_pick(h);
        else if (!rect_contains(sa_area(), m->x, m->y)) { snap_assist_close(); return false; }   /* the click goes on */
        return true;
    }
    if (m->right_clicked) { snap_assist_close(); return true; }
    return rect_contains(sa_area(), m->x, m->y);
}

bool snap_assist_key(char c) {
    if (!sa_valid()) return false;
    u8 k = (u8)c;
    i32 n = (i32)S.n;
    if (c == 27) { snap_assist_close(); return true; }
    if (c == '\n' || c == 13) { sa_pick(S.sel); return true; }
    if (c == '\t' || k == KEY_NAV_RIGHT || k == KEY_NAV_DOWN) { S.sel = (S.sel + 1) % n; gui_damage_full(); return true; }
    if (k == KEY_NAV_LEFT || k == KEY_NAV_UP) { S.sel = (S.sel - 1 + n) % n; gui_damage_full(); return true; }
    snap_assist_close();                     /* typing anything else means "not now" */
    return false;
}
