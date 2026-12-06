/* =============================================================================
 * CareOS gui/wm.c  -- Window Manager v9
 *
 * Improvements over v4:
 *   - wm_open: single, clean init path per app. No double-init.
 *   - wm_close: marks slot free immediately; app cleanup called first.
 *             Also decrements open_count to keep cascade accurate.
 *   - wm_focus: correct z_order field. Clears ALL other focused flags.
 *   - wm_maximize: dedicated maximized + restore_rect fields.
 *   - wm_handle_mouse:
 *       * drag processed first (before click detection) -- fixes drag-stop bug
 *       * hit detection uses z_order
 *       * shared, non-overlapping left-side close/min/max targets
 *       * app click coords passed relative to client rect
 *       * NEW: edge/corner resizing with min size enforcement
 *   - wm_draw_all: z-sorted draw. Enhanced shadow on focused window.
 *   - Titlebar text: COL_TRANSPARENT bg (no black box).
 *   - Window cascade: new windows slightly offset so they don't perfectly stack.
 * ============================================================================= */
#include "clipboard.h"
#include "kernel.h"
#include "gui.h"
#include "appdb.h"
#include "ui.h"
#include "image.h"
#include "icon.h"
#include "font.h"
#include "window_chrome.h"
#include "pip/pip.h"
#include "shadow.h"
#include "desktops.h"
#include "flows.h"
#include "shellprefs.h"
#include "tokens.h"
#include "damage.h"
#include "inspect.h"
#include "appguard.h"      /* trust: a faulting app closes, the desktop stays */
#include "../apps/drafts.h"

static window_t windows[MAX_WINDOWS];
static u32 next_window_instance_id;
window_t *wm_get_window(int i) { if(i<0||i>=MAX_WINDOWS) return NULL; return &windows[i]; }
static u32      wm_next_z    = 1;
bool     launcher_open = false;
static u32      open_count    = 0;   /* for cascade offset */

/* -- Global clipboard ----------------------------------------------------- */
char g_clipboard[CLIPBOARD_SIZE] = {0};
u32  g_clipboard_len = 0;
bool g_clipboard_is_cut = false;

/* -- Multi-desktop -------------------------------------------------------- */
u32  g_current_desktop = 0;
static flows_t g_flows = { { 3, { "Develop", "Study", "Create" } },
                           { TK_AC_DEVELOP, TK_AC_STUDY, TK_AC_CREATE }, { 0 }, true, false, true, 0 };
#define g_desks (g_flows.desks)
void wm_center(window_t *w);
void wm_tile_all(void);
static bool s_desk_pending = false;     /* a switch the frame loop has not shown yet */
static u32  s_desk_from = 0;

/* Is w shown on the current workspace? (0xFF = sticky, on every workspace.)
 * Every focus/input path uses this: windows on other workspaces used to stay
 * focusable and clickable while invisible. */
bool wm_on_current_desktop(const window_t *w) {
    return w->desktop == g_current_desktop || w->desktop == 0xFF;
}

/* Last pointer position seen by wm_handle_mouse: an unfocused window with the
 * pointer near it may show hover effects, so it is drawn live, not cached. */
static i32 s_wm_mouse_x = -10000, s_wm_mouse_y = -10000;
/* The topmost window within 16 px of the pointer this frame (set by
 * wm_draw_all). Only it can show hover effects; windows below it cannot. */
static const window_t *s_wm_hover_top;

static u32 wm_theme_id(void) {
    /* Accent changes mutate the theme struct in place, so fold them in. */
    return (u32)(uintptr_t)g_theme ^ g_theme->primary ^ (g_theme->accent << 1) ^
           (g_theme->selection << 2) ^ g_theme->surface;
}

/* Apps whose pixels change on their own every frame or two. */
static bool wm_app_always_live(const window_t *w) {
    switch (w->app) {
    case APP_CLOCK: case APP_SYSMON: case APP_NETMON:
    case APP_DOOM: case APP_MAZE: case APP_3D: case APP_PIP:
        return true;
    case APP_BROWSER:
        return w->browser_loading || app_browser_live(w);   /* a playing video */
    default:
        return false;
    }
}

static wcache_action_t wm_cache_action(window_t *w, i32 wx, i32 wy, i32 wd, i32 ht, bool transition) {
    /* v0.10: a dragged window is a surface. Its pixels are captured on the
     * button-down frame (always a full frame) and blitted while it moves, so
     * dragging no longer re-runs the app's draw every frame. Live apps (video,
     * games) keep drawing; a capture needs the whole window on screen. */
    if (w->dragging && !transition && w->opacity == 255 && !wm_app_always_live(w)) {
        if (w->wcache.valid && w->wcache_px && w->wcache.w == wd && w->wcache.h == ht &&
            w->wcache.theme_id == wm_theme_id() && w->wcache.font_id == font_active_index())
            return WC_BLIT;
        bool on_screen = wx >= 0 && wy >= 0 && wx + wd <= (i32)SCREEN_W && wy + ht <= (i32)SCREEN_H;
        return on_screen ? WC_DRAW_AND_CAPTURE : WC_DRAW;
    }
    wcache_query_t q;
    kmemset(&q, 0, sizeof q);
    q.focused    = w->focused;
    q.animating  = transition || w->animating || w->opacity != 255;
    (void)wx; (void)wy;
    q.hover_near = (w == s_wm_hover_top);
    q.busy       = wm_app_always_live(w) || w->showing_snap_layouts ||
                   w->hover_edge != RESIZE_NONE || w->resizing || w->dragging;
    q.x = wx; q.y = wy; q.w = wd; q.h = ht;
    q.screen_w = (i32)SCREEN_W; q.screen_h = (i32)SCREEN_H;
    q.now_ms   = timer_ms();
    q.theme_id = wm_theme_id();
    q.font_id  = font_active_index();
    q.stagger_ms = (u32)((w - windows) * 97 % 400);
    wcache_action_t a = wcache_decide(&w->wcache, &q);
    if (a == WC_DRAW && w->focused && w->wcache_px) {       /* free RAM while focused */
        kfree(w->wcache_px); w->wcache_px = NULL;
    }
    if (a == WC_BLIT && !w->wcache_px) a = WC_DRAW;
    return a;
}

/* Damage a window's footprint, shadow included (v0.10 partial frames). */
void wm_damage_window(const window_t *w) {
    if (!w || !w->active || w->minimized) return;
    i32 m = WM_SHADOW_MARGIN;
    gui_damage(w->rect.x - m, w->rect.y - m, w->rect.w + 2 * m, w->rect.h + 2 * m + 24);
}

bool wm_drag_active(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].dragging) return true;
    return false;
}

static void wm_cache_capture(window_t *w, i32 wx, i32 wy, i32 wd, i32 ht) {
    if (w->wcache_px && (w->wcache.w != wd || w->wcache.h != ht)) {
        kfree(w->wcache_px); w->wcache_px = NULL;
    }
    if (!w->wcache_px) w->wcache_px = (u32 *)kmalloc((size_t)wd * (size_t)ht * 4u);
    if (!w->wcache_px) { w->wcache.valid = false; return; }
    /* A partial frame drew only its damage box; around it the back buffer
     * holds the finished frame, so a snapshot would bake other layers in. */
    if (gfx_frame_partial()) { w->wcache.valid = false; return; }
    gfx_snapshot_rect(wx, wy, wd, ht, w->wcache_px);
    wcache_query_t q;
    kmemset(&q, 0, sizeof q);
    q.w = wd; q.h = ht; q.now_ms = timer_ms();
    q.theme_id = wm_theme_id(); q.font_id = font_active_index();
    wcache_captured(&w->wcache, &q);
}

/* -- Idle tracking (for screensaver / auto-lock) -------------------------- */
u32  g_last_activity_tick = 0;

/* -- Desktop layer (CareOS Next) --------------------------------------------
 * A column of shortcuts at the top left (84 px tiles: a 52x44 glyph plate and
 * a 12 px label), and, when the Flow has no windows, the "<Flow> is empty"
 * message with a button that opens Home. Only shortcuts with something real
 * behind them. The greeting lives in Home now, not on the wallpaper. */
static desktop_icon_t icons[] = {
    {"Home",       APP_FILES,    0,0,false,false, 0},
    {"Wallpapers", APP_SETTINGS, 0,0,false,false, 0},
};
#define ICON_COUNT ((int)(sizeof(icons) / sizeof(icons[0])))
#define SHORTCUT_W     84
#define SHORTCUT_PLATE_W 52
#define SHORTCUT_PLATE_H 44
#define SHORTCUT_GAP   4

static rtc_time_t tb_time;

static i32 shortcut_h(void) {
    return 8 + SHORTCUT_PLATE_H + 6 + gfx_role_line_h(FONT_ROLE_UI, 0) + 8;
}

static rect_t sidebar_icon_rect(int idx) {
    return rect_make(icons[idx].x, icons[idx].y, SHORTCUT_W, shortcut_h());
}

static void layout_icons(void) {
    i32 y = 14;
    for (int i = 0; i < ICON_COUNT; i++) {
        icons[i].x = 14;
        icons[i].y = y;
        y += shortcut_h() + SHORTCUT_GAP;
    }
}

static void draw_desktop_icon(const desktop_icon_t *ic) {
    rect_t r = sidebar_icon_rect((int)(ic - icons));
    if (ic->hover)
        gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_TILE, g_theme->is_dark ? 0xFFFFFFu : g_theme->ink,
                               g_theme->is_dark ? 15 : 14);
    bool folder = ic->app == APP_FILES;
    i32 px = r.x + (r.w - SHORTCUT_PLATE_W) / 2, py = r.y + 8;
    gfx_rect_rounded(px, py, SHORTCUT_PLATE_W, SHORTCUT_PLATE_H, TK_R_BUTTON,
                     folder ? tk_soft(g_theme->ground) : g_theme->card);
    ui_glyph(folder ? UI_GLYPH_FOLDER : UI_GLYPH_IMAGE, px + (SHORTCUT_PLATE_W - 26) / 2,
             py + (SHORTCUT_PLATE_H - 26) / 2, 26, folder ? g_theme->ac_tx : g_theme->dim);
    i32 tw = gfx_str_role_width(ic->label, FONT_ROLE_UI, 0, FONT_W_BOLD);
    gfx_str_role(r.x + (r.w - tw) / 2, py + SHORTCUT_PLATE_H + 6, ic->label, g_theme->ink,
                 FONT_ROLE_UI, 0, FONT_W_BOLD);
}

/* True when the current Flow holds no window at all (minimized ones count). */
static bool flow_empty(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].desktop == g_current_desktop) return false;
    return true;
}

/* A maximized window covers the desktop. */
bool wm_fullscreen_active(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (w->active && !w->minimized && w->maximized && w->anim_kind != WM_ANIM_MINIMIZE &&
            wm_on_current_desktop(w)) return true;
    }
    return false;
}

static bool s_empty_hover = false;
static rect_t empty_button_rect(void) {
    i32 bw = gfx_str_role_width("Open Home", FONT_ROLE_UI, 1, FONT_W_BOLD) + 28;
    i32 y = 300 * (i32)SCREEN_H / 900;
    y += gfx_head_line_h(26) + 10 + 2 * gfx_role_line_h(FONT_ROLE_UI, 1) + 16;
    return rect_make(((i32)SCREEN_W - bw) / 2, y, bw, TK_BTN_H);
}

