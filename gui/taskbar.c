/* =============================================================================
 * CareOS gui/taskbar.c -- the Shelf, the Flow menu and the Panel (CareOS Next)
 *
 * The Shelf is one bar attached to the bottom edge, so every target reaches
 * the screen border. Three zones answer three questions:
 *   left    Where am I?           Home, the Flow pill
 *   middle  What is here?         only this Flow's apps
 *   right   How is the machine?   Focus, Later, status and clock
 * A short mark under an icon means running, a wide accent mark means in front,
 * a faded icon means minimized. The Flow pill opens the Flow menu; status and
 * clock open the Panel (quick settings + notifications). Every status glyph is
 * backed by a real device: no battery, Wi-Fi or brightness hardware is shown
 * until a driver reports it.
 *
 * The file keeps its name and the taskbar_* entry points the window manager
 * and the frame loop already call.
 * ============================================================================= */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "tokens.h"
#include "desktops.h"
#include "spring.h"
#include "mixer.h"
#include "audio_mixer.h"
#include "shellprefs.h"
#include "shellext.h"
#include "session/session.h"
#include "pip/pip.h"
#include "../apps/usearch.h"

void usearch_register(void);              /* gui/usearch_ui.c: the built-in search providers */

#define SH_H        TK_SHELF_H
#define SH_PAD      8
#define SH_GAP      6
#define SH_HOME     40
#define SH_PILL_W   132
#define SH_PILL_H   36
#define SH_APP      TK_SHELF_APP
#define SH_ICON     TK_SHELF_ICON
#define SH_STATUS_H 40
#define POP_GAP     8          /* popovers float 8 px above the Shelf */

static i32 s_mx = -10000, s_my = -10000;
static bool s_pressed = false;

enum { POP_NONE = 0, POP_FLOW, POP_PANEL, POP_PIP };
static int      s_pop = POP_NONE;
static spring_t s_pop_sp;                 /* 0 = just opened (8 px low), 1 = in place */
static u32      s_pop_ms = 0;
static bool     s_pop_ready = false;
static int      s_drag = 0;               /* Panel slider being dragged: 1 volume, 2 brightness */

/* ---- Apps ------------------------------------------------------------------------ */
const char *shell_app_name(app_id_t app) {
    switch (app) {
        case APP_TERMINAL: return "Terminal";
        case APP_FILES:    return "Files";
        case APP_BROWSER:  return "Browser";
        case APP_NOTES:    return "Notes";
        case APP_EDITOR:   return "CareStudio";
        case APP_SETTINGS: return "Settings";
        case APP_SYSMON:   return "Monitor";
        case APP_CALC:     return "Calculator";
        case APP_PAINT:    return "Paint";
        case APP_PHOTOS:   return "Photos";
        case APP_TIMELINE: return "Activity";
        case APP_THEMESTUDIO: return "Theme Studio";
        case APP_CLOCK:    return "Clock";
        case APP_NETMON:   return "NetMon";
        case APP_USERS:    return "Users";
        case APP_PKGMGR:   return "CareHub";
        case APP_ABOUT:    return "About";
        case APP_HELP:     return "Help";
        case APP_MAZE:     return "Maze";
        case APP_3D:       return "3D";
        case APP_DOOM:     return "Doom";
        case APP_PIP:      return "Pip";
        case APP_CAREFLOW: return "CareFlow";
        default:           return "App";
    }
}

/* An interface sound, if the user keeps them on and a sound device exists. */
void shell_sound(int which) {
    if (wm_pref_ui_sounds()) audio_ui_sound(which);
}

/* Open, focus or bring back an app. CareOS has one window per app today, so an
 * app that is already open in another Flow is not opened twice: the shell goes
 * to its Flow and says so, rather than failing silently. */
void shell_launch(app_id_t app, const char *name) {
    window_t *w = wm_find_app(app);
    if (w) {
        if (w->desktop != 0xFF && w->desktop != g_current_desktop) {
            char msg[96];
            ksprintf(msg, "It is open in %s, so you are there now.", wm_desktop_name(w->desktop));
            wm_switch_desktop(w->desktop);
            notify_push_ex(app, name ? name : shell_app_name(app), msg, NULL, NULL, NULL);
        }
        if (w->minimized) wm_minimize(w);      /* toggles: plays the restore */
        else wm_focus(w);
        return;
    }
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
    app_default_size(app, sw, sh, &ww, &wh);
    wm_open(app, name ? name : shell_app_name(app), (sw - ww) / 2, (sh - SH_H - wh) / 2, ww, wh);
}

/* A further window of an app that can have several (Files, Notes). */
void shell_launch_new(app_id_t app) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
    app_default_size(app, sw, sh, &ww, &wh);
    if (!wm_app_multi(app)) { shell_launch(app, shell_app_name(app)); return; }
    /* Step each further window down and right, so it does not hide the one before it. */
    i32 step = 0;
    for (int k = 0; k < MAX_WINDOWS; k++) {
        window_t *o = wm_get_window(k);
        if (o && o->active && o->app == app && wm_on_current_desktop(o)) step += 32;
    }
    if (step > 160) step = 160;
    wm_open_new(app, shell_app_name(app), (sw - ww) / 2 + step, (sh - SH_H - wh) / 2 + step, ww, wh);
}

/* Pinned apps differ per Flow, so the bar stays short. */
/* The pins themselves are the user's (gui/shellprefs.c): right-click an app
 * on the Shelf to pin it to the Flow in front, or to unpin it. */

/* ---- Layout ------------------------------------------------------------------------- */
#define SLOT_MAX 20
typedef struct { rect_t rect; app_id_t app; window_t *win; } shelf_slot_t;
typedef struct {
    rect_t bar, home, pill, status, focus, later, pip;
    bool   has_focus, has_later, has_pip, net, sound;
    i32    vr_x;
    shelf_slot_t slots[SLOT_MAX];
    i32    n;
    char   time_s[16], date_s[16], later_s[16];
} shelf_t;

