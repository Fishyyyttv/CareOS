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
#include "canvas.h"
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
#include "nightlight.h"
#include "../apps/clock_tools.h"
#include "../apps/usearch.h"
#include "../apps/search_core.h"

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

enum { POP_NONE = 0, POP_FLOW, POP_PANEL, POP_PIP, POP_CLOCK, POP_NOTES };
/* The Notification Center popover (gui/notif_center.c). */
rect_t notif_center_rect(rect_t bell, i32 rise);
void   notif_center_draw(rect_t bell, i32 rise, i32 mx, i32 my);
int    notif_center_mouse(rect_t bell, i32 rise, mouse_t *m);
void   notif_center_frame(bool open);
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
        case APP_CALENDAR: return "Calendar";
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

/* Interface cues (Home, Flow switch, snap, Trash). The old synthesised cues
 * are gone: CareOS only plays the recorded sounds in assets/sounds, and none
 * of those is meant for these, so they stay silent. */
void shell_sound(int which) { (void)which; }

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
        else { wm_focus(w); canvas_reveal(w); }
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
    rect_t bar, home, overview, pill, status, clock, focus, later, pip, bell;
    bool   has_focus, has_later, has_pip, net, sound, night;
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
/* Text whose baseline sits `base` px below `top` (the design's line boxes are
 * tighter than the font's own line height, so the Shelf places by baseline). */
static i32 at_base(i32 top, i32 base, u32 slot, font_weight_t w) { return top + base - gfx_role_baseline(FONT_ROLE_UI, slot, w); }
/* One line of text centred by ink in a design line box. */
static void str_box(i32 x, i32 box_y, i32 box_h, i32 maxw, const char *s, u32 fg, u32 slot, font_weight_t w) {
    gfx_str_role_fit(x, gfx_role_label_y(box_y, box_h, FONT_ROLE_UI, slot, FONT_W_REGULAR), maxw, s, fg, FONT_ROLE_UI, slot, w);
}

/* "11:56 PM", or "23:56" when the user picked the 24-hour clock in Settings. */
static void fmt_time(i32 h, i32 m, char *out) {
    const careos_settings_t *cfg = settings_get();
    if (cfg && cfg->clock_24h) { ksprintf(out, "%02d:%02d", (int)h, (int)m); return; }
    int h12 = (int)h % 12; if (h12 == 0) h12 = 12;
    ksprintf(out, "%d:%02d %s", h12, (int)m, h >= 12 ? "PM" : "AM");
}

/* Close button of a card or toast: 24 px, a 12 px x (the design's .ib 24). */
static void close_btn(rect_t r, u32 under) {
    bool h = rect_contains(r, s_mx, s_my);
    if (h) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(under));
    ui_glyph(UI_GLYPH_CLOSE, r.x + (r.w - 12) / 2, r.y + (r.h - 12) / 2, 12, h ? g_theme->ink : g_theme->dim);
}

static void str_dotted(i32 x, i32 y, const char *a, const char *b, u32 fg, u32 slot, font_weight_t w);