static void desktop_draw_empty(void) {
    if (!flow_empty()) return;
    i32 sw = (i32)SCREEN_W, y = 300 * (i32)SCREEN_H / 900;
    char head[DESK_NAME_MAX + 12];
    ksprintf(head, "%s is empty", wm_desktop_name(g_current_desktop));
    /* Display 700 (canvas: 26 px, -0.02 em; 28 px is the nearest face). */
    i32 w = gfx_str_head_width(head, 26);
    gfx_str_head((sw - w) / 2, y, head, g_theme->ink, 26);
    y += gfx_head_line_h(26) + 10;
    static const char *const body[2] = { "Open anything here and CareOS remembers it",
                                         "as part of this Flow." };
    for (int i = 0; i < 2; i++) {
        w = gfx_str_role_width(body[i], FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role((sw - w) / 2, y, body[i], g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += gfx_role_line_h(FONT_ROLE_UI, 1);
    }
    ui_button(empty_button_rect(), "Open Home", UI_BTN_PRIMARY, s_empty_hover ? UI_HOVER : UI_NORMAL);
}

void desktop_draw(void) {
    desktop_draw_empty();
    for (int i = 0; i < ICON_COUNT; i++) draw_desktop_icon(&icons[i]);
}


/* -- WM init -------------------------------------------------------------- */
void wm_init(void) {
    kmemset(windows, 0, sizeof(windows));
    open_count = 0;
    wm_next_z  = 1;
    launcher_open = false;
    layout_icons();
    rtc_read(&tb_time);
    (void)tb_time;
}

/* -- Window size helpers -------------------------------------------------- */
void app_default_size(app_id_t app, i32 sw, i32 sh, i32 *w, i32 *h) {
    switch (app) {
    case APP_CALC:     *w = 340; *h = 500; return;
    case APP_CLOCK:    *w = 640; *h = 560; return;   /* tabs, the face or a tool, its buttons */
    case APP_CALENDAR: *w = 1140; *h = 640; return;
    case APP_ABOUT: {
        /* app_about_draw stacks a logo, an H2 wordmark, a version line, a
         * rule, seven info rows and a footer, all on the live line height. A
         * flat 340 already truncated the last rows and gets worse the taller
         * the face, so mirror that stack here. */
        i32 lh   = FONT_H * (i32)GFX_FONT_SCALE;
        i32 logo = 36 * (i32)GFX_FONT_SCALE;
        *w = 460;
        *h = TITLEBAR_H + 24 + 2 * logo + 18   /* logo block + gap */
           + 2 * lh + 4                        /* H2 wordmark row */
           + lh + 16                           /* version line + gap */
           + 14 + 7 * (lh + 8)                 /* rule + seven info rows */
           + 8 + 12 + lh + 20;                 /* rule + footer + padding */
        return;
    }
    case APP_PAINT:    *w = sw*75/100; *h = sh*75/100; return;
    case APP_PHOTOS:   *w = 1000; *h = 660; return;
    case APP_TIMELINE: *w = 860; *h = 600; return;
    case APP_THEMESTUDIO: *w = 980; *h = 640; return;
    case APP_DOOM:     *w = 640; *h = 400 + TITLEBAR_H; return; /* 640x400 client + titlebar */
    case APP_PIP:      *w = 1180; *h = 760; return;
    case APP_CAREFLOW: *w = 760; *h = 520; return;
    default:           *w = sw*65/100; *h = sh*70/100; return;
    }
}

/* Smallest window each app still lays out correctly in, derived from the
 * app's own fixed columns (keep in sync with them), scaled with the font and
 * capped to the screen. Applied on open, resize and snap. */
void app_min_size(app_id_t app, i32 *w, i32 *h) {
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 mw = MIN_WIN_W, mh = MIN_WIN_H;
    switch (app) {
    case APP_SETTINGS: mw = 400 * sc;                         mh = 300 * sc; break; /* icon rail + scrolling page, app_settings.c */
    case APP_FILES:    mw = 180 + 420 * sc;                  mh = 360 * sc; break; /* sidebar + grid, app_files.c */
    case APP_BROWSER:  mw = 460 * sc;                         mh = 320 * sc; break;
    case APP_EDITOR:   mw = 480 * sc;                         mh = 320 * sc; break;
    case APP_PAINT:    mw = 560 * sc;                         mh = 420 * sc; break;
    case APP_PHOTOS:   mw = 520 * sc;                         mh = 340 * sc; break;
    case APP_TIMELINE: mw = 560 * sc;                         mh = 380 * sc; break;
    case APP_THEMESTUDIO: mw = 760 * sc;                      mh = 500 * sc; break;
    case APP_USERS:    mw = 460 * sc;                         mh = 380 * sc; break;
    case APP_PKGMGR:   mw = 440 * sc;                         mh = 320 * sc; break;
    case APP_CALC:     mw = 260 * sc;                         mh = 380 * sc; break;
    case APP_DOOM:     mw = 640;                              mh = 400 + TITLEBAR_H; break;
    case APP_PIP:      mw = 900;                              mh = 600; break;
    case APP_CAREFLOW: mw = 560;                              mh = 380; break;
    case APP_ABOUT:    mw = 460 * sc;                         mh = 420 * sc; break;
    case APP_NETMON:   mw = 360 * sc;                         mh = 280 * sc; break;
    case APP_SYSMON:   mw = 360 * sc;                         mh = 300 * sc; break;
    case APP_CLOCK:    mw = 360 * sc;                         mh = 440 * sc; break;
    case APP_CALENDAR: mw = 460 * sc;                         mh = 520 * sc; break;
    default: break;
    }
    if (mw < MIN_WIN_W) mw = MIN_WIN_W;
    if (mh < MIN_WIN_H) mh = MIN_WIN_H;
    if (mw > (i32)SCREEN_W) mw = (i32)SCREEN_W;
    if (mh > (i32)SCREEN_H - (i32)TOPBAR_H) mh = (i32)SCREEN_H - (i32)TOPBAR_H;
    *w = mw; *h = mh;
}

/* -- Animation helpers (macOS-style open/close/minimise transitions) ------ */

/* Shrink/grow a rect by `pct` percent about its own centre (integer math). */
static rect_t rect_scale_center(rect_t r, i32 pct) {
    i32 nw = r.w * pct / 100;
    i32 nh = r.h * pct / 100;
    return rect_make(r.x + (r.w - nw) / 2, r.y + (r.h - nh) / 2, nw, nh);
}

/* Where windows of `app` grow out of / shrink into: its dock icon, or a small
 * landing rect at the bottom-centre when the dock has none (or is tucked away). */
static rect_t wm_dock_rect_for(app_id_t app) {
    rect_t r;
    if (taskbar_slot_rect(app, &r)) return r;
    i32 mw = 80, mh = 48;
    return rect_make((i32)SCREEN_W / 2 - mw / 2,
                     (i32)SCREEN_H - (i32)TASKBAR_H - mh / 2, mw, mh);
}

/* -- Transitions -----------------------------------------------------------
 * Every open/close/minimise/restore is a spring p (Q16): 0 = at anim_from, 1 =
 * home (target_rect). The window is drawn at lerp(anim_from, home, p) with a fade
 * that is solid by p = 0.6. Because it is a spring, asking for the opposite
 * transition mid-flight just retargets it: position and speed carry over. */
static bool wm_in_transition(const window_t *w) {
    return w->animating && w->anim_kind != WM_ANIM_NONE;
}

static void wm_transition(window_t *w, u8 kind, rect_t from, rect_t home, i32 p0, i32 target,
                          motion_preset_t feel) {
    w->anim_from   = from;
    w->target_rect = home;
    w->anim_kind   = kind;
    motion_init(&w->anim_sp, p0, feel);
    spring_set_target(&w->anim_sp, target);
    w->opacity   = motion_alpha(p0);
    w->animating = true;
}

static void wm_reverse(window_t *w, u8 kind, i32 target, motion_preset_t feel) {
    w->anim_kind = kind;
    motion_go(&w->anim_sp, target, feel);
}

/* Hand focus to the topmost visible window other than `skip`, skipping any
 * window that is itself busy closing or minimising. */
static void wm_refocus_after(window_t *skip) {
    window_t *top = NULL; u32 bz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *o = &windows[i];
        if (o == skip || !o->active || o->minimized || !wm_on_current_desktop(o)) continue;
        if (o->anim_kind == WM_ANIM_CLOSE || o->anim_kind == WM_ANIM_MINIMIZE) continue;
        if (o->z_order >= bz) { top = o; bz = o->z_order; }
    }
    if (top) top->focused = true;
}

/* Real teardown -- deferred until the close animation finishes. Mirrors the
 * original wm_close side effects (slot freed, cascade count decremented, buffer freed). */
static void wm_finish_close(window_t *w) {
    if (w->win_buffer.pixels) { kfree(w->win_buffer.pixels); w->win_buffer.pixels = NULL; }
    if (w->wcache_px) { kfree(w->wcache_px); w->wcache_px = NULL; }
    if (appguard_crashed(w)) goto app_gone;        /* trust: its state is suspect; the draft holds the text */
    if (w->app == APP_TERMINAL) app_terminal_close(w);
    if (w->app == APP_FILES) app_files_close(w);
    if (w->app == APP_NOTES) app_notes_close(w);   /* saves before the state goes */
    if (w->app == APP_EDITOR) app_editor_close(w);
    if (w->app == APP_SCRIPT) app_script_close(w);
    if (w->app == APP_PHOTOS) app_photos_close(w);
    if (w->app == APP_PAINT) app_paint_close(w);
app_gone:
    if (w->app_state) { kfree(w->app_state); w->app_state = NULL; }
    if (w->app == APP_BROWSER) {
        browser_fetch_cancel(w->instance_id);
        app_browser_close(w);
        if (w->bview_px) { kfree(w->bview_px); w->bview_px = NULL; }
        if (w->browser_links) { kfree(w->browser_links); w->browser_links = NULL; }
        for (int t = 0; t < 4; t++)
            if (w->browser_tab_content[t]) { kfree(w->browser_tab_content[t]); w->browser_tab_content[t] = NULL; }
    }
    if (w->text_buf) { kfree(w->text_buf); w->text_buf = NULL; w->text_cap = 0; }
    w->wcache.valid = false;
    if (w->root) { widget_destroy(w->root); w->root = NULL; }
    w->active    = false;
    w->focused   = false;
    w->animating = false;
    w->anim_kind = WM_ANIM_NONE;
    if (open_count > 0) open_count--;
}

/* Start the reverse-of-minimise transition: grow out of the dock + fade in.
 * Called both from the minimise-toggle and when re-opening a minimised app. */
static void wm_start_restore(window_t *w) {
    rect_t home = w->rect;              /* real geometry kept while minimised */
    w->minimized = false;
    wm_transition(w, WM_ANIM_RESTORE, wm_dock_rect_for(w->app), home, 0, SPRING_ONE, MOTION_WINDOW);
    wm_focus(w);
}

/* -- Open window -- SINGLE init path -------------------------------------- */
/* Apps whose state lives entirely in their window (window_t.app_state and the
 * window's own fields), so a second window is safe. The rest still hold state
 * in file-scope variables and stay one-window-per-app until they are moved. */
/* Terminal swaps its working directory in per window (term_enter), and its
 * scrollback lives in the window; only the command history is shared. */
/* Apps whose state lives in the window, so two of them cannot collide. */
bool wm_app_multi(app_id_t app) {
    return app == APP_FILES || app == APP_NOTES || app == APP_TERMINAL || app == APP_CALC || app == APP_PHOTOS ||
           app == APP_PAINT || app == APP_HELP;
}

static bool s_force_new = false;
window_t *wm_open_new(app_id_t app, const char *title, i32 x, i32 y, i32 w, i32 h) {
    s_force_new = wm_app_multi(app);
    window_t *win = wm_open(app, title, x, y, w, h);
    s_force_new = false;
    return win;
}

window_t *wm_open(app_id_t app, const char *title,
                  i32 x, i32 y, i32 w, i32 h) {
    /* The code editor ships as the CareStudio package, not as part of the base system. */
    if (app == APP_EDITOR && !appdb_find("carestudio")) {
        notify_push("CareStudio", "It isn't installed yet. Get it from Packages.", COL_ACCENT);
        app = APP_PKGMGR; title = "CareHub";
    }
    {   /* Never open an app smaller than it can lay out. */
        i32 mnw, mnh; app_min_size(app, &mnw, &mnh);
        if (w < mnw) w = mnw;
        if (h < mnh) h = mnh;
    }

    /* If app already open -- restore + focus, no re-init. wm_open_new() asks
     * for a second window of an app that keeps its state per window. */
    bool force_new = s_force_new;
    s_force_new = false;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (force_new) break;
        if (windows[i].anim_kind == WM_ANIM_CLOSE) continue;   /* trust: closing (e.g. after a crash): open afresh */
        if (windows[i].active && windows[i].app == app && app != APP_NONE && app != APP_SCRIPT) {   /* script apps run many at once */
            windows[i].desktop = g_current_desktop;
            if (windows[i].minimized) wm_start_restore(&windows[i]); /* grow from dock */
            else                      wm_focus(&windows[i]);
            serial_write("  [wm_open] restored existing window\n");
            return &windows[i];
        }
    }

    /* Find free slot */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].active) continue;

        window_t *win = &windows[i];
        kmemset(win, 0, sizeof(window_t));
        win->desktop = g_current_desktop;
        /* Every app's text/state buffer. Zero-filled: Paint uses it as a 64x64
         * canvas and NetMon as history bytes. If it cannot be allocated the
         * window is not created at all (the slot stays free). */
        win->text_buf = (char *)kmalloc(WIN_TEXT_BUF);
        if (!win->text_buf) return NULL;
        kmemset(win->text_buf, 0, WIN_TEXT_BUF);
        win->text_cap = WIN_TEXT_BUF;
        win->active   = true;
        win->instance_id = ++next_window_instance_id;
        if (!win->instance_id) win->instance_id = ++next_window_instance_id;
        win->focused  = true;
        win->app      = app;
        win->z_order  = wm_next_z++;

        kstrncpy(win->title, title, 31);

        /* Cascade: offset each new window so they don't perfectly stack */
        i32 cascade = (i32)(open_count % 8) * 32;

        i32 fx = x + cascade;
        i32 fy = y + cascade;

        i32 sw = (i32)SCREEN_W;
        i32 sh = (i32)SCREEN_H;

        /* Keep windows fully on-screen (clean clamp, no weird snapping) */
        if (fx < 0) fx = 0;
        if (fy < TOPBAR_H) fy = TOPBAR_H;

        if (fx + w > sw)
            fx = sw - w;

        if (fy + h > sh - TASKBAR_H)
            fy = sh - TASKBAR_H - h;

        win->rect         = rect_make(fx, fy, w, h);
        win->restore_rect = win->rect;
        win->target_rect  = win->rect;

        /* macOS-style open: scale up from ~95% about the centre + fade in.
         * opacity starts at 0 so the full-size rect never flashes before the
         * first animation tick moves it. */
        /* Open: grows from 96 % and fades in, so it reads as coming forward. */
        wm_transition(win, WM_ANIM_OPEN, rect_scale_center(win->rect, 96), win->rect, 0, SPRING_ONE, MOTION_WINDOW);


        /* Initialize structural UI root */
        rect_t cr = wm_client_rect(win);
        win->root = widget_create(WIDGET_PANEL, 0, 0, cr.w, cr.h);
        if (!win->root) {
            kfree(win->text_buf); win->text_buf = NULL; win->text_cap = 0;
            win->active = false;
            return NULL;
        }
        win->root->bg_color = COL_SURFACE;
        
        /* No per-window offscreen buffer: only DOOM needs one, and it
         * allocates its own fixed-size frame in app_doom_init. This used to
         * cost w*h*4 bytes (several MB) for every window of every app. */

        open_count++;

        /* Clear all other focused flags */
        for (int j = 0; j < MAX_WINDOWS; j++)
            if (j != i) windows[j].focused = false;

        /* App init -- called exactly once */
        serial_write("  [wm_open] app_init for: ");
        serial_write(title); serial_write("\n");

        switch (app) {
        case APP_TERMINAL: app_terminal_init(win); break;
        case APP_NOTES:    app_notes_init(win);    break;
        case APP_FILES:    app_files_init(win);    break;
        case APP_CALC:     app_calc_init(win);     break;
        case APP_SETTINGS: app_settings_init(win); break;
        case APP_BROWSER:  app_browser_init(win);  break;
        case APP_PKGMGR:   app_pkgmgr_init(win);  break;
        case APP_EDITOR:   app_editor_init(win);   break;
        case APP_SCRIPT:   app_script_init(win);   break;
        case APP_PAINT:    app_paint_init(win);    break;
        case APP_PHOTOS:   app_photos_init(win);   break;
        case APP_TIMELINE: app_timeline_init(win); break;
        case APP_THEMESTUDIO: app_themestudio_init(win); break;
        case APP_USERS:    app_users_init(win);    break;
        case APP_MAZE:     app_maze_init(win);     break;
        case APP_3D:       app_3d_init(win);       break;
        case APP_DOOM:     app_doom_init(win);     break;
        case APP_PIP:      app_pip_init(win);      break;
        case APP_CAREFLOW: app_careflow_init(win); break;
        case APP_ABOUT:    app_about_init(win);    break;
        case APP_HELP:     app_help_init(win);     break;
        default: break;
        }

        if (app != APP_TIMELINE && app != APP_NONE) timeline_note(TL_APP, title, "Opened");
        if (app != APP_PIP) pip_event(PE_LOADING);   /* Pip thinks while it opens */
        return win;
    }

    serial_write("  [wm_open] WARN: max windows reached\n");
    notify_push("CareOS", "Max windows open", COL_YELLOW);
    return NULL;
}