static bool shelf_hidden(void) { return wm_chrome_hidden() && !launcher_open; }

/* The app's window in this Flow, if it has one. */
static window_t *window_here(app_id_t app) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w && w->active && w->app == app && wm_on_current_desktop(w)) return w;
    }
    return NULL;
}

static i32 text_w(const char *s, u32 slot, font_weight_t w) { return gfx_str_role_width(s, FONT_ROLE_UI, slot, w); }
static i32 line_h(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

static void shelf_layout(shelf_t *L) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    kmemset(L, 0, sizeof *L);
    L->bar = rect_make(0, sh - SH_H, sw, SH_H);
    i32 x = SH_PAD, cy = L->bar.y + SH_H / 2;
    L->home = rect_make(x, cy - SH_HOME / 2, SH_HOME, SH_HOME);       x += SH_HOME + SH_GAP;
    L->pill = rect_make(x, cy - SH_PILL_H / 2, SH_PILL_W, SH_PILL_H); x += SH_PILL_W + SH_GAP;
    L->vr_x = x;                                                       x += 1 + SH_GAP;

    /* This Flow's pins, then anything else running here. */
    app_id_t pins[SP_PIN_MAX];
    int np = (int)pins_get(g_current_desktop, pins, SP_PIN_MAX);
    for (int p = 0; p < np; p++) {
        L->slots[L->n].app = pins[p];
        L->slots[L->n].win = window_here(pins[p]);
        L->n++;
    }
    for (int i = 0; i < MAX_WINDOWS && L->n < SLOT_MAX; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || !wm_on_current_desktop(w)) continue;
        bool seen = false;
        for (int k = 0; k < L->n; k++) if (L->slots[k].app == w->app) { seen = true; break; }
        if (seen) continue;
        L->slots[L->n].app = w->app;
        L->slots[L->n].win = w;
        L->n++;
    }
    for (int i = 0; i < L->n; i++) {
        L->slots[i].rect = rect_make(x, cy - SH_APP / 2, SH_APP, SH_APP);
        x += SH_APP + SH_GAP + 2;
    }

    /* Right zone, laid out from the edge inwards. */
    rtc_time_t t;
    clock_read_local(&t);
    static const char *const DAYS[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };
    static const char *const MONS[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
    const careos_settings_t *cfg = settings_get();
    if (cfg && cfg->clock_24h) ksprintf(L->time_s, "%02d:%02d", (int)t.hour, (int)t.minute);
    else {
        int h = (int)t.hour % 12; if (h == 0) h = 12;
        ksprintf(L->time_s, "%d:%02d %s", h, (int)t.minute, t.hour >= 12 ? "PM" : "AM");
    }
    ksprintf(L->date_s, "%s %s %d", DAYS[clock_day_of_week((i32)t.year, (i32)t.month, (i32)t.day)],
             (t.month >= 1 && t.month <= 12) ? MONS[t.month - 1] : "", (int)t.day);

    L->net = net_is_up();
    L->sound = mixer_has_backend();
    i32 cw = text_w(L->time_s, 1, FONT_W_BOLD), dw = text_w(L->date_s, 0, FONT_W_REGULAR);
    if (dw > cw) cw = dw;
    i32 stw = 10 + (L->net ? 16 + 12 : 0) + (L->sound ? 16 + 12 : 0) + cw + 10;
    i32 rx = sw - SH_PAD - stw;
    L->status = rect_make(rx, cy - SH_STATUS_H / 2, stw, SH_STATUS_H);

    /* Pip is optional: the nook shows only while Pip is on and shown. */
    if (pip_brain()->enabled && pip_brain()->show) {
        rx -= SH_GAP + SH_APP;
        L->pip = rect_make(rx, cy - SH_APP / 2, SH_APP, SH_APP);
        L->has_pip = true;
    }
    u32 later = notify_later_count();
    if (later) {
        ksprintf(L->later_s, "%u later", later);
        i32 w = 10 + 13 + 6 + text_w(L->later_s, 1, FONT_W_BOLD) + 10;
        rx -= SH_GAP + w;
        L->later = rect_make(rx, cy - TK_CHIP_H / 2, w, TK_CHIP_H);
        L->has_later = true;
    }
    if (wm_flow_focus(g_current_desktop)) {
        i32 w = 10 + 13 + 6 + text_w("Focus", 1, FONT_W_BOLD) + 10;
        rx -= SH_GAP + w;
        L->focus = rect_make(rx, cy - TK_CHIP_H / 2, w, TK_CHIP_H);
        L->has_focus = true;
    }
}

static bool over(rect_t r) { return rect_contains(r, s_mx, s_my); }