static void shelf_layout(shelf_t *L) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    kmemset(L, 0, sizeof *L);
    L->bar = rect_make(0, sh - SH_H, sw, SH_H);
    i32 x = SH_PAD, cy = L->bar.y + SH_H / 2;
    L->home = rect_make(x, cy - SH_HOME / 2, SH_HOME, SH_HOME);       x += SH_HOME + SH_GAP;
    L->overview = rect_make(x, cy - SH_HOME / 2, SH_HOME, SH_HOME);   x += SH_HOME + SH_GAP;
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
    fmt_time((i32)t.hour, (i32)t.minute, L->time_s);
    ksprintf(L->date_s, "%s %s %d", DAYS[clock_day_of_week((i32)t.year, (i32)t.month, (i32)t.day)],
             (t.month >= 1 && t.month <= 12) ? MONS[t.month - 1] : "", (int)t.day);

    /* Two buttons, as in the design: status glyphs (opens the Panel) and the
     * two-line clock (opens the clock popover). Only real devices show. */
    L->net = net_is_up();
    L->sound = mixer_has_backend();
    L->night = nightlight_active_now();
    i32 cw = text_w(L->time_s, 1, FONT_W_BOLD), dw = text_w(L->date_s, 0, FONT_W_REGULAR);
    if (dw > cw) cw = dw;
    i32 rx = sw - SH_PAD - (cw + 20);
    L->clock = rect_make(rx, cy - SH_STATUS_H / 2, cw + 20, SH_STATUS_H);
    i32 ng = (L->net ? 1 : 0) + (L->sound ? 1 : 0) + (L->night ? 1 : 0);
    if (ng == 0) ng = 1;                                   /* the Panel stays reachable: a sliders glyph */
    i32 stw = 20 + ng * 16 + (ng - 1) * 12;
    rx -= SH_GAP + stw;
    L->status = rect_make(rx, cy - SH_STATUS_H / 2, stw, SH_STATUS_H);
    /* The bell: the Notification Center, with a dot while something is unread. */
    rx -= SH_GAP + SH_STATUS_H;
    L->bell = rect_make(rx, cy - SH_STATUS_H / 2, SH_STATUS_H, SH_STATUS_H);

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
    /* .chip: 28 tall, 14 radius, --card on a --line edge, 12.5 px semibold --tx2;
     * .chip.ac: --ac-soft, --ac-tx, no edge. */
    u32 under = g_theme->shelf;
    u32 bg = accent ? tk_soft(under) : (over(r) ? g_theme->hover2 : g_theme->card);
    u32 fg = accent ? g_theme->ac_tx : g_theme->dim;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, r.h / 2, bg);
    if (!accent) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, r.h / 2, tk_hair(under));
    ui_glyph(g, r.x + 10, r.y + (r.h - 13) / 2, 13, fg);
    gfx_str_role(r.x + 10 + 13 + 6, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

void taskbar_draw(void) {
    if (shelf_hidden()) return;
    shelf_t L;
    shelf_layout(&L);
    u32 shelf = g_theme->shelf;

    if (!gfx_glass_rect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, 0, shelf, theme_glass().panel))
        gfx_rect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, shelf);
    gfx_hline(L.bar.x, L.bar.y, L.bar.w, tk_hair(shelf));

    /* Home: the CareOS mark in the Flow accent. */
    if (launcher_open)       gfx_rect_rounded(L.home.x, L.home.y, L.home.w, L.home.h, TK_R_SHELF, tk_soft(shelf));
    else if (over(L.home))   gfx_rect_rounded(L.home.x, L.home.y, L.home.w, L.home.h, TK_R_SHELF, tk_hover(shelf));
    ui_care_logo(L.home.x + (L.home.w - 24) / 2, L.home.y + (L.home.h - 24) / 2, 24);

    /* Overview: every window of this Flow (Ctrl Up does the same). */
    {
        rect_t r = L.overview;
        bool on = overview_open(), h = over(r);
        if (on)     gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_SHELF, tk_soft(shelf));
        else if (h) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_SHELF, tk_hover(shelf));
        ui_glyph(UI_GLYPH_OVERVIEW, r.x + (r.w - 20) / 2, r.y + (r.h - 20) / 2, 20, on ? g_theme->ac_tx : g_theme->dim);
    }

    /* Flow pill: names the context and switches it. 132 x 36, 10 radius,
     * padding 12 / 10, a 9 px accent dot, the name in semibold, an up chevron. */
    {
        rect_t r = L.pill;
        u32 bg = (over(r) || s_pop == POP_FLOW) ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, bg);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hair(shelf));
        ui_dot(r.x + 12 + 4, r.y + r.h / 2, 4, g_theme->ac);
        gfx_str_role_fit(r.x + 12 + 9 + 9, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), r.w - 30 - 10 - 14 - 9,
                         wm_desktop_name(g_current_desktop), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        ui_glyph(UI_GLYPH_CHEVRON_U, r.x + r.w - 10 - 14, r.y + (r.h - 14) / 2, 14, g_theme->ink);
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
        /* Running mark: 3 px tall, 3 px off the button's bottom; 5 px --tx3 when
         * running, 16 px accent when in front. It moves with the hover lift. */
        i32 cx = r.x + r.w / 2, my = r.y + r.h - 3 - 3 - lift;
        if (act)    gfx_rect_rounded(cx - 8, my, 16, 3, 1, g_theme->ac);
        else if (w) gfx_rect_rounded(cx - 2, my, 5, 3, 1, g_theme->tx3);
    }

    /* Right zone. */
    if (L.has_focus) draw_chip(L.focus, UI_GLYPH_FOCUS, "Focus", true);
    if (L.has_later) draw_chip(L.later, UI_GLYPH_BELL, L.later_s, false);
    if (L.has_pip) {
        if (over(L.pip) || s_pop == POP_PIP) gfx_rect_rounded(L.pip.x, L.pip.y, L.pip.w, L.pip.h, TK_R_SHELF, tk_hover(shelf));
        pip_draw(L.pip.x + 4, L.pip.y + 4, 36, (u32)pip_mood(), !pip_brain()->anim);
    }
    {   /* The bell: a moon while Do Not Disturb is on; an accent dot for unread. */
        rect_t r = L.bell;
        bool on = s_pop == POP_NOTES;
        if (on) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, tk_soft(shelf));
        else if (over(r)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hover(shelf));
        i32 gx = r.x + (r.w - 18) / 2, gy = r.y + (r.h - 18) / 2;
        ui_glyph(notify_dnd() ? UI_GLYPH_MOON : UI_GLYPH_BELL, gx, gy, 18, on ? g_theme->ac_tx : g_theme->dim);
        if (notify_unread_count() && !on) {
            ui_dot(gx + 15, gy + 2, 5, shelf);              /* a ring in the Shelf colour */
            ui_dot(gx + 15, gy + 2, 3, g_theme->ac);
        }
    }
    {   /* .status: 40 tall, padding 10, 12 px gaps, 16 px glyphs in --tx2. */
        rect_t r = L.status;
        if (over(r) || s_pop == POP_PANEL) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hover(shelf));
        i32 x = r.x + 10, gy = r.y + (r.h - 16) / 2;
        if (L.net)   { ui_glyph(UI_GLYPH_WIRED, x, gy, 16, g_theme->dim); x += 16 + 12; }
        if (L.sound) { ui_glyph(mixer_master_muted() ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, x, gy, 16, g_theme->dim); x += 16 + 12; }
        if (L.night) { ui_glyph(UI_GLYPH_NIGHT, x, gy, 16, g_theme->dim); x += 16 + 12; }
        if (!L.net && !L.sound && !L.night) ui_glyph(UI_GLYPH_SLIDERS, x, gy, 16, g_theme->dim);
    }
    {   /* .clkb: time 13 px semibold --tx over the date 11.5 px --tx2, right-aligned,
         * line-height 1.15 (baselines 17 and 31 px into the 40 px button). */
        rect_t r = L.clock;
        if (over(r) || s_pop == POP_CLOCK) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_TILE, tk_hover(shelf));
        i32 right = r.x + r.w - 10;
        gfx_str_role(right - text_w(L.time_s, 1, FONT_W_BOLD), at_base(r.y, 17, 1, FONT_W_BOLD), L.time_s, g_theme->ink,
                     FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(right - text_w(L.date_s, 0, FONT_W_REGULAR), at_base(r.y, 31, 0, FONT_W_REGULAR), L.date_s, g_theme->dim,
                     FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    /* Tooltip: the app's name, 8 px above its target. */
    /* [data-tip]: 8 px above the target, padding 5 / 9, 7 radius, --pop on --line2,
     * --sh2, 12 px semibold. */
    if (s_pop == POP_NONE && !launcher_open) {
        const char *tip = NULL; rect_t at = L.overview;
        if (over(L.overview)) tip = "Overview";
        if (over(L.bell)) { tip = notify_dnd() ? "Notifications (Do Not Disturb)" : "Notifications"; at = L.bell; }
        for (int i = 0; i < L.n && !tip; i++)
            if (over(L.slots[i].rect)) { tip = shell_app_name(L.slots[i].app); at = L.slots[i].rect; }
        if (tip) {
            i32 tw = text_w(tip, 0, FONT_W_BOLD) + 18 + 2, th = 26;
            rect_t t = rect_make(at.x + at.w / 2 - tw / 2, at.y - 8 - th, tw, th);
            if (t.x < 4) t.x = 4;
            ui_shadow(t, 7, false);
            gfx_rect_rounded(t.x, t.y, t.w, t.h, TK_R(7), g_theme->pop);
            gfx_rect_rounded_outline(t.x, t.y, t.w, t.h, TK_R(7), tk_hair2(g_theme->pop));
            gfx_str_role(t.x + 10, gfx_role_label_y(t.y, th, FONT_ROLE_UI, 0, FONT_W_REGULAR), tip, g_theme->ink, FONT_ROLE_UI, 0, FONT_W_BOLD);
        }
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
void shelf_open_notifications(void) { if (s_pop != POP_NOTES) pop_open(POP_NOTES); }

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
    /* right: 240px; bottom: 60px; width 316; padding 14; gap 12; rows 2 px apart. */
    i32 h = PP_PAD + 64 + 12 + (P->has_reply ? 40 + 12 : 0) + 3 * TK_ROW_H + 2 * 2 + 12 + TK_FIELD_H + 12 + 28 + PP_PAD;
    i32 x = (i32)SCREEN_W - 240 - PP_W, y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();
    if (x < 8) x = 8;
    P->panel = rect_make(x, y, PP_W, h);
    i32 cy = y + PP_PAD + 64 + 12, ix = x + PP_PAD, iw = PP_W - 2 * PP_PAD;
    if (P->has_reply) { P->reply_y = cy; cy += 40 + 12; }
    for (int i = 0; i < 3; i++) { P->sugg[i] = rect_make(ix, cy, iw, TK_ROW_H); cy += TK_ROW_H + 2; }
    cy += 12 - 2;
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
        bool risky = sc_command_needs_confirm(r);     /* Restart, Shut down, Sign out */
        if (risky) {
            char ask[96];
            ksprintf(ask, "%s? Everything open will close.", r->title);
            if (dialog_confirm("Pip", ask, r->title, "Cancel") != DLG_YES) { kstrcpy(s_pip_reply, "Okay, I left it alone."); return; }
        }
        us_result_t pick = *r;
        if (risky) sc_command_run(&pick);            /* already asked: skip Search's own question */
        else us_activate(&pick, 0);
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
    gfx_rect_rounded(x, y, 64, 64, TK_R(16), g_theme->card);
    pip_draw(x + 4, y + 4, 56, (u32)pip_mood(), !pip_brain()->anim);
    gfx_str_role(x + 76, y + 12, pip_brain()->name[0] ? pip_brain()->name : "Pip", g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    gfx_str_role_fit(x + 76, y + 12 + line_h(2) + 2, iw - 76, "Tell me what to do and I'll do it here.", g_theme->dim,
                     FONT_ROLE_UI, 0, FONT_W_REGULAR);
    if (P.has_reply) {
        gfx_rect_rounded(x, P.reply_y, iw, 40, TK_R_TILE, tk_soft(pop));
        gfx_str_role_fit(x + 12, gfx_role_label_y(P.reply_y, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), iw - 24, s_pip_reply, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    for (int i = 0; i < 3; i++) ui_row(P.sugg[i], PIP_SUGG_G[i], PIP_SUGG[i], over(P.sugg[i]), false, pop);
    ui_field_frame(P.field, TK_R_BUTTON, true);
    i32 ty = gfx_role_label_y(P.field.y, P.field.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (s_pip_len) gfx_str_role_fit(P.field.x + 12, ty, P.field.w - 24, s_pip_q, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else gfx_str_role_fit(P.field.x + 12, ty, P.field.w - 24, "Tell Pip what to do: \"open files\", \"dark\"", g_theme->tx3,
                          FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if ((timer_ms() / 500) % 2 == 0) {
        i32 cw = s_pip_len ? text_w(s_pip_q, 1, FONT_W_REGULAR) : 0;
        if (cw < P.field.w - 24) gfx_rect(P.field.x + 12 + cw + 1, ty + 1, 2, line_h(1) - 2, g_theme->ac);
    }
    ui_dot(x + 4, P.hide.y + 14, 3, g_theme->success);
    str_dotted(x + 13, gfx_role_label_y(P.hide.y, 28, FONT_ROLE_UI, 0, FONT_W_REGULAR), "Local commands", "works offline", g_theme->tx3, 0, FONT_W_REGULAR);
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

typedef struct { rect_t panel, flows[TK_FLOW_MAX], focus, add, lsave, lrestore; u32 n; bool can_add, has_layout; } flowmenu_t;

static void flowmenu_layout(flowmenu_t *F) {
    kmemset(F, 0, sizeof *F);
    F->n = wm_desktop_count();
    if (F->n > TK_FLOW_MAX) F->n = TK_FLOW_MAX;
    F->can_add = wm_flow_can_add();
    F->has_layout = wm_flow_layout_exists(g_current_desktop);       /* daily/flows: saved layouts */
    i32 h = FM_PAD + FM_HEAD + (i32)F->n * FM_ROW + 11 + TK_ROW_H + (F->can_add ? TK_ROW_H : 0) + FM_PAD;
    h += TK_ROW_H + (F->has_layout ? TK_ROW_H : 0);
    i32 x = SH_PAD + 2 * (SH_HOME + SH_GAP), y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();   /* left: 100px, over the pill */
    F->panel = rect_make(x, y, FM_W, h);
    i32 ry = y + FM_PAD + FM_HEAD;
    for (u32 i = 0; i < F->n; i++) { F->flows[i] = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, FM_ROW); ry += FM_ROW; }
    ry += 11;
    F->focus = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, TK_ROW_H); ry += TK_ROW_H;
    F->lsave = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, TK_ROW_H); ry += TK_ROW_H;
    if (F->has_layout) { F->lrestore = rect_make(x + FM_PAD, ry, FM_W - 2 * FM_PAD, TK_ROW_H); ry += TK_ROW_H; }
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
        /* Meta: what is open there ("Editor, Terminal"), or "Nothing open". */
        char meta[96]; meta[0] = 0;
        {
            app_id_t seen[MAX_WINDOWS]; u32 ns = 0;
            for (int k = 0; k < MAX_WINDOWS; k++) {
                window_t *w = wm_get_window(k);
                if (!w || !w->active || w->desktop != i) continue;
                bool dup = false;
                for (u32 s = 0; s < ns; s++) if (seen[s] == w->app) { dup = true; break; }
                if (dup) continue;
                seen[ns++] = w->app;
                const char *nm = shell_app_name(w->app);
                if (kstrlen(meta) + kstrlen(nm) + 3 >= sizeof meta) break;
                if (meta[0]) kstrcat(meta, ", ");
                kstrcat(meta, nm);
            }
            if (!meta[0]) kstrcpy(meta, "Nothing open");
        }
        i32 tx = r.x + 10 + 9 + 10, h1 = line_h(1), h0 = line_h(0);
        i32 ty = r.y + (r.h - h1 - h0 + 2) / 2;
        char key[12];
        ksprintf(key, "Ctrl %u", i + 1);
        i32 kw = text_w(key, 0, FONT_W_REGULAR) + 12 + 6;
        gfx_str_role_fit(tx, ty, r.w - (tx - r.x) - kw - 16, wm_desktop_name(i), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(tx, ty + h1 - 2, r.w - (tx - r.x) - kw - 16, meta, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        ui_kbd(r.x + r.w - 10 - (kw - 6), r.y + (r.h - 20) / 2, key);
    }
    gfx_hline(F.panel.x + 12, F.focus.y - 6, F.panel.w - 24, tk_hair(pop));
    {
        char lab[DESK_NAME_MAX + 12];
        ksprintf(lab, "Focus in %s", wm_desktop_name(g_current_desktop));
        rect_t r = F.focus;
        if (over(r)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(pop));
        ui_glyph(UI_GLYPH_FOCUS, r.x + 10, r.y + (r.h - 16) / 2, 16, g_theme->dim);
        gfx_str_role_fit(r.x + 36, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), r.w - 36 - UI_TOGGLE_W - 20, lab,
                         over(r) ? g_theme->ink : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        ui_toggle(r.x + r.w - 10 - UI_TOGGLE_W, r.y + (r.h - UI_TOGGLE_H) / 2, wm_flow_focus(g_current_desktop), UI_NORMAL);
    }
    ui_row(F.lsave, UI_GLYPH_LAYERS, "Save this layout", over(F.lsave), false, pop);
    if (F.has_layout) ui_row(F.lrestore, UI_GLYPH_UNDO, "Restore saved layout", over(F.lrestore), false, pop);
    if (F.can_add) ui_row(F.add, UI_GLYPH_PLUS, "New Flow", over(F.add), false, pop);
}

static void flowmenu_click(void) {
    flowmenu_t F;
    flowmenu_layout(&F);
    for (u32 i = 0; i < F.n; i++)
        if (over(F.flows[i])) { wm_switch_desktop(i); s_pop = POP_NONE; return; }
    if (over(F.focus)) { wm_flow_set_focus(g_current_desktop, !wm_flow_focus(g_current_desktop)); return; }
    if (over(F.lsave)) { wm_flow_layout_cmd(g_current_desktop, true); s_pop = POP_NONE; return; }
    if (F.has_layout && over(F.lrestore)) { wm_flow_layout_cmd(g_current_desktop, false); s_pop = POP_NONE; return; }
    if (F.can_add && over(F.add)) { wm_desktop_new(); s_pop = POP_NONE; return; }
}

/* ---- Panel: quick settings + notifications ---------------------------------------------------
 * The design's quick panel (NxOS "panel"): six tiles in two columns, the volume
 * slider when a sound device exists, notifications grouped by app, the user
 * row. Real state only: the wired link, Focus, theme, Night light, screenshot,
 * Pip and the notification store. Brightness lives in Settings > Display. */
#define PN_W        352       /* .pop width 352 */
#define PN_PAD      12
#define PN_GAP      12
#define PN_TILE     58
#define PN_NOTE_MAX 6
#define PN_VOL_H    20
#define PN_HD_H     16        /* group header: 16 px icon, 12 px semibold --tx2 */
#define PN_LH_T     17        /* note title, 13 px */
#define PN_LH_B     16        /* note body, 12.5 px */
#define PN_LH_F     15        /* note footer, 11.5 px */

typedef struct {
    rect_t panel, tile[6], vol, clear;
    rect_t note[PN_NOTE_MAX], note_x[PN_NOTE_MAX];
    i32    hd_y[PN_NOTE_MAX];             /* the group header above note i, or -1 */
    u32    gcount[PN_NOTE_MAX];           /* notes in the group starting at i (0 inside a group) */
    u8     nbody[PN_NOTE_MAX];
    char   body[PN_NOTE_MAX][2][96];
    rect_t settings, lock, power;
    i32    rule1, rule2, head_y, none_y, user_y;
    bool   has_vol;
    u32    n;
    notify_item_t items[PN_NOTE_MAX];     /* display order: grouped by app, newest group first */
} panel_t;

/* "Connected · e1000": two strings with a drawn middle dot (the UI font is ASCII). */
static void str_dotted(i32 x, i32 y, const char *a, const char *b, u32 fg, u32 slot, font_weight_t w) {
    gfx_str_role(x, y, a, fg, FONT_ROLE_UI, slot, w);
    if (!b || !b[0]) return;
    i32 dx = x + text_w(a, slot, w) + 5, dy = y + gfx_role_baseline(FONT_ROLE_UI, slot, w) - 4;
    gfx_rect(dx, dy, 2, 2, fg);
    gfx_str_role(dx + 2 + 5, y, b, fg, FONT_ROLE_UI, slot, w);
}

/* Up to two lines of body text that fit w; the second is cut with "..." when drawn. */
static u32 wrap2(const char *s, i32 w, char out[2][96]) {
    out[0][0] = out[1][0] = 0;
    if (!s || !s[0]) return 0;
    u32 len = (u32)kstrlen(s), cut = 0, sp = 0;
    while (cut < len && cut < 95) {
        if (gfx_str_role_width_n(s, cut + 1, FONT_ROLE_UI, 1, FONT_W_REGULAR) > w) break;
        if (s[cut] == ' ') sp = cut;
        cut++;
    }
    if (cut >= len) { kstrncpy(out[0], s, 95); out[0][95] = 0; return 1; }
    if (sp > 0) cut = sp;
    kmemcpy(out[0], s, cut); out[0][cut] = 0;
    const char *rest = s + cut;
    while (*rest == ' ') rest++;
    kstrncpy(out[1], rest, 95); out[1][95] = 0;
    return out[1][0] ? 2 : 1;
}

static bool same_group(const notify_item_t *a, const notify_item_t *b) {
    return a->app == b->app && (a->app != APP_NONE || !kstrcmp(a->app_name, b->app_name));
}

/* .note: padding 10 / 12; title, body and footer 1 px apart, the footer 2 px more. */
static i32 note_h(u32 nb) { return 10 + PN_LH_T + (nb ? 1 + (i32)nb * PN_LH_B : 0) + 1 + 2 + PN_LH_F + 10; }

static void panel_layout(panel_t *P) {
    kmemset(P, 0, sizeof *P);
    P->has_vol = mixer_has_backend();
    i32 inner = PN_W - 2 * PN_PAD, tw = inner - 24 - 10 - 24;
    i32 fixed = PN_PAD + 3 * PN_TILE + 2 * 8 + PN_GAP + (P->has_vol ? PN_VOL_H + PN_GAP : 0)
              + 1 + PN_GAP + TK_BTN_SM_H + PN_GAP + PN_GAP + 1 + PN_GAP + TK_IB + PN_PAD;
    i32 room = (i32)SCREEN_H - SH_H - POP_GAP - 8 - fixed;

    /* Group the store by app, in order of each app's newest note; stop at the screen. */
    notify_item_t raw[PN_NOTE_MAX];
    u32 nr = notify_items(raw, PN_NOTE_MAX);
    bool used[PN_NOTE_MAX];
    for (u32 i = 0; i < PN_NOTE_MAX; i++) used[i] = false;
    i32 notes_h = 0;
    bool full = false;
    for (u32 i = 0; i < nr && !full; i++) {
        if (used[i]) continue;
        u32 start = P->n;
        for (u32 j = i; j < nr; j++) {
            if (used[j] || !same_group(&raw[i], &raw[j])) continue;
            u32 k = P->n;
            P->nbody[k] = (u8)wrap2(raw[j].body, tw, P->body[k]);
            i32 add = (k == start ? (k ? PN_GAP : 0) + PN_HD_H + 6 : 6) + note_h(P->nbody[k]);
            if (notes_h + add > room) { full = true; break; }
            notes_h += add;
            used[j] = true;
            P->items[k] = raw[j];
            P->n++;
        }
        if (P->n > start) P->gcount[start] = P->n - start;
    }
    if (!P->n) notes_h = 32;

    /* right edge over the status button (the design's right: 96px), bottom: 60px. */
    shelf_t L; shelf_layout(&L);
    i32 h = fixed + notes_h;
    i32 x = L.status.x + L.status.w - PN_W;
    if (x + PN_W > (i32)SCREEN_W - 8) x = (i32)SCREEN_W - 8 - PN_W;
    if (x < 8) x = 8;
    i32 y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();
    P->panel = rect_make(x, y, PN_W, h);

    i32 ix = x + PN_PAD, cy = y + PN_PAD, cw = (inner - 8) / 2;
    for (int i = 0; i < 6; i++)
        P->tile[i] = rect_make(ix + (i % 2) * (cw + 8), cy + (i / 2) * (PN_TILE + 8), cw, PN_TILE);
    cy += 3 * PN_TILE + 2 * 8 + PN_GAP;
    if (P->has_vol) { P->vol = rect_make(ix + 4 + 16 + 10, cy, inner - 4 - 16 - 10 - 10 - 30 - 4, PN_VOL_H); cy += PN_VOL_H + PN_GAP; }
    P->rule1 = cy; cy += 1 + PN_GAP;
    P->head_y = cy;
    i32 bw = text_w("Clear all", 1, FONT_W_BOLD) + 20;
    P->clear = rect_make(ix + inner - bw, cy, bw, TK_BTN_SM_H);
    cy += TK_BTN_SM_H + PN_GAP;
    if (!P->n) { P->none_y = cy; cy += 32; }
    for (u32 i = 0; i < P->n; i++) {
        if (P->gcount[i]) { if (i) cy += PN_GAP; P->hd_y[i] = cy; cy += PN_HD_H + 6; }
        else              { P->hd_y[i] = -1; cy += 6; }
        i32 nh = note_h(P->nbody[i]);
        P->note[i]   = rect_make(ix, cy, inner, nh);
        P->note_x[i] = rect_make(ix + inner - 12 - 24, cy + 10, 24, 24);
        cy += nh;
    }
    cy += PN_GAP;
    P->rule2 = cy; cy += 1 + PN_GAP;
    P->user_y = cy;
    P->power    = rect_make(ix + inner - TK_IB, cy, TK_IB, TK_IB);
    P->lock     = rect_make(P->power.x - 8 - TK_IB, cy, TK_IB, TK_IB);
    P->settings = rect_make(P->lock.x - 8 - TK_IB, cy, TK_IB, TK_IB);
}

/* .qtile: 58 tall, padding 12, 12 radius, --card on --line; on: --ac-soft on
 * --ac-line with the glyph in --ac-tx. Title 13 px semibold, sub 11.5 px at 80 %. */
static void panel_tile(rect_t r, ui_glyph_t g, const char *label, const char *sub, const char *sub2, bool on) {
    u32 pop = g_theme->pop;
    u32 bg = on ? tk_soft(pop) : (over(r) ? g_theme->hover2 : g_theme->card);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, bg);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, on ? tk_line(pop) : tk_hair(pop));
    ui_glyph(g, r.x + 12, r.y + (r.h - 18) / 2, 18, on ? g_theme->ac_tx : g_theme->ink);
    i32 tx = r.x + 12 + 18 + 10, tw = r.x + r.w - 12 - tx;
    str_box(tx, r.y + 11, 17, tw, label, g_theme->ink, 1, FONT_W_BOLD);
    u32 sc = ui_mix(bg, g_theme->ink, 204);
    i32 sy = gfx_role_label_y(r.y + 28, 15, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    if (sub2) str_dotted(tx, sy, sub, sub2, sc, 0, FONT_W_REGULAR);
    else gfx_str_role_fit(tx, sy, tw, sub, sc, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

static bool pip_on(void) { return pip_brain()->enabled && pip_brain()->show; }

static void panel_draw(void) {
    panel_t P;
    panel_layout(&P);
    u32 pop = g_theme->pop;
    i32 ix = P.panel.x + PN_PAD, inner = PN_W - 2 * PN_PAD;
    ui_pop(P.panel);

    /* Tiles, in the design's order: Wired, Focus / Theme, Night light / Screenshot, Pip. */
    {
        bool up = net_is_up();
        if (up && e1000_is_up()) panel_tile(P.tile[0], UI_GLYPH_WIRED, "Wired", "Connected", "e1000", true);
        else panel_tile(P.tile[0], UI_GLYPH_WIRED, "Wired", up ? "Connected" : "Not connected", NULL, up);
    }
    {
        bool focus = wm_flow_focus(g_current_desktop);
        char sub[DESK_NAME_MAX + 8];
        if (focus) ksprintf(sub, "On in %s", wm_desktop_name(g_current_desktop)); else kstrcpy(sub, "Off");
        panel_tile(P.tile[1], UI_GLYPH_FOCUS, "Focus", sub, NULL, focus);
    }
    panel_tile(P.tile[2], g_theme->is_dark ? UI_GLYPH_MOON : UI_GLYPH_SUN, g_theme->is_dark ? "Dusk" : "Daylight", "Theme", NULL, false);
    {
        bool on = nightlight_active_now();
        const char *sub = on ? "On" : (nightlight_enabled() && nightlight_scheduled()) ? "At sunset" : "Off";
        panel_tile(P.tile[3], UI_GLYPH_NIGHT, "Night light", sub, NULL, on);
    }
    panel_tile(P.tile[4], UI_GLYPH_SHOT, "Screenshot", "Saves to Pictures", NULL, false);
    panel_tile(P.tile[5], UI_GLYPH_PIP, "Pip", pip_on() ? "In the Shelf" : "Hidden", NULL, pip_on());

    /* Volume: padding 0 4, 16 px glyph, the range, the value 30 px wide right-aligned. */
    if (P.has_vol) {
        u32 pct = mixer_master_muted() ? 0u : (u32)mixer_master_volume();
        ui_glyph(mixer_master_muted() ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, ix + 4, P.vol.y + (PN_VOL_H - 16) / 2, 16, g_theme->dim);
        ui_slider(P.vol, pct, UI_NORMAL);
        char v[8]; ksprintf(v, "%u", pct);
        gfx_str_role(ix + inner - 4 - text_w(v, 1, FONT_W_REGULAR), gfx_role_label_y(P.vol.y, PN_VOL_H, FONT_ROLE_UI, 1, FONT_W_REGULAR), v,
                     g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }

    gfx_hline(ix, P.rule1, inner, tk_hair(pop));
    ui_label(ix, gfx_role_label_y(P.head_y, TK_BTN_SM_H, FONT_ROLE_UI, 0, FONT_W_BOLD), "Notifications");
    if (P.n) ui_button(P.clear, "Clear all", UI_BTN_GHOST, over(P.clear) ? UI_HOVER : UI_NORMAL);
    else str_box(ix + 4, P.none_y + 6, 16, inner - 8, "You're all caught up.", g_theme->tx3, 1, FONT_W_REGULAR);

    for (u32 i = 0; i < P.n; i++) {
        const notify_item_t *n = &P.items[i];
        if (P.hd_y[i] >= 0) {                     /* .ngrp .hd: icon 16, name, "2 new" */
            i32 hy = P.hd_y[i], hx = ix + 4;
            ui_app_icon(ui_icon_for_app(n->app), hx, hy, 16);
            char cnt[12]; cnt[0] = 0;
            if (P.gcount[i] > 1) ksprintf(cnt, "%u new", P.gcount[i]);
            i32 cwid = cnt[0] ? text_w(cnt, 0, FONT_W_REGULAR) : 0;
            str_box(hx + 16 + 8, hy, PN_HD_H, inner - 8 - 24 - cwid - 8, n->app_name, g_theme->dim, 0, FONT_W_BOLD);
            if (cnt[0]) str_box(ix + inner - 4 - cwid, hy, PN_HD_H, cwid + 2, cnt, g_theme->tx3, 0, FONT_W_REGULAR);
        }
        rect_t r = P.note[i];
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, g_theme->card);
        i32 tx = r.x + 12, tw = r.w - 12 - 10 - 24 - 12, y = r.y + 10;
        str_box(tx, y, PN_LH_T, tw, n->title[0] ? n->title : n->app_name, g_theme->ink, 1, FONT_W_BOLD);
        y += PN_LH_T;
        if (P.nbody[i]) {
            y += 1;
            for (u32 k = 0; k < P.nbody[i]; k++) { str_box(tx, y, PN_LH_B, tw, P.body[i][k], g_theme->dim, 1, FONT_W_REGULAR); y += PN_LH_B; }
        }
        y += 1 + 2;
        char from[48];
        if (n->held && n->flow != g_current_desktop && n->flow < wm_desktop_count()) ksprintf(from, "Held for %s", wm_desktop_name(n->flow));
        else if (n->held) kstrcpy(from, "Later");
        else {
            kstrncpy(from, n->when, sizeof from - 1); from[sizeof from - 1] = 0;
            if (from[0] >= 'a' && from[0] <= 'z') from[0] = (char)(from[0] - 32);
        }
        str_box(tx, y, PN_LH_F, tw, from, g_theme->tx3, 0, FONT_W_REGULAR);
        close_btn(P.note_x[i], g_theme->card);
    }

    gfx_hline(ix, P.rule2, inner, tk_hair(pop));
    {   /* 30 px avatar in the accent, the name in semibold, then Settings, Lock, Power. */
        const char *name = user_current_name();
        if (!name || !name[0]) name = "Guest";
        char ini[2] = { (char)((name[0] >= 'a' && name[0] <= 'z') ? name[0] - 32 : name[0]), 0 };
        gfx_circle_fill(ix + 15, P.user_y + 15, 15, g_theme->ac);
        gfx_str_role(ix + 15 - text_w(ini, 1, FONT_W_BOLD) / 2, gfx_role_label_y(P.user_y, TK_IB, FONT_ROLE_UI, 1, FONT_W_REGULAR), ini,
                     g_theme->ac_ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        str_box(ix + 30 + 8, P.user_y, TK_IB, P.settings.x - 8 - (ix + 38), name, g_theme->ink, 1, FONT_W_BOLD);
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

/* Pointer inside the Panel: the volume drag, tiles, notifications, the user row. */
static void panel_mouse(mouse_t *m) {
    panel_t P;
    panel_layout(&P);
    rect_t vr = rect_make(P.vol.x - 8, P.vol.y - 4, P.vol.w + 16, P.vol.h + 8);
    if (m->left_clicked && P.has_vol && over(vr)) s_drag = 1;
    if (!m->left) s_drag = 0;
    if (s_drag == 1) { mixer_set_master_muted(false); mixer_set_master_volume((int)slider_pct(P.vol, m->x, 0)); return; }
    if (!m->left_clicked) return;

    if (over(P.tile[0])) {
        s_pop = POP_NONE;
        shell_launch(APP_SETTINGS, "Settings");
    } else if (over(P.tile[1])) {
        wm_flow_set_focus(g_current_desktop, !wm_flow_focus(g_current_desktop));
    } else if (over(P.tile[2])) {
        app_settings_apply_theme(g_theme->is_dark ? 1u : 0u);
    } else if (over(P.tile[3])) {
        nightlight_set(!nightlight_enabled(), nightlight_strength(), nightlight_scheduled());
    } else if (over(P.tile[4])) {
        s_pop = POP_NONE;
        screenshot_request(SHOT_FULL);
    } else if (over(P.tile[5])) {                 /* Pip: in the Shelf, or hidden */
        pip_brain_t *b = pip_brain();
        if (pip_on()) b->show = false;
        else { b->enabled = true; b->show = true; }
        pip_mark_dirty(); pip_save_now();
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

/* ---- Clock popover: today, this month, and what is next ------------------------------------
 * The design's calPop: the weekday over the full date, a Sunday-first month
 * (other months' days dimmed, today in the accent, a dot under days with
 * events), then today's remaining events (or tomorrow's) and Open Calendar. */
#define CP_W      318
#define CP_PAD    14
#define CP_HEAD   46          /* 12.5 px weekday line + 24 px display date line */
#define CP_WD_H   22          /* .mm > span */
#define CP_CELL_H 26          /* .mm button */
#define CP_LBL_H  14
#define CP_AG_H   49          /* .agenda: padding 8, title 13 px + time 12 px */
#define CP_AG_MAX 4

typedef struct {
    rect_t panel, open, ag[CP_AG_MAX];
    i32    y, m, d, now_min, first, days, rows, gx, gy, cw;
    i32    rule_y, lbl_y, ag_y;
    u32    nev, ev[CP_AG_MAX];
    bool   tomorrow;
} clockpop_t;

static const char *const CP_MON[12] = { "January", "February", "March", "April", "May", "June", "July",
                                        "August", "September", "October", "November", "December" };

static void clockpop_layout(clockpop_t *C) {
    kmemset(C, 0, sizeof *C);
    rtc_time_t t; clock_read_local(&t);
    C->y = (i32)t.year; C->m = (i32)t.month; C->d = (i32)t.day;
    C->now_min = (i32)t.hour * 60 + (i32)t.minute;
    if (C->m < 1 || C->m > 12) C->m = 1;

    /* Today's events not yet over (an hour each), else tomorrow's. */
    u32 idx[16];
    u32 n = cal_day_events(&g_cal, C->y, C->m, C->d, idx, 16);
    for (u32 i = 0; i < n && C->nev < CP_AG_MAX; i++) {
        const cal_event_t *e = &g_cal.ev[idx[i]];
        if ((i32)e->hh * 60 + (i32)e->mm + 60 > C->now_min) C->ev[C->nev++] = idx[i];
    }
    if (!C->nev) {
        i32 ty = C->y, tm = C->m, td = C->d + 1;
        if (td > cal_days_in_month(ty, tm)) { td = 1; cal_add_months(&ty, &tm, 1); }
        n = cal_day_events(&g_cal, ty, tm, td, idx, 16);
        for (u32 i = 0; i < n && C->nev < CP_AG_MAX; i++) C->ev[C->nev++] = idx[i];
        C->tomorrow = C->nev > 0;          /* nothing either day: say "Today, nothing planned" */
    }

    C->first = cal_weekday(C->y, C->m, 1);
    C->days  = cal_days_in_month(C->y, C->m);
    C->rows  = (C->first + C->days + 6) / 7;
    i32 grid_h = CP_WD_H + 2 + C->rows * CP_CELL_H + (C->rows - 1) * 2;
    i32 ag_h = C->nev ? (i32)C->nev * CP_AG_H + ((i32)C->nev - 1) * 2 : 29;
    i32 h = CP_PAD + CP_HEAD + 12 + grid_h + 12 + 1 + 12 + CP_LBL_H + 8 + ag_h + 12 + TK_BTN_SM_H + CP_PAD;
    i32 x = (i32)SCREEN_W - 8 - CP_W, y = (i32)SCREEN_H - SH_H - POP_GAP - h + pop_rise();   /* right: 8px, bottom: 60px */
    C->panel = rect_make(x, y, CP_W, h);
    i32 ix = x + CP_PAD, inner = CP_W - 2 * CP_PAD;
    C->cw = (inner - 6 * 2) / 7;
    C->gx = ix + (inner - (7 * C->cw + 12)) / 2;
    C->gy = y + CP_PAD + CP_HEAD + 12;
    C->rule_y = C->gy + grid_h + 12;
    C->lbl_y = C->rule_y + 1 + 12;
    C->ag_y = C->lbl_y + CP_LBL_H + 8;
    for (u32 i = 0; i < C->nev; i++) C->ag[i] = rect_make(ix - 4, C->ag_y + (i32)i * (CP_AG_H + 2), inner + 8, CP_AG_H);
    i32 bw = 10 + 16 + 8 + text_w("Open Calendar", 1, FONT_W_BOLD) + 10;
    C->open = rect_make(ix, y + h - CP_PAD - TK_BTN_SM_H, bw, TK_BTN_SM_H);
}

static rect_t clockpop_cell(const clockpop_t *C, i32 k) {
    return rect_make(C->gx + (k % 7) * (C->cw + 2), C->gy + CP_WD_H + 2 + (k / 7) * (CP_CELL_H + 2), C->cw, CP_CELL_H);
}

static void clockpop_draw(void) {
    clockpop_t C; clockpop_layout(&C);
    static const char *const WDF[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *const WD[7] = { "S", "M", "T", "W", "T", "F", "S" };
    u32 pop = g_theme->pop;
    ui_pop(C.panel);
    i32 ix = C.panel.x + CP_PAD, inner = CP_W - 2 * CP_PAD, top = C.panel.y + CP_PAD;

    str_box(ix, top, 16, inner, WDF[cal_weekday(C.y, C.m, C.d) % 7], g_theme->dim, 1, FONT_W_BOLD);
    char date[32]; ksprintf(date, "%s %d, %d", CP_MON[C.m - 1], (int)C.d, (int)C.y);
    gfx_str_role(ix, gfx_role_label_y(top + 16, 30, FONT_ROLE_DISPLAY, 1, FONT_W_REGULAR), date, g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_REGULAR);

    for (i32 c = 0; c < 7; c++) {
        i32 tw = text_w(WD[c], 0, FONT_W_BOLD);
        gfx_str_role(C.gx + c * (C.cw + 2) + (C.cw - tw) / 2, gfx_role_label_y(C.gy, CP_WD_H, FONT_ROLE_UI, 0, FONT_W_BOLD), WD[c],
                     g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    i32 py = C.y, pm = C.m; cal_add_months(&py, &pm, -1);
    i32 ny = C.y, nm = C.m; cal_add_months(&ny, &nm, 1);
    i32 pdays = cal_days_in_month(py, pm);
    for (i32 k = 0; k < C.rows * 7; k++) {
        i32 d = k - C.first + 1, yy = C.y, mm = C.m;
        bool in = true;
        if (d < 1)            { d += pdays; yy = py; mm = pm; in = false; }
        else if (d > C.days)  { d -= C.days; yy = ny; mm = nm; in = false; }
        rect_t c = clockpop_cell(&C, k);
        bool today = in && d == C.d;
        if (today)        gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R(7), g_theme->ac);
        else if (over(c)) gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R(7), tk_hover(pop));
        char nb[4]; ksprintf(nb, "%d", (int)d);
        font_weight_t w = today ? FONT_W_BOLD : FONT_W_REGULAR;
        u32 fg = today ? g_theme->ac_ink : in ? g_theme->ink : g_theme->tx3;
        gfx_str_role(c.x + (c.w - text_w(nb, 0, w)) / 2, gfx_role_label_y(c.y, c.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), nb, fg, FONT_ROLE_UI, 0, w);
        if (cal_day_has_events(&g_cal, yy, mm, d)) {
            u32 dc = today ? g_theme->ac_ink : g_theme->ac;
            gfx_rect_rounded(c.x + c.w / 2 - 2, c.y + c.h - 3 - 4, 4, 4, 2, dc);
        }
    }

    gfx_hline(ix, C.rule_y, inner, tk_hair(pop));
    ui_label(ix, C.lbl_y, C.tomorrow ? "Tomorrow" : "Today");
    if (!C.nev) str_box(ix - 4 + 6, C.ag_y, 29, inner, "Nothing planned.", g_theme->tx3, 1, FONT_W_REGULAR);
    for (u32 i = 0; i < C.nev; i++) {
        const cal_event_t *e = &g_cal.ev[C.ev[i]];
        rect_t r = C.ag[i];
        if (over(r)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_BUTTON, tk_hover(pop));
        gfx_rect_rounded(r.x + 10, r.y + 8, 4, r.h - 16, 2, g_theme->ac);
        char tm[12], rel[16]; rel[0] = 0;
        fmt_time((i32)e->hh, (i32)e->mm, tm);
        if (!C.tomorrow) {
            i32 dm = (i32)e->hh * 60 + (i32)e->mm - C.now_min;
            if (dm <= 0) kstrcpy(rel, "Now");
            else if (dm < 60) ksprintf(rel, "in %d min", (int)dm);
            else ksprintf(rel, "in %d h%s", (int)(dm / 60), dm % 60 >= 30 ? " 30" : "");
        }
        i32 rw = rel[0] ? text_w(rel, 0, FONT_W_REGULAR) : 0;
        i32 tx = r.x + 10 + 4 + 10, tw = r.x + r.w - 10 - (rw ? rw + 10 : 0) - tx;
        str_box(tx, r.y + 8, 17, tw, e->title, g_theme->ink, 1, FONT_W_BOLD);
        str_box(tx, r.y + 8 + 17, 16, tw, tm, g_theme->dim, 0, FONT_W_REGULAR);
        if (rw) str_box(r.x + r.w - 10 - rw, r.y, r.h, rw + 2, rel, g_theme->tx3, 0, FONT_W_REGULAR);
    }
    {   /* .btn.sm, left-aligned: the Calendar icon and "Open Calendar". */
        rect_t b = C.open;
        gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R_CONTROL, over(b) ? g_theme->hover2 : g_theme->card);
        gfx_rect_rounded_outline(b.x, b.y, b.w, b.h, TK_R_CONTROL, tk_hair(pop));
        ui_app_icon(UI_ICON_CALENDAR, b.x + 10, b.y + (b.h - 16) / 2, 16);
        str_box(b.x + 10 + 16 + 8, b.y, b.h, b.w, "Open Calendar", g_theme->ink, 1, FONT_W_BOLD);
    }
}

static void clockpop_click(void) {
    clockpop_t C; clockpop_layout(&C);
    bool hit = over(C.open);
    for (u32 i = 0; i < C.nev && !hit; i++) hit = over(C.ag[i]);
    for (i32 k = 0; k < C.rows * 7 && !hit; k++) hit = over(clockpop_cell(&C, k));
    if (hit) { s_pop = POP_NONE; shell_launch(APP_CALENDAR, "Calendar"); }
}

void shelf_popovers_draw(void) {
    if (s_pop == POP_FLOW) flowmenu_draw();
    else if (s_pop == POP_PANEL) panel_draw();
    else if (s_pop == POP_PIP) pippop_draw();
    else if (s_pop == POP_CLOCK) clockpop_draw();
    else if (s_pop == POP_NOTES) { shelf_t L; shelf_layout(&L); notif_center_draw(L.bell, pop_rise(), s_mx, s_my); }
    notif_center_frame(s_pop == POP_NOTES);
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
        else if (s_pop == POP_CLOCK) { clockpop_t C; clockpop_layout(&C); pr = C.panel; }
        else if (s_pop == POP_NOTES) pr = notif_center_rect(L.bell, pop_rise());
        else                       { panel_t P; panel_layout(&P); pr = P.panel; }
        if (s_drag || rect_contains(pr, m->x, m->y)) {
            if (s_pop == POP_FLOW) { if (m->left_clicked) flowmenu_click(); }
            else if (s_pop == POP_PIP) { if (m->left_clicked) pippop_click(); }
            else if (s_pop == POP_CLOCK) { if (m->left_clicked) clockpop_click(); }
            else if (s_pop == POP_NOTES) { if (notif_center_mouse(L.bell, pop_rise(), m) == 2) s_pop = POP_NONE; }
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
    if (over(L.overview)) { s_pop = POP_NONE; launcher_open = false; overview_toggle(); return true; }
    if (over(L.clock))  { pop_open(POP_CLOCK); return true; }
    if (over(L.status)) { pop_open(POP_PANEL); return true; }
    if (over(L.bell))   { pop_open(POP_NOTES); return true; }
    if (L.has_later && over(L.later)) { pop_open(POP_NOTES); return true; }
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
            if (next) { if (next->minimized) wm_minimize(next); else { wm_focus(next); canvas_reveal(next); } return true; }
        }
        if (front) wm_minimize(front);
        else if (w) { if (w->minimized) wm_minimize(w); else { wm_focus(w); canvas_reveal(w); } }
        else shell_launch(app, shell_app_name(app));
        return true;
    }
    s_pop = POP_NONE;
    return true;
}

/* Kept for callers that only want pointer tracking. */
void taskbar_handle_mouse(mouse_t *m) { s_mx = m->x; s_my = m->y; }

/* The Shelf bar, for the heartbeat's damage (clock, status), and whether a
 * Shelf popover is open (then the heartbeat stays a whole frame). */
bool shelf_bar_rect(rect_t *out) {
    if (shelf_hidden()) return false;
    shelf_t L; shelf_layout(&L);
    *out = L.bar;
    return true;
}

/* Where Pip sits in the Shelf, for its animation's damage (v0.10). */
bool shelf_pip_rect(rect_t *out) {
    if (shelf_hidden()) return false;
    shelf_t L; shelf_layout(&L);
    if (!L.has_pip) return false;
    *out = L.pip;
    return true;
}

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