void wm_close(window_t *w) {
    if (!w) return;
    if (w->anim_kind == WM_ANIM_CLOSE) return;  /* already closing */
    if (!appguard_force_closing() && !app_close_query(w)) return;   /* trust: Save / Don't save / Cancel */
    if (w->app == APP_PIP) { pip_event(PE_CLOSE_HOME); pip_say("See you soon!", 1800); }   /* he waves goodbye */

    /* Start the close transition: shrink to ~95% about centre + fade out. The
     * window stays active/drawn until the animation finishes; the real teardown
     * (slot free + cascade decrement + buffer free) then runs in wm_finish_close()
     * from wm_animate_all(). Hand focus off now so input stops routing to it. */
    if (wm_in_transition(w)) wm_reverse(w, WM_ANIM_CLOSE, 0, MOTION_EXIT);
    else wm_transition(w, WM_ANIM_CLOSE, rect_scale_center(w->rect, 97), w->rect, SPRING_ONE, 0, MOTION_EXIT);
    w->focused = false;
    wm_refocus_after(w);
}

void wm_close_all(void) {
    /* Close every open window (e.g. on Log Out / Switch User) so the next
       session starts with a clean desktop. Tears down synchronously: the login
       flow runs its own loop and never ticks wm_animate_all(), so an animated
       close would leave these windows alive into the next user's session. */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].active) wm_finish_close(&windows[i]);
    }
    open_count = 0;
}

void wm_focus(window_t *w) {
    if (!w) return;
    for (int i = 0; i < MAX_WINDOWS; i++) windows[i].focused = false;
    w->focused = true;
    w->z_order = wm_next_z++;
}

void wm_minimize(window_t *w) {
    if (!w) return;

    /* Already minimised -> play the reverse (grow out of the dock + fade in). */
    if (w->minimized) { wm_start_restore(w); return; }
    if (w->anim_kind == WM_ANIM_CLOSE) return;     /* closing wins */
    if (w->anim_kind == WM_ANIM_MINIMIZE) {        /* changed its mind: swing back out */
        wm_reverse(w, WM_ANIM_RESTORE, SPRING_ONE, MOTION_WINDOW);
        wm_focus(w);
        return;
    }

    /* Start the minimise transition: shrink/fade toward the dock. minimized is
     * set only when the animation completes (in wm_animate_all). */
    if (wm_in_transition(w)) {
        w->anim_from = wm_dock_rect_for(w->app);
        wm_reverse(w, WM_ANIM_MINIMIZE, 0, MOTION_EXIT);
    } else {
        wm_transition(w, WM_ANIM_MINIMIZE, wm_dock_rect_for(w->app), w->rect, SPRING_ONE, 0, MOTION_EXIT);
    }

    if (w->focused) { w->focused = false; wm_refocus_after(w); }
}

/* True fullscreen for games: no title bar, no menu bar, the whole screen.
 * wm_maximize() (Ctrl+Alt+F) on a fullscreen window brings the chrome back. */
void wm_set_fullscreen(window_t *w, bool on) {
    if (!w || w->fullscreen == on) return;
    if (on) {
        if (!w->maximized) w->restore_rect = w->rect;
        w->rect = rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
        w->target_rect = w->rect;
        if (w->anim_kind == WM_ANIM_OPEN) w->anim_from = rect_scale_center(w->rect, 95);
        w->maximized  = true;
        w->fullscreen = true;
    } else {
        w->rect = w->target_rect = w->restore_rect;
        w->maximized  = false;
        w->fullscreen = false;
    }
}

/* A fullscreen window on the current desktop owns the whole screen. */
bool wm_chrome_hidden(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (w->active && !w->minimized && w->fullscreen && w->anim_kind != WM_ANIM_MINIMIZE &&
            wm_on_current_desktop(w)) return true;
    }
    return false;
}

void wm_maximize(window_t *w) {
    if (!w) return;
    if (w->fullscreen) { wm_set_fullscreen(w, false); return; }
    if (w->maximized) {
        w->rect      = w->restore_rect;
        w->maximized = false;
    } else {
        w->restore_rect = w->rect;
        /* Fill the screen above the Shelf: a window never sits under it. */
        w->rect = rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H - (i32)TASKBAR_H);
        w->maximized = true;
    }
}

rect_t wm_client_rect(window_t *w) {
    if (w->fullscreen) return w->rect;
    return rect_make(w->rect.x, w->rect.y + TITLEBAR_H,
                     w->rect.w, w->rect.h - TITLEBAR_H);
}

window_t *wm_focused(void) {
    window_t *best = NULL; u32 bz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].focused && wm_on_current_desktop(&windows[i]) &&
            windows[i].z_order >= bz) {
            best = &windows[i]; bz = windows[i].z_order;
        }
    return best;
}

window_t *wm_find_app(app_id_t app) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].app == app) return &windows[i];
    return NULL;
}

void wm_cycle_focus(int dir) {
    int order[MAX_WINDOWS];
    int cnt = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].active && !windows[i].minimized && wm_on_current_desktop(&windows[i]))
            order[cnt++] = i;
    }
    if (cnt <= 1) return;

    for (int a = 0; a < cnt - 1; a++) {
        for (int b = a + 1; b < cnt; b++) {
            if (windows[order[a]].z_order > windows[order[b]].z_order) {
                int t = order[a];
                order[a] = order[b];
                order[b] = t;
            }
        }
    }

    int cur = cnt - 1;
    for (int i = 0; i < cnt; i++) {
        if (windows[order[i]].focused) { cur = i; break; }
    }

    int step = (dir >= 0) ? 1 : -1;
    int nxt = (cur + step + cnt) % cnt;
    wm_focus(&windows[order[nxt]]);
}

void wm_snap_focused(int mode) {
    window_t *w = wm_focused();
    if (!w) return;

    if (mode == SNAP_FULL) {
        wm_maximize(w);
        return;
    }

    shell_sound(2 /* UI_SND_SNAP */);
    i32 sw  = (i32)SCREEN_W;
    i32 top = (i32)TOPBAR_H;
    i32 sh  = (i32)SCREEN_H - top - (i32)TASKBAR_H;             /* usable height       */

    w->maximized = false;
    w->animating = true;
    w->anim_start_tick = timer_ms();
    w->restore_rect = w->rect;

    switch (mode) {
    case SNAP_LEFT:
        w->target_rect = rect_make(0, top, sw/2, sh); break;
    case SNAP_RIGHT:
        w->target_rect = rect_make(sw/2, top, sw-sw/2, sh); break;
    case SNAP_TOP:
        w->target_rect = rect_make(0, top, sw, sh/2); break;
    case SNAP_BOTTOM:
        w->target_rect = rect_make(0, top + sh/2, sw, sh-sh/2); break;
    case SNAP_TL:
        w->target_rect = rect_make(0, top, sw/2, sh/2); break;
    case SNAP_TR:
        w->target_rect = rect_make(sw/2, top, sw-sw/2, sh/2); break;
    case SNAP_BL:
        w->target_rect = rect_make(0, top + sh/2, sw/2, sh-sh/2); break;
    case SNAP_BR:
        w->target_rect = rect_make(sw/2, top + sh/2, sw-sw/2, sh-sh/2); break;
    }
    {   /* A snap zone smaller than the app's minimum grows to the minimum,
         * staying on screen. */
        i32 mnw, mnh; app_min_size(w->app, &mnw, &mnh);
        rect_t *t = &w->target_rect;
        if (t->w < mnw) { if (t->x + mnw > (i32)SCREEN_W) t->x = (i32)SCREEN_W - mnw; t->w = mnw; }
        if (t->h < mnh) { if (t->y + mnh > (i32)SCREEN_H) t->y = (i32)SCREEN_H - mnh; t->h = mnh; }
    }
}