/* ---- Drawing: the bar ------------------------------------------------------------------ */
static void draw_chip(rect_t r, ui_glyph_t g, const char *label, bool accent) {
    u32 under = g_theme->shelf;
    u32 bg = accent ? tk_soft(under) : (over(r) ? g_theme->hover2 : g_theme->card);
    u32 fg = accent ? g_theme->ac_tx : g_theme->dim;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, r.h / 2, bg);
    if (!accent) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, r.h / 2, tk_hair(bg));
    ui_glyph(g, r.x + 10, r.y + (r.h - 13) / 2, 13, fg);
    gfx_str_role(r.x + 10 + 13 + 6, r.y + (r.h - line_h(1)) / 2, label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

void taskbar_draw(void) {
    if (shelf_hidden()) return;
    shelf_t L;
    shelf_layout(&L);
    u32 shelf = g_theme->shelf;

    gfx_rect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, shelf);
    gfx_hline(L.bar.x, L.bar.y, L.bar.w, tk_hair(shelf));

    /* Home: the CareOS mark in the Flow accent. */
    if (launcher_open)       gfx_rect_rounded(L.home.x, L.home.y, L.home.w, L.home.h, TK_R_SHELF, tk_soft(shelf));
    else if (over(L.home))   gfx_rect_rounded(L.home.x, L.home.y, L.home.w, L.home.h, TK_R_SHELF, tk_hover(shelf));
    ui_care_logo(L.home.x + (L.home.w - 24) / 2, L.home.y + (L.home.h - 24) / 2, 24);

    /* Flow pill: names the context and switches it. */
    {
        rect_t r = L.pill;
        u32 bg = (over(r) || s_pop == POP_FLOW) ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, bg);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hair(bg));
        ui_dot(r.x + 12 + 4, r.y + r.h / 2, 4, g_theme->ac);
        gfx_str_role_fit(r.x + 12 + 9 + 9, r.y + (r.h - line_h(1)) / 2, r.w - 30 - 10 - 14 - 6,
                         wm_desktop_name(g_current_desktop), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        ui_glyph(UI_GLYPH_CHEVRON_U, r.x + r.w - 10 - 14, r.y + (r.h - 14) / 2, 14, g_theme->dim);
    }
    gfx_rect(L.vr_x, L.bar.y + (SH_H - 24) / 2, 1, 24, tk_hair(shelf));

    /* This Flow's apps. */
    for (int i = 0; i < L.n; i++) {
        shelf_slot_t *s = &L.slots[i];
        rect_t r = s->rect;
        window_t *w = s->win;
        bool act = w && w->focused && !w->minimized;
        bool hov = over(r);
        i32 lift = (hov && !s_pressed) ? 2 : 0;                    /* hover lifts the target 2 px */
        if (act || hov) gfx_rect_rounded(r.x, r.y - lift, r.w, r.h, TK_R_SHELF, tk_hover(shelf));
        i32 ix = r.x + (r.w - SH_ICON) / 2, iy = r.y + (r.h - SH_ICON) / 2 - lift;
        ui_app_icon(ui_icon_for_app(s->app), ix, iy, SH_ICON);
        if (w && w->minimized)                                     /* a faded icon means minimized */
            gfx_rect_rounded_blend(ix, iy, SH_ICON, SH_ICON, (SH_ICON * 27 + 50) / 100, act || hov ? tk_hover(shelf) : shelf, 115);
        i32 cx = r.x + r.w / 2, my = r.y + r.h - 3 - 3;
        if (act)    gfx_rect_rounded(cx - 8, my, 16, 3, 1, g_theme->ac);
        else if (w) gfx_rect_rounded(cx - 3, my, 5, 3, 1, g_theme->tx3);
    }

    /* Right zone. */
    if (L.has_focus) draw_chip(L.focus, UI_GLYPH_FOCUS, "Focus", true);
    if (L.has_later) draw_chip(L.later, UI_GLYPH_BELL, L.later_s, false);
    if (L.has_pip) {
        if (over(L.pip) || s_pop == POP_PIP) gfx_rect_rounded(L.pip.x, L.pip.y, L.pip.w, L.pip.h, TK_R_SHELF, tk_hover(shelf));
        pip_draw(L.pip.x + 4, L.pip.y + 4, 36, (u32)pip_mood(), !pip_brain()->anim);
    }
    {
        rect_t r = L.status;
        if (over(r) || s_pop == POP_PANEL) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hover(shelf));
        i32 x = r.x + 10, gy = r.y + (r.h - 16) / 2;
        if (L.net)   { ui_glyph(UI_GLYPH_WIRED, x, gy, 16, g_theme->dim); x += 16 + 12; }
        if (L.sound) { ui_glyph(mixer_master_muted() ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, x, gy, 16, g_theme->dim); x += 16 + 12; }
        i32 h1 = line_h(1), h0 = line_h(0), right = r.x + r.w - 10;
        i32 ty = r.y + (r.h - h1 - h0 + 2) / 2;
        gfx_str_role(right - text_w(L.time_s, 1, FONT_W_BOLD), ty, L.time_s, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(right - text_w(L.date_s, 0, FONT_W_REGULAR), ty + h1 - 2, L.date_s, g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    /* Tooltip: the app's name, 8 px above its target. */
    if (s_pop == POP_NONE && !launcher_open)
        for (int i = 0; i < L.n; i++) {
            if (!over(L.slots[i].rect)) continue;
            const char *name = shell_app_name(L.slots[i].app);
            i32 tw = text_w(name, 0, FONT_W_BOLD) + 16, th = 24;
            rect_t t = rect_make(L.slots[i].rect.x + SH_APP / 2 - tw / 2, L.bar.y - 8 - th, tw, th);
            if (t.x < 4) t.x = 4;
            gfx_rect_rounded(t.x, t.y, t.w, t.h, TK_R_CONTROL, g_theme->pop);
            gfx_rect_rounded_outline(t.x, t.y, t.w, t.h, TK_R_CONTROL, tk_hair2(g_theme->pop));
            gfx_str_role(t.x + 8, t.y + (th - line_h(0)) / 2, name, g_theme->ink, FONT_ROLE_UI, 0, FONT_W_BOLD);
        }
}

/* ---- Popovers: shared ----------------------------------------------------------------- */
static void pop_open(int which) {
    if (!s_pop_ready) { motion_init(&s_pop_sp, SPRING_ONE, MOTION_STANDARD); s_pop_ready = true; }
    if (s_pop == which) { s_pop = POP_NONE; return; }
    s_pop = which;
    s_drag = 0;
    motion_init(&s_pop_sp, 0, MOTION_STANDARD);           /* rise 8 px in 160 ms */
    spring_set_target(&s_pop_sp, SPRING_ONE);
    s_pop_ms = timer_ms();
    launcher_open = false;
}

void shelf_close_popovers(void) { s_pop = POP_NONE; s_drag = 0; }
bool shelf_popover_open(void)   { return s_pop != POP_NONE; }
void shelf_toggle_panel(void)   { pop_open(POP_PANEL); }
void shelf_toggle_flow_menu(void) { pop_open(POP_FLOW); }

static i32 pop_rise(void) {
    if (!s_pop_ready) return 0;
    i32 p = s_pop_sp.pos < 0 ? 0 : s_pop_sp.pos > SPRING_ONE ? SPRING_ONE : s_pop_sp.pos;
    return (i32)(((i64)(SPRING_ONE - p) * 8) / SPRING_ONE);
}

/* ---- Pip: the nook and its popover -------------------------------------------------------
 * Pip is optional and lives in the Shelf. Its popover takes plain commands and
 * routes them, locally, to the same ranked list Home searches: apps, files,
 * settings and actions. It never runs shell commands or reaches the network.
 * Restart and Shut down ask first. */
#define PP_W   316
#define PP_PAD 14

static char s_pip_q[64];
static u32  s_pip_len;
static char s_pip_reply[112];

typedef struct { rect_t panel, sugg[3], field, hide; i32 reply_y; bool has_reply; } pippop_t;

static const char *const PIP_SUGG[3] = { "Tile every window", "Switch between Dusk and Daylight", "Open Files" };
static const char *const PIP_SUGG_CMD[3] = { "tile every window", "toggle theme", "files" };
static const ui_glyph_t PIP_SUGG_G[3] = { UI_GLYPH_TILE, UI_GLYPH_MOON, UI_GLYPH_FOLDER };

static void pippop_layout(pippop_t *P) {
    kmemset(P, 0, sizeof *P);
    P->has_reply = s_pip_reply[0] != 0;
    i32 h = PP_PAD + 64 + 12 + (P->has_reply ? 40 + 12 : 0) + 3 * TK_ROW_H + 12 + TK_FIELD_H + 12 + 28 + PP_PAD;
    i32 x = (i32)SCREEN_W - 150 - PP_W, y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();
    if (x < 8) x = 8;
    P->panel = rect_make(x, y, PP_W, h);
    i32 cy = y + PP_PAD + 64 + 12, ix = x + PP_PAD, iw = PP_W - 2 * PP_PAD;
    if (P->has_reply) { P->reply_y = cy; cy += 40 + 12; }
    for (int i = 0; i < 3; i++) { P->sugg[i] = rect_make(ix, cy, iw, TK_ROW_H); cy += TK_ROW_H; }
    cy += 12;
    P->field = rect_make(ix, cy, iw, TK_FIELD_H); cy += TK_FIELD_H + 12;
    i32 hw = text_w("Hide Pip", 1, FONT_W_BOLD) + 20;
    P->hide = rect_make(ix + iw - hw, cy, hw, 28);
}

static void pip_run(const char *text) {
    usearch_register();
    us_result_t res[8]; us_query_t q;
    u32 n = us_search(text, res, 8, &q);
    for (u32 i = 0; i < n; i++) {
        us_result_t *r = &res[i];
        /* Not in Pip's action table: terminal commands, history, the web. */
        if (r->kind == US_K_COMMAND || r->kind == US_K_HISTORY || r->kind == US_K_WEB || r->kind == US_K_CALC) continue;
        bool risky = r->kind == US_K_ACTION && (!kstrncmp(r->title, "Shut", 4) || !kstrncmp(r->title, "Restart", 7));
        if (risky) {
            char ask[96];
            ksprintf(ask, "%s? Everything open will close.", r->title);
            if (dialog_confirm("Pip", ask, r->title, "Cancel") != DLG_YES) { kstrcpy(s_pip_reply, "Okay, I left it alone."); return; }
        }
        us_result_t pick = *r;
        us_activate(&pick, 0);
        ksprintf(s_pip_reply, "Done: %s.", pick.title);
        return;
    }
    kstrcpy(s_pip_reply, "I can't do that yet. Try an app, \"tile\" or \"dark\".");
}

static void pippop_draw(void) {
    pippop_t P;
    pippop_layout(&P);
    u32 pop = g_theme->pop;
    i32 x = P.panel.x + PP_PAD, y = P.panel.y + PP_PAD, iw = PP_W - 2 * PP_PAD;
    ui_pop(P.panel);
    gfx_rect_rounded(x, y, 64, 64, 16, g_theme->card);
    pip_draw(x + 4, y + 4, 56, (u32)pip_mood(), !pip_brain()->anim);
    gfx_str_role(x + 76, y + 12, pip_brain()->name[0] ? pip_brain()->name : "Pip", g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    gfx_str_role_fit(x + 76, y + 12 + line_h(2) + 2, iw - 76, "Tell me what to do and I'll do it here.", g_theme->dim,
                     FONT_ROLE_UI, 0, FONT_W_REGULAR);
    if (P.has_reply) {
        gfx_rect_rounded(x, P.reply_y, iw, 40, TK_R_TILE, tk_soft(pop));
        gfx_str_role_fit(x + 12, P.reply_y + (40 - line_h(1)) / 2, iw - 24, s_pip_reply, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    for (int i = 0; i < 3; i++) ui_row(P.sugg[i], PIP_SUGG_G[i], PIP_SUGG[i], over(P.sugg[i]), false, pop);
    ui_field_frame(P.field, TK_R_BUTTON, true);
    i32 ty = P.field.y + (P.field.h - line_h(1)) / 2;
    if (s_pip_len) gfx_str_role_fit(P.field.x + 12, ty, P.field.w - 24, s_pip_q, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else gfx_str_role_fit(P.field.x + 12, ty, P.field.w - 24, "Tell Pip what to do: \"open files\", \"dark\"", g_theme->tx3,
                          FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if ((timer_ms() / 500) % 2 == 0) {
        i32 cw = s_pip_len ? text_w(s_pip_q, 1, FONT_W_REGULAR) : 0;
        if (cw < P.field.w - 24) gfx_rect(P.field.x + 12 + cw + 1, ty + 1, 2, line_h(1) - 2, g_theme->ac);
    }
    ui_dot(x + 4, P.hide.y + 14, 3, g_theme->success);
    gfx_str_role(x + 14, P.hide.y + (28 - line_h(0)) / 2, "Local commands, works offline", g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    ui_button(P.hide, "Hide Pip", UI_BTN_GHOST, over(P.hide) ? UI_HOVER : UI_NORMAL);
}

static void pippop_click(void) {
    pippop_t P;
    pippop_layout(&P);
    for (int i = 0; i < 3; i++) if (over(P.sugg[i])) { pip_run(PIP_SUGG_CMD[i]); return; }
    if (over(P.hide)) {
        pip_brain()->show = false;
        pip_mark_dirty(); pip_save_now();
        s_pop = POP_NONE;
        notify_push_ex(APP_PIP, "Pip is hidden", "Bring Pip back in Settings, under Pip.", NULL, NULL, NULL);
    }
}

/* ---- Flow menu ---------------------------------------------------------------------------- */
#define FM_W      264
#define FM_PAD    6
#define FM_ROW    42
#define FM_HEAD   30

typedef struct { rect_t panel, flows[TK_FLOW_MAX], focus, add; u32 n; bool can_add; } flowmenu_t;

static void flowmenu_layout(flowmenu_t *F) {
    kmemset(F, 0, sizeof *F);
    F->n = wm_desktop_count();
    if (F->n > TK_FLOW_MAX) F->n = TK_FLOW_MAX;
    F->can_add = wm_flow_can_add();
    i32 h = FM_PAD + FM_HEAD + (i32)F->n * FM_ROW + 11 + TK_ROW_H + (F->can_add ? TK_ROW_H : 0) + FM_PAD;
    i32 x = SH_PAD + SH_HOME + SH_GAP, y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();
    F->panel = rect_make(x, y, FM_W, h);
    i32 ry = y + FM_PAD + FM_HEAD;
    for (u32 i = 0; i < F->n; i++) { F->flows[i] = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, FM_ROW); ry += FM_ROW; }
    ry += 11;
    F->focus = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, TK_ROW_H); ry += TK_ROW_H;
    if (F->can_add) F->add = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, TK_ROW_H);
}

static void flowmenu_draw(void) {
    flowmenu_t F;
    flowmenu_layout(&F);
    u32 pop = g_theme->pop;
    ui_pop(F.panel);
    ui_label(F.panel.x + FM_PAD + 10, F.panel.y + FM_PAD + 9, "Flows");
    for (u32 i = 0; i < F.n; i++) {
        rect_t r = F.flows[i];
        bool on = i == g_current_desktop;
        if (on)           gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_soft(pop));
        else if (over(r)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(pop));
        ui_dot(r.x + 10 + 4, r.y + r.h / 2, 4, theme_accent_color(wm_flow_accent(i), g_theme->is_dark));
        char meta[32];
        u32 wc = wm_flow_window_count(i);
        if (wc == 0) kstrcpy(meta, "Empty");
        else ksprintf(meta, "%u %s", wc, wc == 1 ? "window" : "windows");
        if (wm_flow_focus(i)) kstrcpy(meta + kstrlen(meta), ", Focus");
        i32 tx = r.x + 10 + 9 + 10, h1 = line_h(1), h0 = line_h(0);
        i32 ty = r.y + (r.h - h1 - h0 + 2) / 2;
        char key[12];
        ksprintf(key, "Ctrl %u", i + 1);
        i32 kw = text_w(key, 0, FONT_W_REGULAR) + 12 + 6;
        gfx_str_role_fit(tx, ty, r.w - (tx - r.x) - kw - 16, wm_desktop_name(i), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(tx, ty + h1 - 2, meta, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        ui_kbd(r.x + r.w - 10 - (kw - 6), r.y + (r.h - 20) / 2, key);
    }
    gfx_hline(F.panel.x + 12, F.focus.y - 6, F.panel.w - 24, tk_hair(pop));
    {
        char lab[DESK_NAME_MAX + 12];
        ksprintf(lab, "Focus in %s", wm_desktop_name(g_current_desktop));
        rect_t r = F.focus;
        if (over(r)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(pop));
        ui_glyph(UI_GLYPH_FOCUS, r.x + 10, r.y + (r.h - 16) / 2, 16, g_theme->dim);
        gfx_str_role_fit(r.x + 36, r.y + (r.h - line_h(1)) / 2, r.w - 36 - UI_TOGGLE_W - 20, lab,
                         over(r) ? g_theme->ink : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        ui_toggle(r.x + r.w - 10 - UI_TOGGLE_W, r.y + (r.h - UI_TOGGLE_H) / 2, wm_flow_focus(g_current_desktop), UI_NORMAL);
    }
    if (F.can_add) ui_row(F.add, UI_GLYPH_PLUS, "New Flow", over(F.add), false, pop);
}

static void flowmenu_click(void) {
    flowmenu_t F;
    flowmenu_layout(&F);
    for (u32 i = 0; i < F.n; i++)
        if (over(F.flows[i])) { wm_switch_desktop(i); s_pop = POP_NONE; return; }
    if (over(F.focus)) { wm_flow_set_focus(g_current_desktop, !wm_flow_focus(g_current_desktop)); return; }
    if (F.can_add && over(F.add)) { wm_desktop_new(); s_pop = POP_NONE; return; }
}

/* ---- Panel: quick settings + notifications ---------------------------------------------------
 * Real state only: theme, Focus, the wired link, screenshot, master volume when
 * an audio device exists, software brightness, the notification store. */
#define PN_W     TK_PANEL_W
#define PN_PAD   12
#define PN_GAP   12
#define PN_TILE  58
#define PN_NOTE_MAX 4

extern u32  gui_brightness(void);
extern void gui_brightness_set(u32 pct);

typedef struct {
    rect_t panel, tile[4], vol, bright, clear, note[PN_NOTE_MAX], note_x[PN_NOTE_MAX];
    rect_t settings, lock, power;
    i32    rule1, rule2, notes_y, user_y;
    bool   has_vol;
    u32    n;
    notify_item_t items[PN_NOTE_MAX];
    i32    note_h;
} panel_t;

static void panel_layout(panel_t *P) {
    kmemset(P, 0, sizeof *P);
    P->has_vol = mixer_has_backend();
    P->n = notify_items(P->items, PN_NOTE_MAX);
    P->note_h = 10 + line_h(1) + line_h(1) + line_h(0) + 2 + 10;
    i32 inner = PN_W - 2 * PN_PAD;
    i32 h = PN_PAD + 2 * PN_TILE + 8 + PN_GAP;
    if (P->has_vol) h += 24 + PN_GAP;
    h += 24 + PN_GAP;                                   /* brightness */
    h += 1 + PN_GAP + 28 + 8;                           /* rule, header */
    h += P->n ? (i32)P->n * (P->note_h + 8) - 8 : line_h(1) + 12;
    h += PN_GAP + 1 + PN_GAP + 30 + PN_PAD;             /* rule, user row */
    i32 x = (i32)SCREEN_W - 8 - PN_W, y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();
    P->panel = rect_make(x, y, PN_W, h);
    i32 ix = x + PN_PAD, cy = y + PN_PAD, tw = (inner - 8) / 2;
    for (int i = 0; i < 4; i++)
        P->tile[i] = rect_make(ix + (i % 2) * (tw + 8), cy + (i / 2) * (PN_TILE + 8), tw, PN_TILE);
    cy += 2 * PN_TILE + 8 + PN_GAP;
    if (P->has_vol) { P->vol = rect_make(ix + 4 + 16 + 10, cy, inner - 8 - 26 - 40, 24); cy += 24 + PN_GAP; }
    P->bright = rect_make(ix + 4 + 16 + 10, cy, inner - 8 - 26 - 40, 24); cy += 24 + PN_GAP;
    P->rule1 = cy; cy += 1 + PN_GAP;
    i32 cw = text_w("Clear all", 1, FONT_W_BOLD) + 20;
    P->clear = rect_make(ix + inner - cw, cy, cw, 28);
    cy += 28 + 8;
    P->notes_y = cy;
    for (u32 i = 0; i < P->n; i++) {
        P->note[i] = rect_make(ix, cy, inner, P->note_h);
        P->note_x[i] = rect_make(ix + inner - 10 - 24, cy + 10, 24, 24);
        cy += P->note_h + 8;
    }
    if (P->n) cy -= 8; else cy += line_h(1) + 12;
    cy += PN_GAP;
    P->rule2 = cy; cy += 1 + PN_GAP;
    P->user_y = cy;
    P->power    = rect_make(ix + inner - 30, cy, 30, 30);
    P->lock     = rect_make(ix + inner - 30 - 4 - 30, cy, 30, 30);
    P->settings = rect_make(ix + inner - 30 - 4 - 30 - 4 - 30, cy, 30, 30);
}

static void panel_tile(rect_t r, ui_glyph_t g, const char *label, const char *sub, bool on) {
    u32 pop = g_theme->pop;
    u32 bg = on ? tk_soft(pop) : (over(r) ? g_theme->hover2 : g_theme->card);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, bg);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, on ? tk_line(pop) : tk_hair(bg));
    ui_glyph(g, r.x + 12, r.y + (r.h - 18) / 2, 18, on ? g_theme->ac_tx : g_theme->ink);
    i32 tx = r.x + 12 + 18 + 10, h1 = line_h(1), h0 = line_h(0);
    i32 ty = r.y + (r.h - h1 - h0 + 2) / 2;
    gfx_str_role_fit(tx, ty, r.x + r.w - 8 - tx, label, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role_fit(tx, ty + h1 - 2, r.x + r.w - 8 - tx, sub, g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

static void panel_slider(rect_t r, ui_glyph_t g, u32 pct) {
    ui_glyph(g, r.x - 26, r.y + (r.h - 16) / 2, 16, g_theme->dim);
    ui_slider(r, pct, UI_NORMAL);
    char v[8]; ksprintf(v, "%u", pct);
    gfx_str_role(r.x + r.w + 40 - text_w(v, 0, FONT_W_REGULAR), r.y + (r.h - line_h(0)) / 2, v, g_theme->dim,
                 FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

static void panel_draw(void) {
    panel_t P;
    panel_layout(&P);
    u32 pop = g_theme->pop;
    i32 ix = P.panel.x + PN_PAD, inner = PN_W - 2 * PN_PAD;
    ui_pop(P.panel);

    bool focus = wm_flow_focus(g_current_desktop);
    panel_tile(P.tile[0], g_theme->is_dark ? UI_GLYPH_MOON : UI_GLYPH_SUN, g_theme->is_dark ? "Dusk" : "Daylight",
               "Theme", g_theme->is_dark);
    panel_tile(P.tile[1], UI_GLYPH_FOCUS, "Focus", focus ? "Holding notifications" : "Off", focus);
    {
        char sub[32];
        bool up = net_is_up();
        if (up) { u32 ip = net_get_ip(); ksprintf(sub, "%d.%d.%d.%d", (int)((ip >> 24) & 0xFF), (int)((ip >> 16) & 0xFF), (int)((ip >> 8) & 0xFF), (int)(ip & 0xFF)); }
        else kstrcpy(sub, "Not connected");
        panel_tile(P.tile[2], UI_GLYPH_WIRED, "Ethernet", sub, up);
    }
    panel_tile(P.tile[3], UI_GLYPH_CAMERA, "Screenshot", "Saves to Pictures", false);

    if (P.has_vol) panel_slider(P.vol, mixer_master_muted() ? UI_GLYPH_MUTE : UI_GLYPH_SOUND,
                                mixer_master_muted() ? 0u : (u32)mixer_master_volume());
    panel_slider(P.bright, UI_GLYPH_SUN, gui_brightness());

    gfx_hline(ix, P.rule1, inner, tk_hair(pop));
    ui_label(ix, P.clear.y + (28 - line_h(0)) / 2, "Notifications");
    if (P.n) ui_button(P.clear, "Clear all", UI_BTN_GHOST, over(P.clear) ? UI_HOVER : UI_NORMAL);
    if (!P.n)
        gfx_str_role(ix + 4, P.notes_y + 2, "You're all caught up.", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    for (u32 i = 0; i < P.n; i++) {
        rect_t r = P.note[i];
        const notify_item_t *n = &P.items[i];
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, g_theme->card);
        ui_app_icon(ui_icon_for_app(n->app), r.x + 12, r.y + 10, 26);
        i32 tx = r.x + 12 + 26 + 10, tw = r.w - (tx - r.x) - 10 - 24 - 6, y = r.y + 10;
        gfx_str_role_fit(tx, y, tw, n->title[0] ? n->title : n->app_name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        y += line_h(1);
        gfx_str_role_fit(tx, y, tw, n->body, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += line_h(1) + 2;
        char from[64];
        if (n->held && n->flow < wm_desktop_count()) ksprintf(from, "%s  -  waiting in %s", n->when, wm_desktop_name(n->flow));
        else ksprintf(from, "%s  -  %s", n->app_name, n->when);
        gfx_str_role_fit(tx, y, tw, from, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        ui_icon_button(P.note_x[i], UI_GLYPH_CLOSE, over(P.note_x[i]) ? UI_HOVER : UI_NORMAL, false);
    }

    gfx_hline(ix, P.rule2, inner, tk_hair(pop));
    {
        const char *name = user_current_name();
        if (!name || !name[0]) name = "Guest";
        char ini[2] = { (char)((name[0] >= 'a' && name[0] <= 'z') ? name[0] - 32 : name[0]), 0 };
        gfx_circle_fill(ix + 15, P.user_y + 15, 15, g_theme->ac);
        gfx_str_role(ix + 15 - text_w(ini, 1, FONT_W_BOLD) / 2, P.user_y + (30 - line_h(1)) / 2, ini, g_theme->ac_ink,
                     FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(ix + 30 + 8, P.user_y + (30 - line_h(1)) / 2, P.settings.x - 8 - (ix + 38), name, g_theme->ink,
                         FONT_ROLE_UI, 1, FONT_W_BOLD);
        ui_icon_button(P.settings, UI_GLYPH_SLIDERS, over(P.settings) ? UI_HOVER : UI_NORMAL, false);
        ui_icon_button(P.lock, UI_GLYPH_LOCK, over(P.lock) ? UI_HOVER : UI_NORMAL, false);
        ui_icon_button(P.power, UI_GLYPH_POWER, over(P.power) ? UI_HOVER : UI_NORMAL, false);
    }
}

static u32 slider_pct(rect_t r, i32 mx, u32 lo) {
    i32 v = ((mx - r.x) * 100) / (r.w > 0 ? r.w : 1);
    if (v < (i32)lo) v = (i32)lo;
    if (v > 100) v = 100;
    return (u32)v;
}

/* Pointer inside the Panel: slider drags, tiles, notifications, the user row. */
static void panel_mouse(mouse_t *m) {
    panel_t P;
    panel_layout(&P);
    rect_t vr = rect_make(P.vol.x - 8, P.vol.y, P.vol.w + 16, P.vol.h);
    rect_t br = rect_make(P.bright.x - 8, P.bright.y, P.bright.w + 16, P.bright.h);
    if (m->left_clicked) {
        if (P.has_vol && over(vr)) s_drag = 1;
        else if (over(br)) s_drag = 2;
    }
    if (!m->left) {
        if (s_drag == 2) settings_set_brightness(gui_brightness());   /* save once, on release */
        s_drag = 0;
    }
    if (s_drag == 1) { mixer_set_master_muted(false); mixer_set_master_volume((int)slider_pct(P.vol, m->x, 0)); return; }
    if (s_drag == 2) { gui_brightness_set(slider_pct(P.bright, m->x, 10)); return; }
    if (!m->left_clicked) return;

    if (over(P.tile[0])) {
        app_settings_apply_theme(g_theme->is_dark ? 1u : 0u);
    } else if (over(P.tile[1])) {
        wm_flow_set_focus(g_current_desktop, !wm_flow_focus(g_current_desktop));
    } else if (over(P.tile[2])) {
        s_pop = POP_NONE;
        shell_launch(APP_SETTINGS, "Settings");
    } else if (over(P.tile[3])) {
        s_pop = POP_NONE;
        screenshot_request(SHOT_FULL);
    } else if (P.n && over(P.clear)) {
        notify_clear_all();
    } else if (over(P.settings)) {
        s_pop = POP_NONE;
        shell_launch(APP_SETTINGS, "Settings");
    } else if (over(P.lock)) {
        s_pop = POP_NONE;
        g_lock_request = true;
    } else if (over(P.power)) {
        s_pop = POP_NONE;
        if (session_power_menu(m, false) == POWER_LOGOUT) g_session_action = SESSION_ACT_LOGOUT;
    } else {
        for (u32 i = 0; i < P.n; i++)
            if (over(P.note_x[i])) { notify_dismiss(P.items[i].id); return; }
    }
}

/* ---- Entry points --------------------------------------------------------------------------- */
void shelf_popovers_draw(void) {
    if (s_pop == POP_FLOW) flowmenu_draw();
    else if (s_pop == POP_PANEL) panel_draw();
    else if (s_pop == POP_PIP) pippop_draw();
}

/* Tracks the pointer and handles the Shelf and its popovers. Returns true when
 * the event belongs to the shell (the pointer is on the Shelf or a popover is
 * open), so nothing underneath should see it. */
bool shelf_handle_mouse(mouse_t *m) {
    s_mx = m->x; s_my = m->y;
    s_pressed = m->left;
    if (shelf_hidden()) { s_pop = POP_NONE; return false; }
    shelf_t L;
    shelf_layout(&L);
    bool on_bar = rect_contains(L.bar, m->x, m->y);

    if (s_pop != POP_NONE) {
        rect_t pr;
        if (s_pop == POP_FLOW)     { flowmenu_t F; flowmenu_layout(&F); pr = F.panel; }
        else if (s_pop == POP_PIP) { pippop_t P; pippop_layout(&P); pr = P.panel; }
        else                       { panel_t P; panel_layout(&P); pr = P.panel; }
        if (s_drag || rect_contains(pr, m->x, m->y)) {
            if (s_pop == POP_FLOW) { if (m->left_clicked) flowmenu_click(); }
            else if (s_pop == POP_PIP) { if (m->left_clicked) pippop_click(); }
            else panel_mouse(m);
            return true;
        }
        if (!m->left) s_drag = 0;
        if (m->left_clicked || m->right_clicked) {
            if (!on_bar) { s_pop = POP_NONE; return true; }      /* a click outside only closes the menu */
        } else return true;
    }
    if (!on_bar) return false;
    if (m->right_clicked) {                           /* an app: pin it to this Flow, or unpin it */
        for (int i = 0; i < L.n; i++) {
            if (!over(L.slots[i].rect)) continue;
            app_id_t app = L.slots[i].app;
            char msg[112];
            const char *flow = wm_desktop_name(g_current_desktop);
            if (app == APP_SCRIPT) { notify_push("Shelf", "Installed apps open from Home and cannot be pinned yet.", g_theme->ac); return true; }
            int r = pins_toggle(g_current_desktop, app);
            if (r < 0) ksprintf(msg, "%s already has %u pinned apps. Unpin one first.", flow, (u32)SP_PIN_MAX);
            else if (r) ksprintf(msg, "%s is pinned to %s.", shell_app_name(app), flow);
            else ksprintf(msg, "%s is unpinned from %s.", shell_app_name(app), flow);
            notify_push("Shelf", msg, g_theme->ac);
            return true;
        }
        return true;
    }
    if (!m->left_clicked) return true;

    if (over(L.home))   { s_pop = POP_NONE; launcher_open = !launcher_open; return true; }
    if (over(L.pill))   { pop_open(POP_FLOW); return true; }
    if (over(L.status)) { pop_open(POP_PANEL); return true; }
    if (L.has_later && over(L.later)) { pop_open(POP_PANEL); return true; }
    if (L.has_pip && over(L.pip)) { s_pip_len = 0; s_pip_q[0] = 0; s_pip_reply[0] = 0; pop_open(POP_PIP); return true; }
    if (L.has_focus && over(L.focus)) { wm_flow_set_focus(g_current_desktop, false); return true; }
    for (int i = 0; i < L.n; i++) {
        if (!over(L.slots[i].rect)) continue;
        window_t *w = L.slots[i].win;
        s_pop = POP_NONE;
        launcher_open = false;
        /* Click to open, focus or tuck away. Shift-click opens another window
         * of an app that can have several; with several open, a click on the
         * one in front moves to the next. */
        app_id_t app = L.slots[i].app;
        if (keyboard_shift_held() && wm_app_multi(app)) { shell_launch_new(app); return true; }
        window_t *front = NULL, *next = NULL; u32 count = 0;
        for (int k = 0; k < MAX_WINDOWS; k++) {
            window_t *o = wm_get_window(k);
            if (!o || !o->active || o->app != app || !wm_on_current_desktop(o)) continue;
            count++;
            if (o->focused && !o->minimized) front = o;
        }
        if (front && count > 1) {
            bool after = false;
            for (int pass = 0; pass < 2 && !next; pass++)
                for (int k = 0; k < MAX_WINDOWS; k++) {
                    window_t *o = wm_get_window(k);
                    if (o == front) { after = true; continue; }
                    if (after && o && o->active && o->app == app && wm_on_current_desktop(o)) { next = o; break; }
                }
            if (next) { if (next->minimized) wm_minimize(next); else wm_focus(next); return true; }
        }
        if (front) wm_minimize(front);
        else if (w) { if (w->minimized) wm_minimize(w); else wm_focus(w); }
        else shell_launch(app, shell_app_name(app));
        return true;
    }
    s_pop = POP_NONE;
    return true;
}

/* Kept for callers that only want pointer tracking. */
void taskbar_handle_mouse(mouse_t *m) { s_mx = m->x; s_my = m->y; }

bool taskbar_contains(i32 x, i32 y) {
    return !shelf_hidden() && y >= (i32)SCREEN_H - SH_H && x >= 0 && x < (i32)SCREEN_W;
}

/* Steps the popover's arrival; true while it is still moving. The Shelf itself
 * never hides (only a true-fullscreen game takes the whole screen). */
bool taskbar_animate(const mouse_t *m) {
    (void)m;
    if (!s_pop_ready || s_pop == POP_NONE) return false;
    u32 now = timer_ms();
    spring_step(&s_pop_sp, motion_scale(now - s_pop_ms));
    s_pop_ms = now;
    return !spring_settled(&s_pop_sp) || s_pop == POP_PIP;      /* Pip's caret blinks */
}

/* Where an app's Shelf icon is right now: the point its window travels to when
 * it is minimized and comes back from. */
bool taskbar_slot_rect(app_id_t app, rect_t *out) {
    if (shelf_hidden()) return false;
    shelf_t L;
    shelf_layout(&L);
    for (int i = 0; i < L.n; i++)
        if (L.slots[i].app == app) { *out = L.slots[i].rect; return true; }
    return false;
}

bool shelf_key(char c) {
    if (s_pop != POP_NONE && c == 27) { s_pop = POP_NONE; return true; }
    if (s_pop == POP_PIP) {                    /* the popover's field has the keyboard */
        if (c == '\n' || c == 13) { if (s_pip_len) { pip_run(s_pip_q); s_pip_len = 0; s_pip_q[0] = 0; } }
        else if (c == '\b') { if (s_pip_len) s_pip_q[--s_pip_len] = 0; }
        else if (c >= 32 && c <= 126 && s_pip_len < sizeof s_pip_q - 1) { s_pip_q[s_pip_len++] = c; s_pip_q[s_pip_len] = 0; }
        return true;
    }
    return false;
}