/* Center: back to a floating window in the middle of the usable area. */
void wm_center(window_t *w) {
    if (!w) return;
    rect_t r = w->maximized ? w->restore_rect : w->rect;
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - (i32)TASKBAR_H;
    if (r.w < MIN_WIN_W || r.h < MIN_WIN_H || r.w > sw - 80 || r.h > uh - 60)
        app_default_size(w->app, sw, (i32)SCREEN_H, &r.w, &r.h);
    if (r.w > sw - 16) r.w = sw - 16;
    if (r.h > uh - 16) r.h = uh - 16;
    r.x = (sw - r.w) / 2; r.y = (uh - r.h) / 2;
    if (w->maximized) { w->maximized = false; w->rect = rect_make(0, 0, sw, uh); }
    w->restore_rect = r;
    w->target_rect = r;
    w->animating = true;
    w->anim_start_tick = timer_ms();
}

/* Tile every window of this Flow in a grid (8 px gutters). */
void wm_tile_all(void) {
    window_t *list[MAX_WINDOWS]; i32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (w->active && !w->minimized && !w->fullscreen && wm_on_current_desktop(w) &&
            w->anim_kind != WM_ANIM_CLOSE && w->anim_kind != WM_ANIM_MINIMIZE) list[n++] = w;
    }
    if (n == 0) return;
    shell_sound(2 /* UI_SND_SNAP */);
    i32 cols = 1;
    while (cols * cols < n) cols++;
    i32 rows = (n + cols - 1) / cols;
    const i32 g = 8;
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - (i32)TASKBAR_H;
    i32 ch = (uh - g * (rows + 1)) / rows;
    for (i32 k = 0; k < n; k++) {
        i32 row = k / cols, col = k % cols;
        i32 in_row = (row == rows - 1) ? n - row * cols : cols;      /* the last row shares the full width */
        i32 cw = (sw - g * (in_row + 1)) / in_row;
        window_t *w = list[k];
        w->maximized = false;
        w->restore_rect = w->rect;
        w->target_rect = rect_make(g + col * (cw + g), g + row * (ch + g), cw, ch);
        w->animating = true;
        w->anim_start_tick = timer_ms();
    }
}

/* -- Detect resize edge under cursor. A wider zone is much easier to grab, and
 *    corners get an even wider hit box so diagonal resize is forgiving. */
#define EDGE_ZONE 14
static cursor_shape_t edge_to_cursor(u32 edge) {
    switch (edge) {
    case RESIZE_LEFT: case RESIZE_RIGHT:  return CURSOR_RESIZE_H;
    case RESIZE_TOP:  case RESIZE_BOTTOM: return CURSOR_RESIZE_V;
    case RESIZE_TL:   case RESIZE_BR:     return CURSOR_RESIZE_NWSE;
    case RESIZE_TR:   case RESIZE_BL:     return CURSOR_RESIZE_NESW;
    default:                              return CURSOR_ARROW;
    }
}
static u32 detect_resize_edge(window_t *w, i32 mx, i32 my) {
    rect_t r = w->rect;
    if (mx < r.x || mx >= r.x + r.w || my < r.y || my >= r.y + r.h) return RESIZE_NONE;
    if (wm_control_hit(r.x, r.y, r.w, TITLEBAR_H, mx, my) != WM_CONTROL_NONE) return RESIZE_NONE;

    /* Corners get a larger square so diagonal resize is easy to hit; edges use
     * the base zone. Corners are tested first. */
    const i32 cz = EDGE_ZONE + 10;
    bool cl = mx <  r.x + cz;
    bool cr = mx >= r.x + r.w - cz;
    bool ct = my <  r.y + cz;
    bool cb = my >= r.y + r.h - cz;
    if (ct && cl) return RESIZE_TL;
    if (ct && cr) return RESIZE_TR;
    if (cb && cl) return RESIZE_BL;
    if (cb && cr) return RESIZE_BR;

    bool l  = mx <  r.x + EDGE_ZONE;
    bool rr = mx >= r.x + r.w - EDGE_ZONE;
    bool t  = my <  r.y + EDGE_ZONE;
    bool b  = my >= r.y + r.h - EDGE_ZONE;
    if (l)  return RESIZE_LEFT;
    if (rr) return RESIZE_RIGHT;
    if (t)  return RESIZE_TOP;
    if (b)  return RESIZE_BOTTOM;
    return RESIZE_NONE;
}

bool wm_animate_all(void) {
    bool any = false;
    u32  now = timer_ms();
    /* Motion follows the clock, not the frame count (v0.10): a slow frame
     * advances by the time it really took (spring_step clamps at 64 ms). Only
     * the first frame of an animation, with no previous frame to measure from,
     * assumes one 60 Hz frame. (A gap over 64 ms used to count as 16 ms, so a
     * stall slowed the motion down.) */
    static u32 s_last_ms = 0;
    static bool s_was_animating = false;
    u32 frame_dt = (s_was_animating && s_last_ms) ? now - s_last_ms : 16;
    if (frame_dt > 64) frame_dt = 64;
    s_last_ms = now;
    u32 sdt = motion_scale(frame_dt);                /* slow frames play faster */
    u32 gk = 256 * sdt / (sdt + 60);                 /* glide: share of the gap closed this frame */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || !w->animating) continue;

        /* -- Transitions (open/close/minimise/restore): spring progress p,
         * drawn at lerp(anim_from, home, p). anim_kind==NONE falls through to
         * the glide used by snapping and maximising. ------------------------ */
        if (w->anim_kind != WM_ANIM_NONE) {
            spring_step(&w->anim_sp, sdt);
            i32 p = w->anim_sp.pos;
            w->rect.x = motion_lerp(w->anim_from.x, w->target_rect.x, p);
            w->rect.y = motion_lerp(w->anim_from.y, w->target_rect.y, p);
            w->rect.w = motion_lerp(w->anim_from.w, w->target_rect.w, p);
            w->rect.h = motion_lerp(w->anim_from.h, w->target_rect.h, p);
            if (w->rect.w < 1) w->rect.w = 1;
            if (w->rect.h < 1) w->rect.h = 1;
            w->opacity = motion_alpha(p);

            if (spring_settled(&w->anim_sp)) {
                switch (w->anim_kind) {
                case WM_ANIM_CLOSE:
                    wm_finish_close(w);
                    continue;                      /* slot is now free */
                case WM_ANIM_MINIMIZE:
                    w->rect      = w->target_rect;  /* keep real geometry */
                    w->minimized = true;
                    w->opacity   = 255;
                    break;
                default: /* OPEN / RESTORE settle at home, fully opaque */
                    w->rect    = w->target_rect;
                    w->opacity = 255;
                    break;
                }
                w->anim_kind = WM_ANIM_NONE;
                w->animating = false;
            } else {
                any = true;
            }
            continue;
        }

        i32 dx = w->target_rect.x - w->rect.x;
        i32 dy = w->target_rect.y - w->rect.y;
        i32 dw = w->target_rect.w - w->rect.w;
        i32 dh = w->target_rect.h - w->rect.h;

        if (dx != 0 || dy != 0 || dw != 0 || dh != 0) {
            w->rect.x += dx * (i32)gk / 256;
            w->rect.y += dy * (i32)gk / 256;
            w->rect.w += dw * (i32)gk / 256;
            w->rect.h += dh * (i32)gk / 256;

            /* Integer steps cannot advance a small remaining delta, so snap those. */
            if (kabs(dx) < 6) w->rect.x = w->target_rect.x;
            if (kabs(dy) < 6) w->rect.y = w->target_rect.y;
            if (kabs(dw) < 6) w->rect.w = w->target_rect.w;
            if (kabs(dh) < 6) w->rect.h = w->target_rect.h;

            any = true;
        } else {
            w->animating = false;   // stop once we’ve reached the target
        }
    }
    s_was_animating = any;
    return any;
}


/* ---- Arrange menu ------------------------------------------------------------
 * The middle capsule button opens it: fill, halves, center, and "Tile every
 * window". A popover hanging 8 px in from the window's right edge. */
static rect_t wm_snap_rect(const window_t *w) {
    return rect_make(wm_snap_x(w->rect.x, w->rect.w, (i32)SCREEN_W),
                     w->rect.y + TITLEBAR_H + 4, WM_SNAP_WIDTH, WM_SNAP_HEIGHT);
}

static rect_t wm_snap_row_rect(rect_t menu, i32 row) {
    i32 y = menu.y + WM_SNAP_PAD + row * WM_SNAP_ROW + (row == 4 ? WM_SNAP_SEP : 0);
    return rect_make(menu.x + WM_SNAP_PAD, y, menu.w - 2 * WM_SNAP_PAD, WM_SNAP_ROW);
}

void wm_draw_snap_layouts(window_t *w) {
    if (!w->showing_snap_layouts) return;
    static const char *const LABEL[WM_SNAP_ROWS] = {
        "Fill the screen", "Left half", "Right half", "Center", "Tile every window" };
    static const ui_glyph_t GLYPH[WM_SNAP_ROWS] = {
        UI_GLYPH_FULL, UI_GLYPH_HALF_L, UI_GLYPH_HALF_R, UI_GLYPH_CENTER, UI_GLYPH_TILE };
    rect_t r = wm_snap_rect(w);
    ui_pop(r);
    for (i32 i = 0; i < WM_SNAP_ROWS; i++) {
        rect_t row = wm_snap_row_rect(r, i);
        ui_row(row, GLYPH[i], LABEL[i], rect_contains(row, s_wm_mouse_x, s_wm_mouse_y), false, g_theme->pop);
    }
    gfx_hline(r.x + 12, r.y + WM_SNAP_PAD + 4 * WM_SNAP_ROW + WM_SNAP_SEP / 2, r.w - 24, tk_hair(g_theme->pop));
}

/* Only these small corner tiles need preserving around legacy apps, whose
 * rectangle fills do not all honour the client clip. Reused sequentially for
 * each window: no full-window buffer, heap allocation, or per-frame blur. */
static u32 chrome_corners[4][WM_CHROME_RADIUS * WM_CHROME_RADIUS];

static void wm_corners(i32 x, i32 y, i32 w, i32 h, bool restore) {
    const i32 r = WM_CHROME_RADIUS;
    for (i32 corner = 0; corner < 4; corner++) {
        i32 cx = (corner & 1) ? x + w - r : x;
        i32 cy = (corner & 2) ? y + h - r : y;
        if (!restore) {
            gfx_snapshot_rect(cx, cy, r, r, chrome_corners[corner]);
        } else {
            for (i32 row = 0; row < r; row++) {
                i32 x0, x1;
                if (!rr_row_span(x, y, w, h, r, cy + row, &x0, &x1)) continue;
                for (i32 col = 0; col < r; col++)
                    if (cx + col < x0 || cx + col >= x1)
                        gfx_setpixel(cx + col, cy + row, chrome_corners[corner][row * r + col]);
            }
        }
    }
}

/* One capsule of three controls: minimize, arrange, close. */
static void wm_draw_controls(window_t *w, const wm_chrome_palette_t *p) {
    static const i32 ORDER[3] = { WM_CONTROL_MIN, WM_CONTROL_MAX, WM_CONTROL_CLOSE };
    static const ui_glyph_t GLYPH[3] = { UI_GLYPH_MINUS, UI_GLYPH_ARRANGE, UI_GLYPH_CLOSE };
    i32 cx = wm_caps_x(w->rect.x, w->rect.w), cy = wm_caps_y(w->rect.y, TITLEBAR_H);
    gfx_rect_rounded(cx, cy, WM_CAPS_W, WM_CAPS_H, TK_R_TILE, p->caps);
    i32 hover = w == s_wm_hover_top
              ? wm_control_hit(w->rect.x, w->rect.y, w->rect.w, TITLEBAR_H, s_wm_mouse_x, s_wm_mouse_y)
              : WM_CONTROL_NONE;
    for (i32 i = 0; i < 3; i++) {
        i32 bx = wm_control_x(w->rect.x, w->rect.w, ORDER[i]), by = cy + TK_CAP_PAD;
        bool hot = hover == ORDER[i] || (ORDER[i] == WM_CONTROL_MAX && w->showing_snap_layouts);
        bool close = ORDER[i] == WM_CONTROL_CLOSE;
        if (hot) gfx_rect_rounded(bx, by, TK_CAP_W, TK_CAP_H, 7, close ? p->close : p->caps_hover);
        ui_glyph(GLYPH[i], bx + (TK_CAP_W - 14) / 2, by + (TK_CAP_H - 14) / 2, 14,
                 hot ? (close ? 0xFFFFFFu : p->glyph_hover) : p->glyph);
    }
}

const char *shell_app_name(app_id_t app);                 /* gui/taskbar.c */
const char *fassoc_app_name(app_id_t app);                /* gui/fassoc.c  */

static bool title_ieq(const char *a, const char *b) {
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        a++; b++;
    }
    return *a == *b;
}

/* The canvas titles a window "<App>  <what it shows>". From w->title: the app's
 * name into nm (empty when the title should stand alone), and *sub pointing at
 * the rest, or NULL. "Notes - Launch list" -> "Notes", "Launch list". */
static void wm_title_split(const window_t *w, char *nm, u32 cap, const char **sub) {
    nm[0] = 0; *sub = NULL;
    if (w->app == APP_SCRIPT || w->app == APP_NONE) return;
    const char *app = shell_app_name(w->app);
    if (!app || !kstrcmp(app, "App")) return;
    kstrncpy(nm, app, cap - 1); nm[cap - 1] = 0;
    const char *t = w->title;
    if (!t[0] || title_ieq(t, app) || title_ieq(t, fassoc_app_name(w->app))) return;
    u32 al = (u32)kstrlen(app);
    if (!kstrncmp(t, app, al)) {
        const char *r = t + al;
        while (*r == ' ' || *r == '-' || *r == ':' || *r == '|') r++;
        if (r != t + al) { *sub = r; return; }
    }
    *sub = t;
}

/* -- Draw one window (direct-to-screen, no intermediate buffer) ------------- */
static void draw_window(window_t *w);

/* Overview: window w drawn alone, at its own place, then copied into dst
 * (w->rect.w x w->rect.h ARGB, alpha 0 outside the rounded corners). Needs a
 * whole frame; the caller covers the scene afterwards. */
bool wm_window_pixels(window_t *w, u32 *dst) {
    if (!w || !dst || !w->active || w->minimized || gfx_frame_partial()) return false;
    if (w->animating && w->anim_kind != WM_ANIM_NONE) return false;
    bool snap = w->showing_snap_layouts;
    w->showing_snap_layouts = false;
    draw_window(w);
    w->showing_snap_layouts = snap;
    i32 x = w->rect.x, y = w->rect.y, ww = w->rect.w, hh = w->rect.h;
    gfx_snapshot_rect(x, y, ww, hh, dst);
    for (i32 r = 0; r < hh; r++) {
        i32 x0 = x, x1 = x + ww;
        if (!rr_row_span(x, y, ww, hh, CDL_R_WINDOW, y + r, &x0, &x1)) { x0 = x1 = x; }
        u32 *row = dst + (u32)r * (u32)ww;
        for (i32 c = 0; c < ww; c++) {
            i32 sx = x + c, sy = y + r;
            bool in = sx >= x0 && sx < x1 && sx >= 0 && sy >= 0 && sx < (i32)SCREEN_W && sy < (i32)SCREEN_H;
            row[c] = in ? (row[c] | 0xFF000000u) : 0;
        }
    }
    return true;
}

static void draw_window(window_t *w) {
    if (!w->active || w->minimized) return;
    i32 wx = w->rect.x, wy = w->rect.y;
    i32 wd = w->rect.w, ht = w->rect.h;

    /* Partial frame: a window (with its shadow) wholly outside the damage box
     * cannot change a presented pixel, so skip its app draw entirely. */
    {
        rect_t fb;
        if (gfx_frame_box(&fb)) {
            i32 m = WM_SHADOW_MARGIN;
            if (wx - m >= fb.x + fb.w || wy - m >= fb.y + fb.h ||
                wx + wd + m <= fb.x || wy + ht + m + 24 <= fb.y) return;
        }
    }

    /* While a transition (open/close/minimise/restore) is running, draw only
     * the window chrome so app content is never laid out at odd interim sizes.
     * anim_kind==NONE (idle, or snapping) still gets full content as before. */
    bool transition = (w->animating && w->anim_kind != WM_ANIM_NONE);

    /* Fullscreen: just the app on black. No chrome, shadow, or cache. */
    if (w->fullscreen && !transition) {
        gfx_rect(wx, wy, wd, ht, COL_BLACK);
        gfx_set_clip_base(wx, wy, wd, ht);
        if (w->app == APP_DOOM) app_doom_draw(w);
        else if (w->app == APP_BROWSER) app_browser_draw(w);   /* a video or a page in full screen */
        gfx_clear_clip_base();
        return;
    }

    /* Depth: a resting window casts --sh2, the focused one --sh3. Settled
     * windows use the hollow variant: the opaque body drawn next hides
     * everything under it, so blending there is wasted work. Transitions keep
     * the full shadow (their body is faded over the backdrop). A maximized
     * window has nothing to cast a shadow on. */
    if (!w->maximized || transition) {
        bool d = g_theme->is_dark, hollow = (w->opacity == 255 && !transition);
        i32 blur = w->focused ? 40 : 20, dy = w->focused ? (d ? 20 : 16) : (d ? 6 : 4);
        u8 alpha = (u8)(w->focused ? (d ? 128 : 56) : (d ? 82 : 31));
        if (hollow) gfx_shadow_soft_hollow(wx, wy, wd, ht, CDL_R_WINDOW, blur, alpha, dy);
        else        gfx_shadow_soft_ex(wx, wy, wd, ht, CDL_R_WINDOW, blur, alpha, dy);
    }

    /* Unfocused, settled windows are blitted from their cached pixels. */
    wcache_action_t wc = wm_cache_action(w, wx, wy, wd, ht, transition);
    if (wc == WC_BLIT) {
        gfx_blit_argb_rounded(wx, wy, w->wcache_px, wd, ht, CDL_R_WINDOW);
        return;
    }

    wm_corners(wx, wy, wd, ht, false);
    const wm_chrome_palette_t *chrome = theme_window_chrome();
    /* Opaque scanline fill: avoid alpha arithmetic across the whole window.
     * The saved corner tiles restore the rounded silhouette after app paint.
     * The bar is the window surface; a hairline separates it from the body. */
    gfx_rect(wx, wy, wd, ht, chrome->body);
    if (ht > TITLEBAR_H)
        gfx_hline(wx + 1, wy + TITLEBAR_H - 1, wd - 2, chrome->divider);

    /* Resize affordance: light up the edge/corner under the cursor so it is
     * obvious what a drag will grab. Corners get an L of two short bars. */
    if (!transition && w->hover_edge != RESIZE_NONE) {
        u32 hc = g_theme->ac;
        i32 t = 2, seg = 24, R = CDL_R_WINDOW;
        switch (w->hover_edge) {
        case RESIZE_LEFT:   gfx_rect(wx, wy + R, t, ht - 2 * R, hc); break;
        case RESIZE_RIGHT:  gfx_rect(wx + wd - t, wy + R, t, ht - 2 * R, hc); break;
        case RESIZE_TOP:    gfx_rect(wx + R, wy, wd - 2 * R, t, hc); break;
        case RESIZE_BOTTOM: gfx_rect(wx + R, wy + ht - t, wd - 2 * R, t, hc); break;
        case RESIZE_TL: gfx_rect(wx, wy, seg, t, hc); gfx_rect(wx, wy, t, seg, hc); break;
        case RESIZE_TR: gfx_rect(wx + wd - seg, wy, seg, t, hc); gfx_rect(wx + wd - t, wy, t, seg, hc); break;
        case RESIZE_BL: gfx_rect(wx, wy + ht - t, seg, t, hc); gfx_rect(wx, wy + ht - seg, t, seg, hc); break;
        case RESIZE_BR: gfx_rect(wx + wd - seg, wy + ht - t, seg, t, hc); gfx_rect(wx + wd - t, wy + ht - seg, t, seg, hc); break;
        }
    }

    /* Bar: app icon, title, then the capsule. Tiny transition frames have no
     * room for any of it. Inactive windows keep full-contrast content; only
     * their title and icon fade. */
    if (wd >= WM_TITLE_LEFT + WM_BAR_RIGHT + 24 && ht >= TITLEBAR_H) {
        i32 iy = wy + (TITLEBAR_H - TK_BAR_ICON) / 2;
        ui_app_icon(ui_icon_for_app(w->app), wx + WM_BAR_PAD_L, iy, TK_BAR_ICON);
        if (!w->focused)                                  /* .win:not(.focus): icon at 75 % */
            gfx_rect_blend(wx + WM_BAR_PAD_L, iy, TK_BAR_ICON, TK_BAR_ICON, chrome->bar, 64);
        wm_draw_controls(w, chrome);
        /* App toolbar if the app has one, else the canvas's bar: the app's name
         * (13 px semibold, --tx3 when unfocused), 9 px, then what it shows
         * (12 px --tx3), e.g. "Editor  preview.cl". */
        rect_t bar = rect_make(wx + WM_TITLE_LEFT, wy, wd - WM_TITLE_LEFT - WM_BAR_RIGHT, TITLEBAR_H);
        if (transition || !app_toolbar_draw(w, bar)) {
            const char *name = w->title, *sub = NULL;
            char nm[32];
            wm_title_split(w, nm, sizeof nm, &sub);
            if (nm[0]) name = nm;
            i32 title_y = gfx_role_label_y(wy, TITLEBAR_H, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            gfx_str_role_fit(bar.x, title_y, bar.w, name,
                             w->focused ? chrome->title : chrome->muted, FONT_ROLE_UI, 1, FONT_W_BOLD);
            i32 nw = gfx_str_role_width(name, FONT_ROLE_UI, 1, FONT_W_BOLD);
            if (sub && sub[0] && nw + 9 + 24 < bar.w)
                gfx_str_role_fit(bar.x + nw + 9, gfx_role_label_y(wy, TITLEBAR_H, FONT_ROLE_UI, 0, FONT_W_REGULAR),
                                 bar.w - nw - 9, sub, chrome->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
    }

    /* App content, clipped to client area (skipped mid-transition). */
    if (!transition) {
    inspect_container(wx, wy, wd, ht);
    inspect_container(wx + 1, wy + TITLEBAR_H, wd - 2, ht - TITLEBAR_H - 1);
    gfx_set_clip_base(wx + 1, wy + TITLEBAR_H, wd - 2, ht - TITLEBAR_H - 1);
    APPGUARD_BEGIN(w)
    switch (w->app) {
    case APP_TERMINAL: app_terminal_draw(w); break;
    case APP_NOTES:    app_notes_draw(w);    break;
    case APP_FILES:    app_files_draw(w);    break;
    case APP_SYSMON:   app_sysmon_draw(w);   break;
    case APP_CALC:     app_calc_draw(w);     break;
    case APP_ABOUT:    app_about_draw(w);    break;
    case APP_SETTINGS: app_settings_draw(w); break;
    case APP_BROWSER:  app_browser_draw(w);  break;
    case APP_PKGMGR:   app_pkgmgr_draw(w);  break;
    case APP_EDITOR:   app_editor_draw(w);   break;
    case APP_SCRIPT:   app_script_draw(w);   break;
    case APP_PAINT:    app_paint_draw(w);    break;
    case APP_PHOTOS:   app_photos_draw(w);   break;
    case APP_TIMELINE: app_timeline_draw(w); break;
    case APP_THEMESTUDIO: app_themestudio_draw(w); break;
    case APP_CLOCK:    app_clock_draw(w);    break;
    case APP_CALENDAR: app_calendar_draw(w); break;
    case APP_NETMON:   app_netmon_draw(w);   break;
    case APP_USERS:    app_users_draw(w);    break;
    case APP_MAZE:     app_maze_draw(w);     break;
    case APP_3D:       app_3d_draw(w);       break;
    case APP_DOOM:     app_doom_draw(w);     break;
    case APP_PIP:      app_pip_draw(w);      break;
    case APP_CAREFLOW: app_careflow_draw(w); break;
    case APP_HELP:     app_help_draw(w);     break;
    default: break;
    }
    APPGUARD_END();
    gfx_clear_clip_base();
    }

    /* The focused window's edge carries the Flow accent. */
    gfx_rect_rounded_outline(wx, wy, wd, ht, CDL_R_WINDOW, w->focused ? chrome->border_focus : chrome->border);
    wm_corners(wx, wy, wd, ht, true);
    if (wc == WC_DRAW_AND_CAPTURE) wm_cache_capture(w, wx, wy, wd, ht);

    /* The arrange menu hangs below the bar and may pass the window's edge, so
     * it is drawn after the corners and never lands in the pixel cache. */
    if (!transition && w->showing_snap_layouts) wm_draw_snap_layouts(w);

    /* Fade: overlay the background colour at (255-opacity) inside the rounded
     * window shape so open/restore read as a fade-in and close/minimise as a
     * fade-out. Opacity is 255 for settled windows, so this is a no-op then. */
    if (w->opacity < 255)
        gfx_rect_rounded_blend(wx, wy, wd, ht, CDL_R_WINDOW, COL_BG, 255 - w->opacity);
}

/* Where the pointer is, for apps that draw hover states in their content. */
void wm_pointer(i32 *x, i32 *y) { *x = s_wm_mouse_x; *y = s_wm_mouse_y; }

/* Snap preview while a window is dragged to an edge (set by wm_handle_mouse,
 * drawn above the windows): accent tint with a 2 px accent edge. */
static struct { bool on; rect_t r; int mode; } s_ghost;
static i32 s_hover_px, s_hover_py;

static void wm_draw_ghost(void) {
    if (!s_ghost.on) return;
    rect_t r = s_ghost.r;
    gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->ac, g_theme->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_POP, tk_line(g_theme->ground));
    gfx_rect_rounded_outline(r.x + 1, r.y + 1, r.w - 2, r.h - 2, TK_R_POP - 1, tk_line(g_theme->ground));
}

/* Sort windows by z_order before drawing so layering is always correct.
   Multi-desktop: only show windows on current desktop (or desktop==0 shows all). */
void wm_draw_all(void) {
    int order[MAX_WINDOWS];
    int cnt = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active || windows[i].minimized) continue;
        /* Show window if it belongs to current desktop OR is "sticky" (desktop==0xFF) */
        if (windows[i].desktop != g_current_desktop && windows[i].desktop != 0xFF) continue;
        order[cnt++] = i;
    }
    for (int a = 0; a < cnt-1; a++)
        for (int b = a+1; b < cnt; b++)
            if (windows[order[a]].z_order > windows[order[b]].z_order) {
                int tmp = order[a]; order[a] = order[b]; order[b] = tmp;
            }
    s_wm_hover_top = NULL;
    for (int i = cnt - 1; i >= 0; i--) {
        const window_t *w = &windows[order[i]];
        if (s_wm_mouse_x >= w->rect.x - 16 && s_wm_mouse_x < w->rect.x + w->rect.w + 16 &&
            s_wm_mouse_y >= w->rect.y - 16 && s_wm_mouse_y < w->rect.y + w->rect.h + 16) {
            s_wm_hover_top = w; break;
        }
    }
    for (int i = 0; i < cnt; i++)
        draw_window(&windows[order[i]]);
    wm_draw_ghost();
}

/* -- Mouse handling ------------------------------------------------------- */

void wm_handle_mouse(mouse_t *m) {
    s_wm_mouse_x = m->x; s_wm_mouse_y = m->y;
    /* launcher input is now pre-routed in gui.c */

    /* -- 0. Pointer feedback: pick the cursor shape and the hovered edge for
     *       the highlight, up front so it is right even in the branches below
     *       that return early. -------------------------------------------- */
    for (int i = 0; i < MAX_WINDOWS; i++) windows[i].hover_edge = RESIZE_NONE;
    g_cursor_shape = CURSOR_ARROW;
    {
        window_t *busy = NULL;
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (windows[i].active && (windows[i].resizing || windows[i].dragging)) { busy = &windows[i]; break; }
        if (busy && busy->resizing) {
            g_cursor_shape = edge_to_cursor(busy->resize_edge);
            busy->hover_edge = (u8)busy->resize_edge;
        } else if (busy && busy->dragging) {
            g_cursor_shape = CURSOR_MOVE;
        } else {
            window_t *h = NULL; u32 hz = 0;
            for (int i = 0; i < MAX_WINDOWS; i++) {
                window_t *w = &windows[i];
                if (!w->active || w->minimized || !wm_on_current_desktop(w)) continue;
                if (rect_contains(w->rect, m->x, m->y) && w->z_order >= hz) { h = w; hz = w->z_order; }
            }
            if (h && !h->maximized) {
                u32 e = detect_resize_edge(h, m->x, m->y);
                if (e != RESIZE_NONE) { h->hover_edge = (u8)e; g_cursor_shape = edge_to_cursor(e); }
            }
        }
    }

    /* -- 1. Ongoing window resize ----------------------------------------- */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || !w->resizing) continue;
        if (m->left) {
            i32 dx = m->x - w->drag_ox;
            i32 dy = m->y - w->drag_oy;
            rect_t r = w->restore_rect; /* original rect at resize start */

            switch (w->resize_edge) {
            case RESIZE_RIGHT:
                r.w += dx;
                break;
            case RESIZE_BOTTOM:
                r.h += dy;
                break;
            case RESIZE_LEFT:
                r.x += dx; r.w -= dx;
                break;
            case RESIZE_TOP:
                r.y += dy; r.h -= dy;
                break;
            case RESIZE_BR:
                r.w += dx; r.h += dy;
                break;
            case RESIZE_BL:
                r.x += dx; r.w -= dx; r.h += dy;
                break;
            case RESIZE_TR:
                r.w += dx; r.y += dy; r.h -= dy;
                break;
            case RESIZE_TL:
                r.x += dx; r.w -= dx; r.y += dy; r.h -= dy;
                break;
            }
            /* Enforce minimum size */
            i32 mnw, mnh; app_min_size(w->app, &mnw, &mnh);
            if (r.w < mnw) { r.w = mnw; if (w->resize_edge == RESIZE_LEFT || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_BL) r.x = w->restore_rect.x + w->restore_rect.w - mnw; }
            if (r.h < mnh) { r.h = mnh; if (w->resize_edge == RESIZE_TOP || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_TR) r.y = w->restore_rect.y + w->restore_rect.h - mnh; }
            w->rect = r;
        } else {
            w->resizing = false;
        }
        return;
    }

    /* -- 2. Ongoing window drag ------------------------------------------- */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || !w->dragging) continue;
        if (m->left) {
            rect_t was = w->rect;
            bool ghost_was = s_ghost.on; int ghost_mode = s_ghost.mode;
            wm_damage_window(w);                     /* where it was */
            i32 nx = m->x - w->drag_ox;
            i32 ny = m->y - w->drag_oy;
            
            /* 8px Magnetic snap zone (resistance) */
            #define SNAP_ZONE 8
            if (nx < SNAP_ZONE && nx > -SNAP_ZONE) nx = 0;
            if (ny < SNAP_ZONE && ny > -SNAP_ZONE) ny = 0;
            if (nx + w->rect.w > (i32)SCREEN_W - SNAP_ZONE && nx + w->rect.w < (i32)SCREEN_W + SNAP_ZONE) 
                nx = (i32)SCREEN_W - w->rect.w;
            if (ny + w->rect.h > (i32)SCREEN_H - (i32)TASKBAR_H - SNAP_ZONE && ny + w->rect.h < (i32)SCREEN_H - (i32)TASKBAR_H + SNAP_ZONE)
                ny = (i32)SCREEN_H - (i32)TASKBAR_H - w->rect.h;

            w->rect.x = nx;
            w->rect.y = ny;

            if (w->rect.y < TOPBAR_H) w->rect.y = TOPBAR_H;
            if (w->rect.y > (i32)SCREEN_H - (i32)TASKBAR_H - TITLEBAR_H)
                w->rect.y = (i32)SCREEN_H - (i32)TASKBAR_H - TITLEBAR_H;

            /* Drag to an edge to snap: the top edge fills, the left and
             * right edges take a half. The ghost shows where it will land. */
            {
                i32 uh = (i32)SCREEN_H - (i32)TASKBAR_H, sw = (i32)SCREEN_W;
                s_ghost.on = true;
                if (m->y < 4)            { s_ghost.mode = SNAP_FULL;  s_ghost.r = rect_make(6, 6, sw - 12, uh - 12); }
                else if (m->x < 4)       { s_ghost.mode = SNAP_LEFT;  s_ghost.r = rect_make(6, 6, sw / 2 - 9, uh - 12); }
                else if (m->x >= sw - 4) { s_ghost.mode = SNAP_RIGHT; s_ghost.r = rect_make(sw / 2 + 3, 6, sw - sw / 2 - 9, uh - 12); }
                else s_ghost.on = false;
            }
            wm_damage_window(w);                     /* where it is now */
            /* The snap ghost covers half the screen or more: when it appears,
             * changes or goes, compose the whole frame. */
            if (s_ghost.on != ghost_was || (s_ghost.on && s_ghost.mode != ghost_mode)) gui_damage_full();
            (void)was;
        } else {
            gui_damage_full();                       /* drop: focus, snap, cache refresh */
            w->dragging = false;
            if (s_ghost.on) {
                s_ghost.on = false;
                wm_focus(w);
                if (s_ghost.mode == SNAP_FULL) wm_maximize(w);
                else wm_snap_focused(s_ghost.mode);
            }
        }
        return;
    }
    s_ghost.on = false;

    /* -- 3. Find topmost window under cursor ------------------------------ */
    window_t *hit = NULL; u32 hz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || w->minimized || !wm_on_current_desktop(w)) continue;
        if (rect_contains(w->rect, m->x, m->y) && w->z_order >= hz) {
            hit = w; hz = w->z_order;
        }
    }

    /* The arrange menu belongs to one window; it closes on any click that is
     * not inside it (handled below) and when another window is under a click. */
    if (m->left_clicked)
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (&windows[i] != hit) windows[i].showing_snap_layouts = false;

    /* -- 3b. Scroll wheel -> the window under the cursor. Handled here, BEFORE
     *        the click gate below, so a bare wheel spin (no click) works. Most
     *        apps read w->scroll as a line offset and clamp it in their own
     *        draw; the browser has a pixel scroller. Wheel up decreases the
     *        offset (moves toward the top). ------------------------------- */
    if (hit && hit->focused && (m->x != s_hover_px || m->y != s_hover_py)) {
        s_hover_px = m->x; s_hover_py = m->y;
        hit->wcache.valid = false;                 /* hover states live in app content */
        if (hit->app == APP_BROWSER && !hit->minimized) app_browser_hover(hit, m->x, m->y);
    }
    if (m->scroll_delta != 0 && hit && !hit->minimized) {
        rect_t scr = wm_client_rect(hit);
        if (rect_contains(scr, m->x, m->y)) {
            if (hit->app == APP_BROWSER) {
                app_browser_wheel(hit, m->x, m->y, m->scroll_delta);
            } else if (hit->app == APP_EDITOR && app_editor_scroll(hit, m->x, m->y, m->scroll_delta)) {
                /* the embedded terminal took the wheel */
            } else if (hit->app == APP_SETTINGS && app_settings_scroll(hit, m->x, m->y, m->scroll_delta)) {
                /* the sidebar list took the wheel */
            } else if (hit->app == APP_TERMINAL) {
                app_terminal_scroll(hit, m->scroll_delta * 3);   /* 3 lines / notch */
            } else {
                i32 ns = (i32)hit->scroll - m->scroll_delta * 3;   /* 3 lines / notch */
                hit->scroll = (ns > 0) ? (u32)ns : 0;
            }
        }
    }

    /* -- 4. Continuous left-hold for paint-style apps --------------------- */
    if (m->left && !m->left_clicked && hit && hit->focused) {
        rect_t cr = wm_client_rect(hit);
        if (rect_contains(cr, m->x, m->y)) {
            if (hit->app == APP_PAINT) app_paint_click(hit, m->x, m->y, m);
            if (hit->app == APP_PHOTOS) app_photos_click(hit, m->x, m->y, m);
        }
        if (hit->app == APP_SETTINGS) app_settings_drag(hit, m->x, m->y);
        if (hit->app == APP_EDITOR) app_editor_drag(hit, m->x, m->y);
        return;
    }

    /* -- Right-click on titlebar: close window. Must run before the left-click
     *    gate below, which returned early and made this unreachable. ------- */
    if (m->right_clicked && hit &&
        m->y >= hit->rect.y && m->y < hit->rect.y + TITLEBAR_H) {
        wm_close(hit);
        return;
    }

    /* A slider drag in Settings commits (saves) on release, wherever it ends. */
    if (m->left_released) {
        window_t *fw = wm_focused();
        if (fw && fw->app == APP_SETTINGS) app_settings_release(fw);
        if (fw && fw->app == APP_PHOTOS) app_photos_release(fw, m->x, m->y);
        if (fw && fw->app == APP_PAINT) app_paint_release(fw, m->x, m->y);
        if (fw && fw->app == APP_EDITOR) app_editor_release(fw);
    }

    /* Only discrete clicks from here */
    if (!m->left_clicked) return;
    if (!hit) return;

    /* Focus the clicked window */
    wm_focus(hit);

    /* Click in the arrange menu */
    if (hit->showing_snap_layouts) {
        rect_t sr = wm_snap_rect(hit);
        if (rect_contains(sr, m->x, m->y)) {
            i32 row = wm_snap_row(m->y - sr.y);
            if (row < 0) return;                 /* padding belongs to the menu, not the app underneath */
            hit->showing_snap_layouts = false;
            switch (row) {
            case 0: if (!hit->maximized) wm_maximize(hit); break;
            case 1: wm_snap_focused(SNAP_LEFT); break;
            case 2: wm_snap_focused(SNAP_RIGHT); break;
            case 3: wm_center(hit); break;
            default: wm_tile_all(); break;
            }
            return;
        }
    }

    /* -- 5. The capsule (same geometry as painting and hover) --------------- */
    if (!hit->fullscreen) {
        i32 control = wm_control_hit(hit->rect.x, hit->rect.y, hit->rect.w, TITLEBAR_H, m->x, m->y);
        if (control != WM_CONTROL_NONE) {
            bool was = hit->showing_snap_layouts;
            hit->showing_snap_layouts = false;
            if (control == WM_CONTROL_CLOSE) wm_close(hit);
            if (control == WM_CONTROL_MIN) wm_minimize(hit);
            if (control == WM_CONTROL_MAX) hit->showing_snap_layouts = !was;
            return;
        }
    }
    hit->showing_snap_layouts = false;

    /* -- 6. Edge/corner resize -------------------------------------------- */
    if (!hit->maximized) {
        u32 edge = detect_resize_edge(hit, m->x, m->y);
        if (edge != RESIZE_NONE) {
            hit->resizing     = true;
            hit->resize_edge  = edge;
            hit->drag_ox      = m->x;
            hit->drag_oy      = m->y;
            hit->restore_rect = hit->rect;
            return;
        }
    }

    /* -- 7. Title-bar toolbar, then titlebar drag --------------------------- */
    if (!hit->fullscreen && m->y >= hit->rect.y && m->y < hit->rect.y + TITLEBAR_H &&
        app_toolbar_click(hit, m->x, m->y))
        return;
    if (m->y >= hit->rect.y && m->y < hit->rect.y + TITLEBAR_H) {
        /* Double-click the title bar to fill (or to come back from it). */
        static u32 last_ms = 0, last_id = 0;
        u32 now = timer_ms();
        if (last_id == hit->instance_id && now - last_ms < 400) {
            last_id = 0;
            wm_maximize(hit);
            return;
        }
        last_ms = now; last_id = hit->instance_id;
        /* Drag away from a fill to get the old size back, under the pointer. */
        if (hit->maximized) {
            rect_t r = hit->restore_rect;
            if (r.w < MIN_WIN_W || r.h < MIN_WIN_H) app_default_size(hit->app, (i32)SCREEN_W, (i32)SCREEN_H, &r.w, &r.h);
            r.x = m->x - r.w / 2;
            if (r.x < 0) r.x = 0;
            if (r.x + r.w > (i32)SCREEN_W) r.x = (i32)SCREEN_W - r.w;
            r.y = 0;
            hit->rect = hit->target_rect = r;
            hit->maximized = false;
        }
        hit->dragging = true;
        hit->drag_ox  = m->x - hit->rect.x;
        hit->drag_oy  = m->y - hit->rect.y;
        return;
    }

    /* -- 8. Client-area click — pass absolute screen coords to all handlers */
    rect_t cr = wm_client_rect(hit);
    if (rect_contains(cr, m->x, m->y)) {
        APPGUARD_BEGIN(hit)
        switch (hit->app) {
        case APP_TERMINAL: app_terminal_click(hit, m->x, m->y);    break;
        case APP_FILES:    app_files_click(hit, m->x, m->y, m);    break;
        case APP_CALC:     app_calc_click(hit, m->x, m->y);        break;
        case APP_SYSMON:   app_sysmon_click(hit, m->x, m->y);      break;
        case APP_SETTINGS: app_settings_click(hit, m->x, m->y, m); break;
        case APP_BROWSER:  app_browser_click(hit, m->x, m->y);     break;
        case APP_PKGMGR:   app_pkgmgr_click(hit, m->x, m->y);     break;
        case APP_EDITOR:   app_editor_click(hit, m->x, m->y, m);   break;
        case APP_SCRIPT:   app_script_click(hit, m->x, m->y, m);   break;
        case APP_PAINT:    app_paint_click(hit, m->x, m->y, m);    break;
        case APP_PHOTOS:   app_photos_click(hit, m->x, m->y, m);   break;
        case APP_TIMELINE: app_timeline_click(hit, m->x, m->y);    break;
        case APP_CLOCK:    app_clock_click(hit, m->x, m->y);       break;
        case APP_CALENDAR: app_calendar_click(hit, m->x, m->y);    break;
        case APP_THEMESTUDIO: app_themestudio_click(hit, m->x, m->y); break;
        case APP_USERS:    app_users_click(hit, m->x, m->y);       break;
        case APP_NOTES:    app_notes_click(hit, m->x, m->y);       break;
        case APP_PIP:      app_pip_click(hit, m->x, m->y);         break;
        case APP_CAREFLOW: app_careflow_click(hit, m->x, m->y);    break;
        default: break;
        }
        APPGUARD_END();
    }
}

/* -- Keyboard routing: ONLY to focused window ----------------------------- */
void wm_handle_key(char c, window_t *w) {
    if (!w) return;
    if (clip_app_key(w, c)) return;   /* central Ctrl+C/X/V for registered apps */
    APPGUARD_BEGIN(w)
    switch (w->app) {
    case APP_TERMINAL: app_terminal_key(w, c); break;
    case APP_NOTES:    app_notes_key(w, c);    break;
    case APP_EDITOR:   app_editor_key(w, c);   break;
    case APP_SCRIPT:   app_script_key(w, c);   break;
    case APP_SETTINGS: app_settings_key(w, c); break;
    case APP_BROWSER:  app_browser_key(w, c);  break;
    case APP_PKGMGR:   app_pkgmgr_key(w, c);  break;
    case APP_USERS:    app_users_key(w, c);    break;
    case APP_ABOUT:    app_help_key(w, c);     break;
    case APP_PAINT:    app_paint_key(w, c);    break;
    case APP_PHOTOS:   app_photos_key(w, c);   break;
    case APP_TIMELINE: app_timeline_key(w, c); break;
    case APP_CALENDAR: app_calendar_key(w, c); break;
    case APP_THEMESTUDIO: app_themestudio_key(w, c); break;
    case APP_CALC:     app_calc_key(w, c);     break;
    case APP_FILES:    app_files_key(w, c);    break;
    case APP_MAZE:     app_maze_key(w, c);     break;
    case APP_3D:       app_3d_key(w, c);       break;
    case APP_DOOM:     app_doom_key(w, c);     break;
    case APP_PIP:      app_pip_key(w, c);      break;
    case APP_CAREFLOW: app_careflow_key(w, c); break;
    default: break;
    }
    APPGUARD_END();
}

void desktop_handle_mouse(mouse_t *m) {
    s_empty_hover = flow_empty() && rect_contains(empty_button_rect(), m->x, m->y);
    if (s_empty_hover && m->left_clicked) { launcher_open = true; return; }
    for (int i = 0; i < ICON_COUNT; i++) {
        rect_t r = sidebar_icon_rect(i);
        icons[i].hover = rect_contains(r, m->x, m->y);
        if (m->left_clicked && icons[i].hover) {
            launcher_open = false;
            i32 sw=(i32)SCREEN_W, sh=(i32)SCREEN_H;
            i32 ww, wh;
            app_default_size(icons[i].app, sw, sh, &ww, &wh);
            wm_open(icons[i].app, icons[i].app == APP_FILES ? "Files" : "Settings",
                    (sw - ww) / 2, (sh - wh) / 2 - 10, ww, wh);
        }
    }
}

void wm_minimize_all(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && !windows[i].minimized && wm_on_current_desktop(&windows[i])) {
            windows[i].minimized = true;
            windows[i].focused   = false;
        }
}

/* -- App Launcher overlay (Now in launcher.c) ----------------------------- */
/* Legacy code removed to resolve conflicts with new launcher.c */

/* ---- Flows ---------------------------------------------------------------------
 * A Flow is a desktop with a name, an accent and a Focus switch (gui/flows.h).
 * The list lives in ~/.flows of the signed-in user. Switching a Flow moves the
 * accent (Shelf, focused edge, selection, main button) and its Focus state. */
static fs_node_t *flows_file(bool create) {
    const char *u = user_current_name();
    if (!u || !u[0]) return NULL;
    char home[64]; ksprintf(home, "/home/%s", u);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) return NULL;
    fs_node_t *f = vfs_find(h, ".flows");
    return f ? f : (create ? vfs_mkfile(h, ".flows") : NULL);
}

static void desks_save(void) {
    fs_node_t *f = flows_file(true);
    if (!f) return;                                  /* guests keep theirs until reboot */
    char buf[FLOWS_FILE_MAX];
    u32 n = flows_serialize(&g_flows, buf, sizeof buf);
    vfs_write(f, buf, n);
}

/* The accent and Focus state of the Flow in front. */
static void flow_apply(void) {
    u32 want = g_flows.follow ? g_flows.accent[g_current_desktop] : settings_get()->accent;
    if (theme_get_accent() != want) theme_set_accent(want);
    notify_set_dnd(g_flows.focus[g_current_desktop] != 0);
    notify_release();                                /* what waited for this Flow arrives now */
    motion_set_reduced(g_flows.reduce_motion);
}

/* Shell preferences kept with the Flows (per user, ~/.flows). */
bool wm_pref_reduce_motion(void) { return g_flows.reduce_motion; }
bool wm_pref_ui_sounds(void)     { return g_flows.ui_sounds; }
u32  wm_pref_care_key(void)      { return g_flows.care_key; }
static void desks_save(void);
void wm_pref_set_reduce_motion(bool on) { g_flows.reduce_motion = on; motion_set_reduced(on); desks_save(); }
void wm_pref_set_ui_sounds(bool on)     { g_flows.ui_sounds = on; desks_save(); }
void wm_pref_set_care_key(u32 k)        { g_flows.care_key = k ? 1 : 0; desks_save(); }

void wm_desktops_load(void) {
    flows_init(&g_flows);
    fs_node_t *f = flows_file(false);
    if (f && f->size && f->size < FLOWS_FILE_MAX) flows_parse(&g_flows, vfs_file_str(f), f->size);
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].desktop != 0xFF && windows[i].desktop >= g_desks.count) windows[i].desktop = 0;
    if (g_current_desktop >= g_desks.count) g_current_desktop = 0;
    flow_apply();
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
}

u32 wm_desktop_count(void) { return g_desks.count; }
const char *wm_desktop_name(u32 d) { return desks_name(&g_desks, d); }

void wm_desktop_rename(u32 d, const char *name) {
    if (desks_rename(&g_desks, d, name)) desks_save();
}

u32  wm_flow_accent(u32 d) { return d < g_desks.count ? g_flows.accent[d] : 0; }
bool wm_flow_focus(u32 d)  { return d < g_desks.count && g_flows.focus[d]; }
bool wm_flow_follow(void)  { return g_flows.follow; }
bool wm_flow_can_add(void) { return g_desks.count < FLOW_MAX; }

void wm_flow_set_accent(u32 d, u32 accent) {
    if (d >= g_desks.count || accent >= TK_AC_COUNT) return;
    g_flows.accent[d] = (u8)accent;
    desks_save();
    flow_apply();
}

void wm_flow_set_focus(u32 d, bool on) {
    if (d >= g_desks.count) return;
    g_flows.focus[d] = on;
    desks_save();
    flow_apply();
}

void wm_flow_set_follow(bool on) {
    g_flows.follow = on;
    desks_save();
    flow_apply();
}

/* Number of windows a Flow holds (minimized ones count). */
u32 wm_flow_window_count(u32 d) {
    u32 n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].desktop == d) n++;
    return n;
}

int wm_desktop_new(void) {
    int i = flows_add(&g_flows);
    if (i < 0) return -1;
    pins_flow_added((u32)i);
    desks_save();
    wm_switch_desktop((u32)i);
    return i;
}

bool wm_desktop_delete(u32 d) {
    if (g_desks.count <= 1 || d >= g_desks.count) return false;
    u32 into = d > 0 ? d - 1 : 1;                    /* the neighbour that inherits its windows */
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || w->desktop == 0xFF) continue;
        if (w->desktop == d) w->desktop = (u8)into;
        if (w->desktop > d) w->desktop--;
    }
    u32 cur = g_current_desktop;
    flows_remove(&g_flows, d);
    pins_flow_removed(d);
    if (cur == d) cur = into > d ? into - 1 : into;
    else if (cur > d) cur--;
    desks_save();
    g_current_desktop = cur;
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
    wm_switch_desktop(cur);
    return true;
}

void wm_desktop_move_window(window_t *w, u32 d) {
    if (!w || d >= g_desks.count) return;
    w->desktop = (u8)d;
    if (d != g_current_desktop) { w->focused = false; wm_refocus_after(w); }
}

bool wm_desktop_switch_pending(u32 *from) {
    if (!s_desk_pending) return false;
    s_desk_pending = false;
    *from = s_desk_from;
    return true;
}

void wm_switch_desktop(u32 d) {
    if (d >= g_desks.count) return;
    if (d != g_current_desktop) {
        /* Not saved here: a file write mid-switch stalled the slide's first frame.
         * The session signature includes the current Flow, so gui.c's settle-and-
         * save pass writes it a few seconds later (and lock / log-out save at once). */
        if (!s_desk_pending) s_desk_from = g_current_desktop;   /* two quick switches slide from where the eye was */
        s_desk_pending = true;
        shell_sound(1 /* UI_SND_FLOW */);
    }
    g_current_desktop = d;
    window_t *top = NULL; u32 bz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        w->focused = false;
        w->showing_snap_layouts = false;
        if (w->active && !w->minimized && wm_on_current_desktop(w) && w->z_order >= bz) { top = w; bz = w->z_order; }
    }
    if (top) top->focused = true;
    flow_apply();
}

/* ---- Session: what each Flow holds, across a log-out or a restart -------------
 * ~/.session lists the open windows: app, Flow, rectangle, state and title.
 * It is written when the Flow changes, before a lock, log-out, restart or
 * shut-down, and a few seconds after windows move. At sign-in the windows are
 * reopened through the normal wm_open path in their Flows. Open documents,
 * scroll positions and terminal scrollback are not saved in this version, so
 * apps come back empty. A missing or damaged file just means an empty session:
 * every line is checked and anything odd is skipped. */
#define SESSION_MAGIC "careos-session 1"
#define SESSION_MAX   (MAX_WINDOWS * (96 + FS_PATH_MAX) + 64)

static bool session_app_ok(app_id_t a) {
    return a > APP_NONE && a <= APP_CALENDAR && a != APP_SCRIPT && a != APP_DOOM;
}

bool app_editor_open_path(window_t *w, const char *path);        /* apps/app_editor.c */
bool app_files_open_dir(window_t *w, const char *path);          /* apps/app_files.c  */
void app_photos_doc(window_t *w, char *out, u32 cap);            /* apps/app_photos.c */
bool app_photos_load(window_t *w, const char *path);

/* What the window has open, so the session can put it back: the folder for
 * Files, the picture for Photos, the file for the editor. "" for the rest. */
static void session_doc(window_t *w, char *out, u32 cap) {
    out[0] = 0;
    if (w->app == APP_FILES && w->fm_dir) { vfs_get_path(w->fm_dir, out, cap); if (!out[0]) kstrcpy(out, "/"); }
    else if (w->app == APP_EDITOR) { kstrncpy(out, w->editor_path, cap - 1); out[cap - 1] = 0; }
    else if (w->app == APP_PHOTOS) app_photos_doc(w, out, cap);
    for (const char *c = out; *c; c++) if ((unsigned char)*c < 32) { out[0] = 0; break; }   /* keep the file one line each */
}

/* Changes whenever something the session file records changes. */
u32 wm_session_signature(void) {
    u32 k = 2166136261u ^ g_current_desktop;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || !session_app_ok(w->app) || w->anim_kind == WM_ANIM_CLOSE) continue;
        rect_t r = w->animating ? w->target_rect : w->rect;
        u32 parts[8] = { (u32)w->app, w->desktop, (u32)r.x, (u32)r.y, (u32)r.w, (u32)r.h, w->minimized, w->maximized };
        for (u32 p = 0; p < 8; p++) k = (k ^ parts[p]) * 16777619u;
        char doc[FS_PATH_MAX]; session_doc(w, doc, sizeof doc);
        for (const char *c = doc; *c; c++) k = (k ^ (u8)*c) * 16777619u;
    }
    return k;
}

void wm_session_save(void) {
    fs_node_t *f = carehub_home_file(".session", true);
    if (!f) return;                                   /* guests without a home keep nothing */
    static char buf[SESSION_MAX];
    ksprintf(buf, "%s %u\n", SESSION_MAGIC, g_current_desktop);
    u32 n = (u32)kstrlen(buf);
    for (int i = 0; i < MAX_WINDOWS && n + 96 + FS_PATH_MAX < SESSION_MAX; i++) {
        window_t *w = &windows[i];
        if (!w->active || !session_app_ok(w->app) || w->desktop == 0xFF || w->anim_kind == WM_ANIM_CLOSE) continue;
        rect_t r = w->maximized ? w->restore_rect : (w->animating ? w->target_rect : w->rect);
        u32 flags = (w->minimized || w->anim_kind == WM_ANIM_MINIMIZE ? 1u : 0u) | (w->maximized ? 2u : 0u);
        /* The title, then a tab and what the window had open (when it has something). */
        char doc[FS_PATH_MAX]; session_doc(w, doc, sizeof doc);
        ksprintf(buf + n, "%u %u %d %d %d %d %u %s", (u32)w->app, w->desktop, r.x, r.y, r.w, r.h, flags, w->title);
        n += (u32)kstrlen(buf + n);
        if (doc[0]) { ksprintf(buf + n, "\t%s", doc); n += (u32)kstrlen(buf + n); }
        buf[n++] = '\n'; buf[n] = 0;
    }
    vfs_write(f, buf, n);
}

/* Reads an integer and the space after it; false on anything else. */
static bool session_int(const char **p, i32 *out) {
    const char *s = *p;
    bool neg = *s == '-';
    if (neg) s++;
    if (*s < '0' || *s > '9') return false;
    i32 v = 0;
    while (*s >= '0' && *s <= '9') { if (v > 100000) return false; v = v * 10 + (*s - '0'); s++; }
    if (*s != ' ') return false;
    *p = s + 1;
    *out = neg ? -v : v;
    return true;
}

/* Reopens last time's windows. Returns how many came back. */
u32 wm_session_restore(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i].active) return 0;   /* a lock, not a sign-in */
    fs_node_t *f = carehub_home_file(".session", false);
    if (!f || !f->size || f->size >= SESSION_MAX) return 0;
    static char buf[SESSION_MAX];
    kmemcpy(buf, vfs_file_str(f), f->size);
    buf[f->size] = 0;
    u32 ml = (u32)kstrlen(SESSION_MAGIC);
    if (kstrncmp(buf, SESSION_MAGIC, ml) != 0 || buf[ml] != ' ') return 0;
    const char *p = buf + ml + 1;
    i32 cur = 0;
    while (*p >= '0' && *p <= '9') { cur = cur * 10 + (*p - '0'); p++; if (cur > 64) return 0; }
    if (*p != '\n') return 0;
    p++;
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - (i32)TASKBAR_H;
    u32 opened = 0;
    while (*p && opened < MAX_WINDOWS) {
        const char *eol = p;
        while (*eol && *eol != '\n') eol++;
        i32 app, flow, x, y, w, h, flags;
        const char *q = p;
        bool ok = session_int(&q, &app) && session_int(&q, &flow) && session_int(&q, &x) && session_int(&q, &y) &&
                  session_int(&q, &w) && session_int(&q, &h) && session_int(&q, &flags);
        ok = ok && session_app_ok((app_id_t)app) && flow >= 0 && (u32)flow < g_desks.count &&
             w >= 120 && h >= 80 && w <= 8192 && h <= 8192 && q < eol;
        if (ok) {
            char title[32]; u32 tl = 0;
            for (; q < eol && *q != '\t' && tl < sizeof title - 1; q++) if ((unsigned char)*q >= 32) title[tl++] = *q;
            title[tl] = 0;
            char doc[FS_PATH_MAX]; u32 dl = 0;
            while (q < eol && *q != '\t') q++;
            if (q < eol) for (q++; q < eol && dl < sizeof doc - 1; q++) doc[dl++] = *q;
            doc[dl] = 0;
            g_current_desktop = (u32)flow;
            window_t *win = wm_app_multi((app_id_t)app) ? wm_open_new((app_id_t)app, title, x, y, w, h)
                                                        : wm_open((app_id_t)app, title, x, y, w, h);
            if (win && win->desktop == (u32)flow) {
                rect_t r = win->rect;                     /* wm_open applied the app's minimum size */
                r.x = x; r.y = y;
                if (r.w > sw) r.w = sw;
                if (r.h > uh) r.h = uh;
                if (r.x + r.w > sw) r.x = sw - r.w;
                if (r.y + r.h > uh) r.y = uh - r.h;
                if (r.x < 0) r.x = 0;
                if (r.y < 0) r.y = 0;
                win->rect = win->restore_rect = win->target_rect = r;
                win->animating = false; win->anim_kind = WM_ANIM_NONE; win->opacity = 255;   /* no 20 windows opening at once */
                win->focused = false;
                if (doc[0]) {                             /* a folder or file that has gone is simply not reopened */
                    if (app == APP_FILES) app_files_open_dir(win, doc);
                    else if (app == APP_EDITOR) app_editor_open_path(win, doc);
                    else if (app == APP_PHOTOS) app_photos_load(win, doc);
                }
                if (flags & 2) wm_maximize(win);
                if (flags & 1) win->minimized = true;
                opened++;
            }
        }
        p = *eol ? eol + 1 : eol;
    }
    g_current_desktop = (u32)cur < g_desks.count ? (u32)cur : 0;
    wm_switch_desktop(g_current_desktop);                /* focus the top window of the Flow in front */
    return opened;
}

/* Instant part of the desktop layer's look: shortcut hover and whether the
 * hero shows (a maximized window hides it). */
u32 desktop_layer_key(void) {
    u32 k = flow_empty() ? 1u : 0u;
    if (s_empty_hover) k |= 2u;
    for (int i = 0; i < ICON_COUNT; i++) if (icons[i].hover) k |= 4u << i;
    return k | (g_current_desktop << 16) | (theme_get_accent() << 24);
}

/* Pointer routing (gui.c): the window manager owns the pointer while a window
 * is being dragged or resized, while a snap-layout flyout is open, and over
 * any visible window -- so a click on a window never reaches the desktop
 * widgets, shortcuts or hero search drawn underneath it. */
bool wm_busy(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const window_t *w = &windows[i];
        if (w->active && (w->dragging || w->resizing || w->showing_snap_layouts)) return true;
    }
    return false;
}

bool wm_pointer_owner(i32 x, i32 y) {
    if (wm_busy()) return true;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const window_t *w = &windows[i];
        if (w->active && !w->minimized && wm_on_current_desktop(w) && rect_contains(w->rect, x, y))
            return true;
    }
    return false;
}

void desktop_clear_hover(void) {
    for (int i = 0; i < ICON_COUNT; i++) icons[i].hover = false;
}

/* The open window with this instance id, or NULL (slot addresses are reused; ids are not). */
window_t *wm_find_instance(u32 id) {
    if (!id) return NULL;
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].instance_id == id) return &windows[i];
    return NULL;
}
