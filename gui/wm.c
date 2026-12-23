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
#include "theme.h"
#include "clipboard.h"
#include "ctxmenu.h"
#include "deskdrag.h"
#include "cscale.h"
#include "kernel.h"
#include "gui.h"
#include "wl/wl_apps.h"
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
#include "snapmath.h"
#include "winfit.h"
#include "snap_assist.h"
#include "palette.h"
#include "canvas.h"
#include "careshell.h"
#include "perf.h"
#include "frost.h"
#include "par.h"
#include "motion.h"
#include "hang.h"
_Static_assert(SNAP_LEFT == SNAPM_LEFT && SNAP_BR == SNAPM_BR && SNAP_FULL == SNAPM_FULL, "snap ids");
#include "wl/wl_careos.h"
#include "appguard.h"      /* trust: a faulting app closes, the desktop stays */
#include "../apps/drafts.h"
/* merge: an app call is guarded against hangs (outer, gui/hang.c) and faults
 * (inner, gui/appguard.c). A hang unwinds past the appguard frame, so the
 * appguard depth is restored after the hang guard closes. */
#define APP_GUARD_BEGIN(w, force) { int _agd = appguard_depth(); HANG_GUARD_BEGIN(w, force) APPGUARD_BEGIN(w)
#define APP_GUARD_END()           APPGUARD_END() HANG_GUARD_END() appguard_pop(_agd); }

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
static flows_t g_flows = { { 3, { "Development", "Study", "Personal" } },
                           { TK_AC_DEVELOP, TK_AC_STUDY, TK_AC_CREATE }, { 0 }, true, false, true, 0, 2 };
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

bool wm_shown(const window_t *w) { return wm_on_current_desktop(w); }

void wm_shift(window_t *w, i32 dx, i32 dy) {
    rect_t *all[4] = { &w->rect, &w->target_rect, &w->restore_rect, &w->anim_from };
    for (int k = 0; k < 4; k++) { all[k]->x += dx; all[k]->y += dy; }
    w->glide.on = false;
}
void wm_set_flow(window_t *w, u32 d) {
    if (w->desktop < FLOW_MAX && d < FLOW_MAX && w->desktop != d) {
        i32 ax, ay, bx, by;                             /* it sits on the screen there as it did here */
        canvas_corner(w->desktop, &ax, &ay); canvas_corner(d, &bx, &by);
        wm_shift(w, bx - ax, by - ay);
        w->fs_rect.x += bx - ax; w->fs_rect.y += by - ay;       /* what full screen leads back to */
    }
    w->desktop = d;
}
void wm_pin(window_t *w, bool on) {
    if (w->pinned == on) return;
    w->pinned = on;
    w->desktop = on ? 0xFF : g_current_desktop;         /* not a colour: in every Flow */
    gui_damage_full();
}

/* Last pointer position seen by wm_handle_mouse: an unfocused window with the
 * pointer near it may show hover effects, so it is drawn live, not cached. */
static i32 s_wm_mouse_x = -10000, s_wm_mouse_y = -10000;
/* The topmost window within 16 px of the pointer (set by wm_touch_input). Only it can show hover effects; windows below it cannot. */
static const window_t *s_wm_hover_top;

i32 wm_shadow_margin(void) { i32 r = 40 * theme_num(LK_SHADOW_SIZE) / 1000; return (r > 40 ? r : 40) + 4; }

static u32 wm_theme_id(void) {
    return theme_generation() * 2654435761u;       /* a new number for every change of any token */
}

/* Apps whose pixels change on their own every frame or two. */
static bool wm_app_always_live(const window_t *w) {
    switch (w->app) {
    case APP_CLOCK:                                    /* the monitors: touched when they have measured */
    case APP_DOOM: case APP_MAZE: case APP_3D: case APP_PIP:
        return true;
    case APP_BROWSER:
        return w->browser_loading || app_browser_live(w);   /* a playing video */
    default:
        return false;
    }
}

/* Something happened that can change what w shows: redraw it soon. */
void wm_touch(window_t *w) { if (w) w->touch++; }
void wm_touch_app(app_id_t app) {
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i].active && windows[i].app == app) windows[i].touch++;
}

/* -- The spatial look: glass, smooth corners, a ring that fades in -------------- */
#define RING_MS 160
/* How solid a window's background is; 255: no glass. */
static u8 glass_alpha(void) { return glass_on() && gfx_frost() ? theme_glass().window : 255; }

/* Apps that show pictures: there a background colour is part of the content. */
static bool shows_pictures(const window_t *w) {
    switch (w->app) {
    case APP_BROWSER: case APP_PAINT: case APP_PHOTOS: case APP_DOOM: case APP_MAZE: case APP_3D: case APP_LINUX: return true;
    default: return false;
    }
}
u32 app_terminal_ground(void);
static void glass_keys(u32 key[FROST_KEYS]) {
    key[0] = g_theme->surface; key[1] = g_theme->pane; key[2] = app_terminal_ground(); key[3] = key[0];
}

bool wm_ring_tick(void) {
    bool moved = false;
    u32 now = timer_ms();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active) continue;
        u8 to = w->focused ? 255 : 0;
        u32 dt = now - w->ring_ms;
        if (dt > 33) dt = 33;
        if (w->ring == to || !canvas_on() || motion_reduced()) {
            if (w->ring != to && canvas_on()) { wm_damage_window(w); moved = true; }
            w->ring = to; w->ring_ms = now;
            continue;
        }
        i32 step = (i32)(dt * 255 / RING_MS);
        if (!step) continue;
        i32 v = to ? w->ring + step : w->ring - step;
        w->ring = (u8)(v < 0 ? 0 : v > 255 ? 255 : v); w->ring_ms = now;
        wm_damage_window(w); moved = true;
    }
    return moved;
}

static void wm_surface_query(const window_t *w, wcache_query_t *q) {
    kmemset(q, 0, sizeof *q);
    q->focused  = w->focused;
    q->live     = wm_app_always_live(w) || g_inspect_on;
    q->w = w->rect.w; q->h = w->rect.h;
    q->now_ms   = timer_ms();
    q->theme_id = wm_theme_id() ^ (canvas_on() ? 0x01000000u + glass_alpha() : 0u);
    q->font_id  = font_active_index();
    /* Being dragged changes where a window is, not what is in it. */
    q->touch    = w->dragging && w->wcache.valid ? w->wcache.touch : w->touch;
    q->stagger_ms = (u32)((w - windows) * 97 % 400);
    rect_t at = canvas_rect(w->rect);
    q->hidden   = at.x >= (i32)SCREEN_W || at.y >= (i32)SCREEN_H || at.x + at.w <= 0 || at.y + at.h <= 0;
    q->min_ms   = canvas_camera()->zoom < CANVAS_SMALL_ZOOM ? CANVAS_SMALL_MS : 0;
}

/* Damage a window's footprint, shadow included (v0.10 partial frames). */
void wm_damage_window(const window_t *w) {
    if (!w || !w->active || w->minimized) return;
    i32 m = WM_SHADOW_MARGIN;
    rect_t r = canvas_rect(rect_make(w->rect.x - m, w->rect.y - m, w->rect.w + 2 * m, w->rect.h + 2 * m + 24));
    gui_damage(r.x, r.y, r.w, r.h);
}

bool wm_drag_active(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].dragging) return true;
    return false;
}

bool wm_in_hand(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && (windows[i].dragging || windows[i].resizing)) return true;
    return false;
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
    rect_t f = shell_free();
    return rect_make(f.x + icons[idx].x, f.y + icons[idx].y, SHORTCUT_W, shortcut_h());
}

static void layout_icons(void) {
    i32 y = 14;                                  /* the spatial desktop's bars move them in, see below */
    for (int i = 0; i < ICON_COUNT; i++) {
        icons[i].x = 14;
        icons[i].y = y;
        y += shortcut_h() + SHORTCUT_GAP;
    }
}

/* Text straight on a picture: the picture behind it decides whether it is light or
 * dark. On the quiet backgrounds it is the theme's ink. */
static u32 ink_on_picture(i32 x, i32 y, i32 w, i32 h, u32 ink) {
    if (wallpaper_is_quiet() || w < 1 || h < 1) return ink;
    u32 r = 0, g = 0, b = 0, n = 0;
    for (i32 j = 0; j < 4; j++)
        for (i32 i = 0; i < 12; i++) {
            u32 c = gfx_getpixel(x + (2 * i + 1) * w / 24, y + (2 * j + 1) * h / 8);
            r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; n++;
        }
    return palette_readable(ink, rgb(r / n, g / n, b / n), 450);
}

static void draw_desktop_icon(const desktop_icon_t *ic) {
    rect_t r = sidebar_icon_rect((int)(ic - icons));
    if (ic->hover)
        gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_TILE, g_theme->is_dark ? CD_WHITE : g_theme->ink,
                               g_theme->is_dark ? 15 : 14);
    bool folder = ic->app == APP_FILES;
    i32 px = r.x + (r.w - SHORTCUT_PLATE_W) / 2, py = r.y + 8;
    gfx_rect_rounded(px, py, SHORTCUT_PLATE_W, SHORTCUT_PLATE_H, TK_R_BUTTON,
                     folder ? tk_soft(g_theme->ground) : g_theme->card);
    ui_glyph(folder ? UI_GLYPH_FOLDER : UI_GLYPH_IMAGE, px + (SHORTCUT_PLATE_W - 26) / 2,
             py + (SHORTCUT_PLATE_H - 26) / 2, 26, folder ? g_theme->ac_tx : g_theme->dim);
    i32 tw = gfx_str_role_width(ic->label, FONT_ROLE_UI, 0, FONT_W_BOLD);
    i32 lx = r.x + (r.w - tw) / 2, ly = py + SHORTCUT_PLATE_H + 6;
    gfx_str_role(lx, ly, ic->label, ink_on_picture(lx, ly, tw, gfx_role_line_h(FONT_ROLE_UI, 0), g_theme->ink),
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

/* From far away the Flows are seen, not this one's message. */
static bool says_empty(void) { return flow_empty() && (!canvas_on() || canvas_camera()->zoom >= CAMERA_ONE * 45u / 100u); }

static void desktop_draw_empty(void) {
    if (!says_empty()) return;
    i32 sw = (i32)SCREEN_W, y = 300 * (i32)SCREEN_H / 900;
    char head[DESK_NAME_MAX + 12];
    ksprintf(head, "%s is empty", wm_desktop_name(g_current_desktop));
    /* Display 700 (canvas: 26 px, -0.02 em; 28 px is the nearest face). */
    i32 w = gfx_str_head_width(head, 26);
    gfx_str_head((sw - w) / 2, y, head, ink_on_picture((sw - w) / 2, y, w, gfx_head_line_h(26), g_theme->ink), 26);
    y += gfx_head_line_h(26) + 10;
    static const char *const body[2] = { "Open anything here and CareOS remembers it",
                                         "as part of this Flow." };
    for (int i = 0; i < 2; i++) {
        w = gfx_str_role_width(body[i], FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role((sw - w) / 2, y, body[i],
                     ink_on_picture((sw - w) / 2, y, w, gfx_role_line_h(FONT_ROLE_UI, 1), g_theme->dim), FONT_ROLE_UI, 1, FONT_W_REGULAR);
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
/* That of one window: a Linux program says itself how small (and how large) its windows may be. */
static void win_limits(const window_t *w, i32 *mnw, i32 *mnh, i32 *mxw, i32 *mxh) {
    *mxw = *mxh = 0;
    if (w->app == APP_LINUX) wl_win_limits(w, mnw, mnh, mxw, mxh);
    else app_min_size(w->app, mnw, mnh);
}
void app_min_size(app_id_t app, i32 *w, i32 *h) {
    if (app == APP_LINUX) { *w = 160; *h = TITLEBAR_H + 40; return; }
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
    rect_t room = shell_free();                 /* on a small screen: what there is */
    if (mw > room.w) mw = room.w;
    if (mh > room.h) mh = room.h;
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
static rect_t wm_dock_rect_for(const window_t *w) {
    rect_t r;
    if (taskbar_slot_rect(w->app, w->prog, &r)) return canvas_unrect(r);
    i32 mw = 80, mh = 48;
    return canvas_unrect(rect_make((i32)SCREEN_W / 2 - mw / 2,
                                   (i32)SCREEN_H - (i32)TASKBAR_H - mh / 2, mw, mh));
}

/* A place given for the screen, moved to where the camera looks at zoom 1. */
static rect_t wm_in_view(rect_t r) {
    i32 ox, oy; canvas_origin(&ox, &oy);
    return rect_make(r.x + ox, r.y + oy, r.w, r.h);
}
/* The same for a window that fills or snaps, also in a Flow that is not in front. */
static rect_t wm_in_its_view(const window_t *w, rect_t r) {
    i32 ox, oy;
    if (wm_on_current_desktop(w)) { canvas_unzoom(); return wm_in_view(r); }
    canvas_corner(w->desktop, &ox, &oy);
    return rect_make(r.x + ox, r.y + oy, r.w, r.h);
}
/* The whole screen above the Shelf, which is what a filled window covers. */
static rect_t wm_fill_rect(const window_t *w) { return wm_in_its_view(w, shell_free()); }
/* All of the screen, the bars' places too: a window in full screen. */
static rect_t wm_full_rect(const window_t *w) { return wm_in_its_view(w, rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H)); }
static fit_t fit_of(rect_t r) { return (fit_t){ r.x, r.y, r.w, r.h }; }
static rect_t rect_of(fit_t f) { return rect_make(f.x, f.y, f.w, f.h); }
/* Where w is, or is on its way to. */
static rect_t wm_place(const window_t *w) { return w->animating ? w->target_rect : w->rect; }

/* w goes there: by itself, unless a transition is under way (that then ends there)
 * or nothing should move. */
static void wm_glide(window_t *w, rect_t to) {
    w->target_rect = to;
    w->glide_hand = false;
    if (w->anim_kind != WM_ANIM_NONE) w->rect = to;
    else if (motion_reduced()) { w->rect = to; w->animating = false; }
    else { w->animating = true; w->anim_start_tick = timer_ms(); }
    gui_damage_full();
}

/* -- Transitions -----------------------------------------------------------
 * Every open/close/minimise/restore is a spring p (Q16): 0 = at anim_from, 1 =
 * home (target_rect). The window is drawn at lerp(anim_from, home, p) with a fade
 * that is solid by p = 0.6. Because it is a spring, asking for the opposite
 * transition mid-flight just retargets it: position and speed carry over. */
static bool wm_in_transition(const window_t *w) {
    return w->animating && w->anim_kind != WM_ANIM_NONE;
}

/* The camera w is seen through. On the canvas a window keeps its place and size
 * during a transition and its finished picture is drawn smaller, on its way
 * from (or to) anim_from; on the classic desktop the rect itself moves. */
static camera_t wm_view(const window_t *w) {
    const camera_t *c = canvas_camera();
    if (canvas_on() && w->pinned && !wm_in_transition(w)) {    /* carried along in whole pixels: it stands still */
        camera_t still = *c;
        still.x = (still.x + 32768) >> 16 << 16; still.y = (still.y + 32768) >> 16 << 16;
        return still;
    }
    if (!canvas_on() || !wm_in_transition(w)) return *c;
    const rect_t *h = &w->target_rect, *f = &w->anim_from;
    i64 p = w->anim_sp.pos < 0 ? 0 : w->anim_sp.pos > SPRING_ONE ? SPRING_ONE : w->anim_sp.pos;
    i64 hx = (i64)(2 * h->x + h->w) * 32768, hy = (i64)(2 * h->y + h->h) * 32768;
    i64 fx = (i64)(2 * f->x + f->w) * 32768, fy = (i64)(2 * f->y + f->h) * 32768;
    i64 k = h->w > 0 ? (i64)f->w * 65536 / h->w : 65536;
    return camera_through(c, hx, hy, fx + (hx - fx) * p / 65536, fy + (hy - fy) * p / 65536, (u32)(k + (65536 - k) * p / 65536));
}

/* Dragged or resized on the canvas: the window follows the hand on a stiff spring. */
static void wm_lead(window_t *w, rect_t to) {
    w->target_rect = to;
    if (motion_reduced()) {
        wm_damage_window(w); w->rect = to; wm_damage_window(w);
        if (w->anim_kind == WM_ANIM_NONE) w->animating = false;
        return;
    }
    w->animating = w->glide_hand = true;
}
static bool s_glided;
bool wm_glided(void) { bool g = s_glided; s_glided = false; return g; }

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
    if (w->surface) { u32 id = w->surface; w->surface = 0; surface_destroy(id); }
    mip_free(&w->mips);
    if (appguard_crashed(w)) goto app_gone;        /* trust: its state is suspect; the draft holds the text */
    HANG_GUARD_BEGIN(w, true)         /* even a frozen app gets to save; if it hangs here too, the rest still goes */
    if (w->app == APP_TERMINAL) app_terminal_close(w);
    if (w->app == APP_FILES) app_files_close(w);
    if (w->app == APP_NOTES) app_notes_close(w);   /* saves before the state goes */
    if (w->app == APP_EDITOR) app_editor_close(w);
    if (w->app == APP_SCRIPT) app_script_close(w);
    if (w->app == APP_PHOTOS) app_photos_close(w);
    if (w->app == APP_PAINT) app_paint_close(w);
    if (w->app == APP_LINUX) app_linux_close(w);
    HANG_GUARD_END()
app_gone:
    hang_forget(w);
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
    if (w->undo) { extern void tedit_undo_free(struct tundo *u); tedit_undo_free(w->undo); w->undo = NULL; }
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
    wm_transition(w, WM_ANIM_RESTORE, wm_dock_rect_for(w), home, 0, SPRING_ONE, MOTION_WINDOW);
    wm_focus(w);
    canvas_reveal(w);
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
           app == APP_PAINT || app == APP_HELP || app == APP_LINUX;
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
    {   /* Never open an app smaller than it can lay out, nor larger than the room there is. */
        i32 mnw, mnh; app_min_size(app, &mnw, &mnh);
        rect_t room = shell_free();
        if (w > room.w) w = room.w;
        if (h > room.h) h = room.h;
        if (w < mnw) w = mnw;
        if (h < mnh) h = mnh;
    }

    /* If app already open -- restore + focus, no re-init. wm_open_new() asks
     * for a second window of an app that keeps its state per window. */
    bool force_new = s_force_new;
    s_force_new = false;
    window_t *open = force_new || app == APP_NONE || app == APP_SCRIPT ? NULL : wm_app_here(app);     /* script apps run many at once */
    if (open) {
        if (open->minimized) wm_start_restore(open);            /* grow from dock */
        else               { wm_focus(open); canvas_reveal(open); }
        serial_write("  [wm_open] restored existing window\n");
        return open;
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

        rect_t room = shell_free();

        /* All of it between the bars. */
        win->rect         = wm_in_view(rect_of(fit_inside((fit_t){ fx, fy, w, h }, fit_of(room))));
        win->restore_rect = win->rect;
        win->target_rect  = win->rect;

        /* macOS-style open: scale up from ~95% about the centre + fade in.
         * opacity starts at 0 so the full-size rect never flashes before the
         * first animation tick moves it. */
        /* Open: grows from 96 % and fades in, so it reads as coming forward. */
        wm_transition(win, WM_ANIM_OPEN, rect_scale_center(win->rect, canvas_on() ? 92 : 96), win->rect, 0, SPRING_ONE,
                      canvas_on() ? MOTION_OPEN : MOTION_WINDOW);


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
    motion_preset_t feel = canvas_on() ? MOTION_OPEN : MOTION_EXIT;
    if (wm_in_transition(w)) wm_reverse(w, WM_ANIM_CLOSE, 0, feel);
    else wm_transition(w, WM_ANIM_CLOSE, rect_scale_center(w->rect, canvas_on() ? 92 : 97), w->rect, SPRING_ONE, 0, feel);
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
    if (!wm_on_current_desktop(w)) wm_switch_desktop(w->desktop);       /* somebody picked it: they want to be there */
    for (int i = 0; i < MAX_WINDOWS; i++) windows[i].focused = false;
    w->focused = true;
    w->z_order = wm_next_z++;
}

void wm_unfocus(void) { for (int i = 0; i < MAX_WINDOWS; i++) windows[i].focused = false; }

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
        w->anim_from = wm_dock_rect_for(w);
        wm_reverse(w, WM_ANIM_MINIMIZE, 0, MOTION_EXIT);
    } else {
        wm_transition(w, WM_ANIM_MINIMIZE, wm_dock_rect_for(w), w->rect, SPRING_ONE, 0, MOTION_EXIT);
    }

    if (w->focused) { w->focused = false; wm_refocus_after(w); }
}

static rect_t snap_place(const window_t *w, int mode);
static void wm_refit(window_t *w);

/* The whole screen for one window: no title bar, no bars (they come back when the
 * pointer rests at the bottom: gui/barpeek.h). wm_maximize() (Ctrl+Alt+F) and F11
 * lead out again, to what the window was before: floating, snapped or filled. */
void wm_set_fullscreen(window_t *w, bool on) {
    if (!w || w->fullscreen == on) return;
    if (on) {
        w->fs_max = w->maximized; w->fs_snap = w->snap; w->fs_rect = wm_place(w);
        if (!w->maximized && !w->snap) w->restore_rect = w->fs_rect;
        w->maximized = w->fullscreen = true;
        w->snap = 0;
        w->showing_snap_layouts = false;
        wm_glide(w, wm_full_rect(w));
        if (w->anim_kind == WM_ANIM_OPEN) w->anim_from = rect_scale_center(w->rect, canvas_on() ? 92 : 96);
    } else {
        w->fullscreen = false;
        w->maximized = w->fs_max;
        w->snap = w->fs_max ? 0 : w->fs_snap;
        wm_glide(w, w->maximized ? wm_fill_rect(w) : w->snap ? snap_place(w, w->snap) : w->fs_rect);
    }
    wm_touch(w);
}

/* The window that has the whole screen: in full screen, with no other over it. */
static window_t *wm_full_window(void) {
    window_t *top = NULL;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || w->minimized || !wm_on_current_desktop(w)) continue;
        if (w->anim_kind == WM_ANIM_MINIMIZE || w->anim_kind == WM_ANIM_CLOSE) continue;
        if (!top || w->z_order >= top->z_order) top = w;
    }
    return top && top->fullscreen ? top : NULL;
}
bool wm_chrome_hidden(void) { return wm_full_window() != NULL; }

void wm_maximize(window_t *w) {
    if (!w) return;
    if (w->fullscreen) { wm_set_fullscreen(w, false); return; }
    if (w->maximized) {
        w->maximized = false;
        w->snap = 0;
        wm_glide(w, w->restore_rect);
        return;
    }
    /* A snapped window keeps its floating rectangle to come back to. */
    if (!w->snap) w->restore_rect = wm_place(w);
    w->maximized = true;
    w->snap = 0;
    wm_glide(w, wm_fill_rect(w));               /* above the Shelf: a window never sits under it */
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

/* The app's window: the last used one of this Flow, else of any. */
window_t *wm_find_prog(app_id_t app, u32 prog) {
    window_t *best = NULL; u32 most = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || w->app != app || w->prog != prog || w->anim_kind == WM_ANIM_CLOSE) continue;
        u32 v = w->z_order + 1 + (wm_on_current_desktop(w) ? 1u << 30 : 0);
        if (v > most) { most = v; best = w; }
    }
    return best;
}
window_t *wm_find_app(app_id_t app) { return wm_find_prog(app, 0); }

/* Brings w into the Flow in front, where one can see it. */
void wm_bring_here(window_t *w) {
    if (!w || wm_on_current_desktop(w)) return;
    char msg[96]; ksprintf(msg, "It was in %s and is here now.", wm_desktop_name(w->desktop));
    wm_desktop_move_window(w, g_current_desktop);
    if (w->fullscreen || w->maximized || w->snap) wm_refit(w);
    else {
        rect_t r = wm_place(w), to = rect_of(fit_inside(fit_of(r), fit_of(wm_in_view(shell_free()))));
        wm_shift(w, to.x - r.x, to.y - r.y);
    }
    if (w->app == APP_LINUX) notify_push(shell_win_name(w), msg, g_theme->ac); else notify_push_ex(w->app, shell_win_name(w), msg, NULL, NULL, NULL);
}
/* The window an app opens with: the one it has in this Flow; an app that has only
 * one window comes over from wherever it is. NULL: a new one is due. */
window_t *wm_app_here(app_id_t app) {
    window_t *w = wm_find_app(app);
    if (w && !wm_on_current_desktop(w)) { if (wm_app_multi(app)) return NULL; wm_bring_here(w); }
    return w;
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

/* Where w goes in that zone, in the world. A zone smaller than the app's minimum
 * grows to the minimum, staying on screen. */
static rect_t snap_place(const window_t *w, int mode) {
    rect_t room = shell_free();
    snap_rect_t z = snap_zone(mode, room.w, room.h);
    i32 mnw, mnh, mxw, mxh; win_limits(w, &mnw, &mnh, &mxw, &mxh);
    if (z.w < mnw) { if (z.x + mnw > room.w) z.x = room.w - mnw; z.w = mnw; }
    if (z.h < mnh) { if (z.y + mnh > room.h) z.y = room.h - mnh; z.h = mnh; }
    return wm_in_its_view(w, rect_make(room.x + z.x, room.y + z.y, z.w, z.h));
}

/* Snap a window to a zone (gui/snapmath.h): halves, quarters, top/bottom
 * halves; SNAP_FULL fills; SNAP_NONE floats it again at its old size. The
 * floating rectangle stays in restore_rect while it is snapped, so dragging it
 * away, Super+arrows and the session all get the old size back. */
void wm_snap_window(window_t *w, int mode, bool animate) {
    if (!w || w->fullscreen) return;
    if (mode == SNAP_FULL) { if (!w->maximized) wm_maximize(w); return; }
    if (!w->snap && !w->maximized) w->restore_rect = wm_place(w);       /* remember the floating size once */
    w->maximized = false;
    rect_t t;
    if (mode == SNAP_NONE) {
        rect_t room = shell_free();
        t = w->restore_rect;
        if (t.w < MIN_WIN_W || t.h < MIN_WIN_H) app_default_size(w->app, room.w, (i32)SCREEN_H, &t.w, &t.h);
        if (!canvas_on()) t = rect_of(fit_inside(fit_of(t), fit_of(room)));
    } else t = snap_place(w, mode);
    w->snap = (u8)mode;
    wm_glide(w, t);
    if (!animate) { w->rect = t; if (w->anim_kind == WM_ANIM_NONE) w->animating = false; }
}

void wm_snap_focused(int mode) {
    window_t *w = wm_focused();
    if (!w) return;
    if (mode != SNAP_FULL) shell_sound(2 /* UI_SND_SNAP */);
    wm_snap_window(w, mode, true);
    if (mode != SNAP_FULL && !canvas_on()) snap_assist_offer(w);
}

/* Super+arrows step between zones the Windows way (snap_key). */
void wm_snap_key(int dir) {
    window_t *w = wm_focused();
    if (!w || w->fullscreen) return;
    int cur = w->maximized ? SNAP_FULL : w->snap;
    int next = snap_key(cur, dir);
    if (next == SNAPM_MINIMIZE) { wm_minimize(w); return; }
    if (next == cur) return;
    if (cur == SNAP_FULL && next == SNAP_NONE) { wm_maximize(w); return; }         /* out of a fill */
    wm_snap_focused(next);
}

/* Center: back to a floating window in the middle of the usable area. */
void wm_center(window_t *w) {
    if (!w || w->fullscreen) return;
    rect_t r = w->maximized || w->snap ? w->restore_rect : wm_place(w);
    rect_t room = shell_free();
    i32 sw = room.w, uh = room.h;
    if (r.w < MIN_WIN_W || r.h < MIN_WIN_H || r.w > sw - 80 || r.h > uh - 60)
        app_default_size(w->app, sw, (i32)SCREEN_H, &r.w, &r.h);
    if (r.w > sw - 16) r.w = sw - 16;
    if (r.h > uh - 16) r.h = uh - 16;
    r.x = room.x + (sw - r.w) / 2; r.y = room.y + (uh - r.h) / 2;
    canvas_unzoom();
    r = wm_in_view(r);
    w->maximized = false;
    w->snap = 0;
    w->restore_rect = r;
    wm_glide(w, r);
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
    rect_t room = shell_free();
    i32 sw = room.w, uh = room.h;
    i32 ch = (uh - g * (rows + 1)) / rows;
    for (i32 k = 0; k < n; k++) {
        i32 row = k / cols, col = k % cols;
        i32 in_row = (row == rows - 1) ? n - row * cols : cols;      /* the last row shares the full width */
        i32 cw = (sw - g * (in_row + 1)) / in_row;
        window_t *w = list[k];
        if (!w->maximized && !w->snap) w->restore_rect = wm_place(w);
        w->maximized = false;
        w->snap = 0;
        wm_glide(w, wm_in_view(rect_make(room.x + g + col * (cw + g), room.y + g + row * (ch + g), cw, ch)));
    }
}

/* A filled, snapped or full-screen window has its place again, at once. */
static void wm_refit(window_t *w) {
    rect_t t;
    if (w->fullscreen) t = wm_full_rect(w);
    else if (w->maximized) t = wm_fill_rect(w);
    else if (w->snap) t = snap_place(w, w->snap);
    else return;
    w->rect = w->target_rect = t;
    if (w->anim_kind == WM_ANIM_NONE) w->animating = false;
}

void wm_bring_home(void) {
    rect_t room = shell_free();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active) continue;
        rect_t *all[4] = { &w->rect, &w->target_rect, &w->restore_rect, &w->fs_rect };
        for (int k = 0; k < 4; k++) *all[k] = rect_of(fit_reachable(fit_of(*all[k]), fit_of(room), TITLEBAR_H, 120));
        wm_refit(w);
    }
    gui_damage_full();
}

/* The screen has another size (Settings, Display): what filled it fills it again,
 * and what floated in sight is all in sight. */
bool wm_screen_changed(void) {
    static u32 s_w, s_h; static rect_t s_room; static bool s_canvas;
    if (s_w == SCREEN_W && s_h == SCREEN_H) { s_room = shell_free(); s_canvas = canvas_on(); return false; }
    bool first = !s_w;
    rect_t was = s_room;
    i32 ow = (i32)s_w, oh = (i32)s_h;
    s_w = SCREEN_W; s_h = SCREEN_H; s_room = shell_free();
    if (first || s_canvas != canvas_on()) return false;
    canvas_screen_changed();
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active) continue;
        if (!w->animating) w->target_rect = w->rect;
        i32 ox, oy; canvas_corner(w->pinned ? g_current_desktop : w->desktop, &ox, &oy);     /* the corner of its Flow's view stays where it is in the world */
        rect_t view = rect_make(ox, oy, ow, oh), old = rect_make(was.x + ox, was.y + oy, was.w, was.h), now = rect_make(s_room.x + ox, s_room.y + oy, s_room.w, s_room.h);
        rect_t *all[4] = { &w->rect, &w->target_rect, &w->restore_rect, &w->fs_rect };
        for (int k = 0; k < 4; k++) {
            rect_t *r = all[k];
            if (canvas_on() && (r->x >= view.x + view.w || r->x + r->w <= view.x || r->y >= view.y + view.h || r->y + r->h <= view.y)) continue;   /* somewhere else on the canvas */
            *r = rect_of(fit_moved(fit_of(*r), fit_of(old), fit_of(now)));
        }
        if (w->anim_kind == WM_ANIM_NONE) { w->animating = w->glide.on = w->glide_hand = false; w->rect = w->target_rect; }
        wm_refit(w);
        wm_touch(w);
    }
    gui_damage_full();
    return true;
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
    static u64 s_glide_us;
    u64 us = perf_now_us(), glide_dt = us - s_glide_us;
    s_glide_us = us;
    if (glide_dt > FLIGHT_DT_MAX_US) glide_dt = FLIGHT_DT_MAX_US;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || !w->animating) { w->glide.on = w->glide_hand = false; continue; }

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
            if (canvas_on()) w->rect = w->target_rect;         /* wm_view() makes the picture smaller instead */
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

        if (canvas_on()) {                       /* a spring for each edge; only the window's box is composed */
            rect_t r = w->rect, t = w->target_rect;
            i32 e[4] = { r.x, r.y, r.x + r.w, r.y + r.h }, to[4] = { t.x, t.y, t.x + t.w, t.y + t.h };
            bool more = !motion_reduced() && glide_step(&w->glide, e, to, w->glide_hand ? GLIDE_DRAG : GLIDE_SNAP, (u32)glide_dt);
            rect_t n = more ? rect_make(e[0], e[1], e[2] - e[0], e[3] - e[1]) : t;
            if (n.x != r.x || n.y != r.y || n.w != r.w || n.h != r.h) {
                wm_damage_window(w); w->rect = n; wm_damage_window(w);
                s_glided = true;
            }
            if (!more) w->animating = w->glide_hand = false;
            continue;
        }

        i32 dx = w->target_rect.x - w->rect.x;
        i32 dy = w->target_rect.y - w->rect.y;
        i32 dw = w->target_rect.w - w->rect.w;
        i32 dh = w->target_rect.h - w->rect.h;

        if (dx != 0 || dy != 0 || dw != 0 || dh != 0) {
            w->rect.x += fit_glide(dx, (i32)gk);
            w->rect.y += fit_glide(dy, (i32)gk);
            w->rect.w += fit_glide(dw, (i32)gk);
            w->rect.h += fit_glide(dh, (i32)gk);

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
static rect_t wm_snap_rect(const window_t *w) {                 /* on the screen */
    rect_t a = canvas_rect(w->rect);
    fit_t r = { wm_snap_x(a.x, a.w, (i32)SCREEN_W), a.y + TITLEBAR_H + 4, WM_SNAP_WIDTH, WM_SNAP_HEIGHT };
    return rect_of(fit_inside(r, fit_of(shell_free())));
}
static i32 s_scr_x, s_scr_y;               /* the pointer on the screen (menus open there) */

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
        ui_row(row, GLYPH[i], LABEL[i], rect_contains(row, s_scr_x, s_scr_y), false, g_theme->pop);
    }
    gfx_hline(r.x + 12, r.y + WM_SNAP_PAD + 4 * WM_SNAP_ROW + WM_SNAP_SEP / 2, r.w - 24, tk_hair(g_theme->pop));
}

/* Only these small corner tiles need preserving around legacy apps, whose
 * rectangle fills do not all honour the client clip. Reused sequentially for
 * each window: no full-window buffer, heap allocation, or per-frame blur. */
#define CORNER_MAX 28                                  /* the most radius.window can be */
static u32 chrome_corners[4][CORNER_MAX * CORNER_MAX];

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
        if (hot) gfx_rect_rounded(bx, by, TK_CAP_W, TK_CAP_H, TK_R(7), close ? p->close : p->caps_hover);
        ui_glyph(GLYPH[i], bx + (TK_CAP_W - 14) / 2, by + (TK_CAP_H - 14) / 2, 14,
                 hot ? (close ? CD_WHITE : p->glyph_hover) : p->glyph);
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
    if (w->app == APP_SCRIPT || w->app == APP_NONE || w->app == APP_LINUX) return;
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

/* -- Content scale (gui/cscale.h) ------------------------------------------
 * A scaled window lays its content out at the logical size and the picture is
 * stretched to the window. While an app draws or takes input, w->rect is the
 * logical rectangle (same corner), and the pointer is mapped into it. */
u32 wm_content_scale(const window_t *w) {
    return w->fullscreen ? CSCALE_ONE : cscale_get(w->cscale);
}
/* Every pixel of the content is drawn for the pixel it covers: nothing is stretched. */
bool wm_content_direct(const window_t *w) {
    return wm_content_scale(w) == CSCALE_ONE || (w->app == APP_LINUX ? wl_win_direct(w) : true);
}
typedef struct { bool on; rect_t real, logical; i32 x, y; struct cs_view *prev; } cs_save_t;
/* While an app of a scaled window draws or takes input, wm_pointer answers in
 * its content's positions too, so hover states land under the pointer. */
static struct cs_view { i32 ox, oy; u32 s; } s_cs_view, *s_cs_cur;
static void cs_enter(window_t *w, mouse_t *m, cs_save_t *sv) {
    u32 s = wm_content_scale(w);
    sv->on = s != CSCALE_ONE;
    if (!sv->on) return;
    sv->real = w->rect;
    if (m) {
        sv->x = m->x; sv->y = m->y;
        m->x = cscale_to_content(w->rect.x, m->x, s);
        m->y = cscale_to_content(w->rect.y + TITLEBAR_H, m->y, s);
    }
    sv->prev = s_cs_cur;
    s_cs_view = (struct cs_view){ w->rect.x, w->rect.y + TITLEBAR_H, s };
    s_cs_cur = &s_cs_view;
    w->rect.w = cscale_logical(w->rect.w, s);
    w->rect.h = TITLEBAR_H + cscale_logical(w->rect.h - TITLEBAR_H, s);
    sv->logical = w->rect;
}
static void cs_leave(window_t *w, mouse_t *m, cs_save_t *sv) {
    if (!sv->on) return;
    s_cs_cur = sv->prev;
    if (m) { m->x = sv->x; m->y = sv->y; }
    if (w->rect.x == sv->logical.x && w->rect.y == sv->logical.y &&
        w->rect.w == sv->logical.w && w->rect.h == sv->logical.h) w->rect = sv->real;   /* unless the app moved it */
}

/* The app's content, into the client area. */
static void app_paint(window_t *w) {
    APP_GUARD_BEGIN(w, false)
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
    case APP_LINUX:    app_linux_draw(w);    break;
    default: break;
    }
    APP_GUARD_END()
}
/* In full screen: just the app. What it does not cover is black for a game, a film
 * or a Linux program, and the window's own colour for the rest. */
static void full_paint(window_t *w) {
    rect_t r = w->rect;
    bool black = w->app == APP_DOOM || w->app == APP_BROWSER || w->app == APP_LINUX || w->app == APP_PHOTOS;
    gfx_rect(r.x, r.y, r.w, r.h, black ? COL_BLACK : theme_window_chrome()->body);
    gfx_set_clip_base(r.x, r.y, r.w, r.h);
    if (hang_is_hung(w)) hang_draw(w, r.x, r.y, r.w, r.h); else app_paint(w);
    gfx_clear_clip_base();
}

/* -- Draw one window (direct-to-screen, no intermediate buffer) ------------- */
static void window_paint(window_t *w, bool transition);
static int wm_stack(int order[MAX_WINDOWS]);

/* A Linux program says where its picture changed: then only that is drawn again,
 * and the bar (its buttons follow the pointer). How many boxes of the window; 0:
 * all of it. */
#define PART_MAX 2
static u32 window_part(window_t *w, const wcache_query_t *q, damage_rect_t box[PART_MAX]) {
    if (w->app != APP_LINUX) return 0;
    rect_t r; i32 vw = 0, vh = 0, fw = 0, fh = 0;
    bool known = wl_win_news(w, &r, &vw, &vh), hung = hang_is_hung(w), was = w->part.on;
    const wcache_state_t *c = &w->wcache;
    u32 cs = wm_content_scale(w);
    bool same = was && known && c->valid && c->w == q->w && c->h == q->h && c->focused == q->focused && c->theme_id == q->theme_id && c->font_id == q->font_id &&
                !hung && !w->part.hung && w->hover_edge == RESIZE_NONE && w->part.edge == RESIZE_NONE && w->part.cscale == cs && w->part.vw == vw && w->part.vh == vh &&
                canvas_on() && !g_inspect_on && q->h > TITLEBAR_H && surface_front(w->surface, &fw, &fh, NULL) && fw == q->w && fh == q->h;
    w->part.on = known; w->part.hung = hung; w->part.edge = w->hover_edge; w->part.cscale = cs; w->part.vw = vw; w->part.vh = vh;
    if (!same) return 0;
    box[0] = (damage_rect_t){ 0, 0, q->w, TITLEBAR_H };
    i32 x0 = r.x < 1 ? 1 : r.x, y0 = r.y < TITLEBAR_H ? TITLEBAR_H : r.y, x1 = r.x + r.w > q->w - 1 ? q->w - 1 : r.x + r.w, y1 = r.y + r.h > q->h - 1 ? q->h - 1 : r.y + r.h;
    if (!r.w || x0 >= x1 || y0 >= y1) return 1;
    box[1] = (damage_rect_t){ x0, y0, x1 - x0, y1 - y0 };
    return 2;
}

/* Bring w's surface up to date: draw the whole window into the back buffer and
 * commit. Only the pixels that came out different are damaged, so a window that
 * was asked to redraw for nothing costs no screen update. False when there is no
 * memory for a surface; the window is then drawn straight to the screen. */
typedef struct { u32 *px; u32 st, n; const u32 *key; i32 solid; u8 ga; } glasskey_t;     /* from row solid on nothing shows through */
static void key_rows(void *p, i32 y0, i32 y1) {
    const glasskey_t *k = p;
    for (i32 y = y0; y < y1; y++) frost_key(k->px + (size_t)(u32)y * k->st, k->n, k->key, y >= k->solid ? 255 : k->ga);
}
static bool window_render(window_t *w) {
    wcache_query_t q;
    wm_surface_query(w, &q);
    i32 x = w->rect.x, y = w->rect.y;
    u32 st = 0, *px = NULL;
    if (!w->surface) w->surface = surface_create(q.w, q.h, SURFACE_XRGB8888);
    damage_rect_t box[PART_MAX], d;
    u32 part = window_part(w, &q, box);
    if (surface_resize(w->surface, q.w, q.h)) px = surface_map(w->surface, part != 0, &st);
    if (!px) { w->wcache.valid = false; w->part.on = false; return false; }
    u8 ga = glass_alpha();
    u32 key[FROST_KEYS]; glass_keys(key);
    bool bar_only = shows_pictures(w);
    for (u32 b = 0; b < (part ? part : 1); b++) {
        damage_rect_t in = part ? box[b] : (damage_rect_t){ 0, 0, q.w, q.h };
        par_crew((u32)in.w * (u32)in.h);
        u32 *to = px + (size_t)(u32)in.y * st + (u32)in.x;
        gfx_buffer_t t = { to, (u32)in.w, (u32)in.h, st * 4u, x + in.x, y + in.y };     /* nothing reaches beyond it */
        gfx_ctx_t saved;
        gfx_target_begin(&t, &saved);
        window_paint(w, false);
        gfx_target_end(&saved);
        glasskey_t k = { to, st, (u32)in.w, key, bar_only ? TITLEBAR_H - in.y : in.h, ga };
        if (ga < 255) par_rows(0, in.h, in.w, key_rows, &k);
    }
    w->glass = ga < 255;
    if (part ? surface_commit_in(w->surface, box, part, &d) : surface_commit(w->surface, NULL, 0, &d)) {
        mip_damage(&w->mips, d.x, d.y, d.w, d.h);
        rect_t on = canvas_rect(rect_make(x + d.x, y + d.y, d.w, d.h));
        i32 m = canvas_camera()->zoom == CAMERA_ONE ? 0 : 3;     /* filtering spreads a change a little */
        gui_damage(on.x - m, on.y - m, on.w + 2 * m, on.h + 2 * m);
    }
    wcache_captured(&w->wcache, &q);
    return true;
}

/* The picture to show for w at its present size, drawn now if there is none. */
static const u32 *window_picture(window_t *w, u32 *stride) {
    i32 fw = 0, fh = 0;
    const u32 *px = surface_front(w->surface, &fw, &fh, stride);
    if (px && fw == w->rect.w && fh == w->rect.h) return px;
    if (!window_render(w)) return NULL;
    return surface_front(w->surface, NULL, NULL, stride);
}

/* Overview: w's picture copied into dst (w->rect.w x w->rect.h ARGB, alpha 0
 * outside the rounded corners). */
bool wm_window_pixels(window_t *w, u32 *dst) {
    if (!w || !dst || !w->active || w->minimized) return false;
    if (w->animating && w->anim_kind != WM_ANIM_NONE) return false;
    u32 st = 0;
    const u32 *px = window_picture(w, &st);
    if (!px) return false;
    i32 ww = w->rect.w, hh = w->rect.h;
    for (i32 r = 0; r < hh; r++) {
        i32 x0, x1;
        if (!rr_row_span(0, 0, ww, hh, CDL_R_WINDOW, r, &x0, &x1)) x0 = x1 = 0;
        const u32 *from = px + (u32)r * st;
        u32 *row = dst + (u32)r * (u32)ww;
        kmemcpy(row, from, (size_t)ww * 4u);
        if (w->glass) {                        /* a thumbnail has no wallpaper behind it: its own tint */
            u32 flat[64];
            for (int i = 0; i < 64; i++) flat[i] = g_theme->surface;
            for (i32 i = 0; i < ww; i += 64) frost_under(row + i, flat, (u32)(ww - i < 64 ? ww - i : 64));
        }
        for (i32 i = 0; i < ww; i++) row[i] = i >= x0 && i < x1 ? (row[i] | 0xFF000000u) : 0;
    }
    return true;
}

/* -- Composing: who covers whom -------------------------------------------------
 * Top first, each window takes away from the frame what it hides for certain, so
 * what lies below (windows, their shadows, the backdrop) is painted only where it
 * shows. Windows paint bottom to top afterwards. */
static struct {
    int cnt, order[MAX_WINDOWS];
    camera_t view[MAX_WINDOWS];
    rect_t at[MAX_WINDOWS];                    /* on the screen */
    blit_region_t vis[MAX_WINDOWS], backdrop;
    u32 drawn;
} s_plan;

static i32 scaled(const camera_t *c, i32 v) { return (i32)(((i64)v * c->zoom + 32768) >> 16); }

void wm_plan_frame(void) {
    rect_t fb = rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    (void)gfx_frame_box(&fb);
    region_set(&s_plan.backdrop, (blit_box_t){ fb.x, fb.y, fb.x + fb.w, fb.y + fb.h });
    s_plan.cnt = wm_stack(s_plan.order);
    s_plan.drawn = 0;
    for (int i = s_plan.cnt - 1; i >= 0; i--) {
        const window_t *w = &windows[s_plan.order[i]];
        const camera_t *c = &s_plan.view[i];
        s_plan.view[i] = wm_view(w);
        camera_box_t on = camera_box(c, w->rect.x, w->rect.y, w->rect.w, w->rect.h);
        rect_t a = s_plan.at[i] = canvas_on() ? rect_make(on.x0, on.y0, on.x1 - on.x0, on.y1 - on.y0) : w->rect;
        i32 m = scaled(c, WM_SHADOW_MARGIN) + 1, mb = m + scaled(c, 24), r = scaled(c, CDL_R_WINDOW) + 1;
        region_clip(&s_plan.vis[i], &s_plan.backdrop, (blit_box_t){ a.x - m, a.y - m, a.x + a.w + m, a.y + a.h + mb });
        if (s_plan.vis[i].n) s_plan.drawn++;
        if (wm_in_transition(w) || w->opacity < 255) continue;
        if (w->fullscreen) { region_subtract(&s_plan.backdrop, (blit_box_t){ a.x, a.y, a.x + a.w, a.y + a.h }); continue; }
        region_subtract(&s_plan.backdrop, (blit_box_t){ a.x, a.y + r, a.x + a.w, a.y + a.h - r });
        region_subtract(&s_plan.backdrop, (blit_box_t){ a.x + r, a.y, a.x + a.w - r, a.y + a.h });
    }
}
const blit_region_t *wm_plan_backdrop(void) { return &s_plan.backdrop; }
u32 wm_plan_drawn(void) { return s_plan.drawn; }

/* Can any of r, below the windows, be seen? The plan does not say: after a partial frame it holds only that box. */
bool wm_backdrop_seen(rect_t r) {
    blit_region_t left;
    int order[MAX_WINDOWS];
    region_set(&left, (blit_box_t){ r.x, r.y, r.x + r.w, r.y + r.h });
    for (int i = wm_stack(order) - 1; i >= 0 && left.n; i--) {
        const window_t *w = &windows[order[i]];
        if (wm_in_transition(w) || w->opacity < 255) continue;
        camera_t c = wm_view(w);
        camera_box_t on = camera_box(&c, w->rect.x, w->rect.y, w->rect.w, w->rect.h);
        rect_t a = canvas_on() ? rect_make(on.x0, on.y0, on.x1 - on.x0, on.y1 - on.y0) : w->rect;
        i32 k = w->fullscreen ? 0 : scaled(&c, CDL_R_WINDOW) + 1;
        region_subtract(&left, (blit_box_t){ a.x, a.y + k, a.x + a.w, a.y + a.h - k });
        region_subtract(&left, (blit_box_t){ a.x + k, a.y, a.x + a.w - k, a.y + a.h });
    }
    return left.n > 0;
}

/* The tokens shadow.size and shadow.opacity. */
static i32 shadow_reach(i32 px) { return px * theme_num(LK_SHADOW_SIZE) / 1000; }
static u32 shadow_dark(u32 a) { a = a * (u32)theme_num(LK_SHADOW_OP) / 1000u; return a > 255 ? 255 : a; }

/* The two shadows of the spatial look, --sh2 and --sh3 in one tile each. */
static const shadow9_t *shadow_tile(bool focused) {
    static shadow9_t tile[2]; static bool made[2]; static i32 for_r[2], for_reach[2];
    shadow9_t *t = &tile[focused];
    i32 r = CDL_R_WINDOW, reach = shadow_reach(focused ? 40 : 20);
    if (reach < 1) return NULL;
    if (!made[focused] || for_r[focused] != r || for_reach[focused] != reach) {
        u16 *scratch = (u16 *)kmalloc(shadow9_scratch(r, reach));
        made[focused] = scratch && shadow9_make(t, r, reach, scratch);
        if (scratch) kfree(scratch);
        for_r[focused] = r; for_reach[focused] = reach;
    }
    return made[focused] ? t : NULL;
}

static void draw_shadow(const window_t *w, const camera_t *c, rect_t a, bool hollow) {
    bool d = g_theme->is_dark;
    const shadow9_t *rest = canvas_on() ? shadow_tile(false) : NULL, *high = canvas_on() ? shadow_tile(true) : NULL;
    if (rest && high) {                        /* one turns into the other as the focus ring fades */
        u32 z = c->zoom, op = w->opacity; i32 r = scaled(c, CDL_R_WINDOW);
        gfx_shadow9(a.x, a.y, a.w, a.h, r, rest, z, (u8)(shadow_dark(d ? 110u : 44u) * (255u - w->ring) * op / 65025u), scaled(c, d ? 6 : 4), hollow);
        gfx_shadow9(a.x, a.y, a.w, a.h, r, high, z, (u8)(shadow_dark(d ? 165u : 78u) * w->ring * op / 65025u), scaled(c, d ? 18 : 14), hollow);
        return;
    }
    i32 blur = scaled(c, shadow_reach(w->focused ? 40 : 20)), dy = scaled(c, w->focused ? (d ? 20 : 16) : (d ? 6 : 4));
    u8 alpha = (u8)shadow_dark(w->focused ? (d ? 128 : 56) : (d ? 82 : 31));
    if (blur < 3) return;                      /* too small to see */
    if (hollow) gfx_shadow_soft_hollow(a.x, a.y, a.w, a.h, scaled(c, CDL_R_WINDOW), blur, alpha, dy);
    else        gfx_shadow_soft_ex(a.x, a.y, a.w, a.h, scaled(c, CDL_R_WINDOW), blur, alpha, dy);
}

static bool wm_has_picture(const window_t *w);
/* w's picture at its place, at the camera's zoom. */
static void draw_picture(window_t *w, const camera_t *c, rect_t a, const u32 *px, u32 stride) {
    i32 sw = w->rect.w, sh = w->rect.h;
    if (c->zoom == CAMERA_ONE && !canvas_on()) { gfx_blit_surface(a.x, a.y, px, sw, sh, stride, CDL_R_WINDOW); return; }
    u32 level = camera_mip_level(c->zoom), full = stride;
    const u32 *lp = mip_level(&w->mips, px, sw, sh, stride, level, &sw, &sh, &stride);
    if (!lp) { level = 0; lp = px; sw = w->rect.w; sh = w->rect.h; stride = full; }   /* no memory */
    gfx_blit_window(a.x, a.y, a.w, a.h, lp, sw, sh, stride, camera_u(c, w->rect.x, a.x, level),
                    camera_v(c, w->rect.y, a.y, level), camera_sample_step(c, level), scaled(c, CDL_R_WINDOW),
                    !canvas_moving() && !wm_in_transition(w) && c->zoom < CAMERA_ONE, w->glass ? gfx_frost() : NULL, w->opacity);
}

/* The spatial look's edge: a quiet line, a light one inside it on glass, and
 * the accent as far as the window has the focus. */
static void draw_edge(const window_t *w, const camera_t *c, rect_t a) {
    const wm_chrome_palette_t *chrome = theme_window_chrome();
    i32 r = scaled(c, CDL_R_WINDOW); u32 op = w->opacity;
    gfx_ring_blend(a.x, a.y, a.w, a.h, r, chrome->border, (u8)(200u * op / 255u));
    if (w->glass && c->zoom >= CAMERA_ONE / 2)
        gfx_ring_blend(a.x + 1, a.y + 1, a.w - 2, a.h - 2, r - 1, COL_WHITE, (u8)(theme_glass().rim * op / 255u));
    gfx_ring_blend(a.x, a.y, a.w, a.h, r, g_theme->ac, (u8)(w->ring * op * 3u / 1020u));
}

static void draw_window(int at) {
    window_t *w = &windows[s_plan.order[at]];
    const blit_region_t *vis = &s_plan.vis[at];
    if (!vis->n) return;                       /* off the screen, covered, or outside this pass */
    rect_t a = s_plan.at[at], world = w->rect;
    const camera_t *c = &s_plan.view[at];

    /* While a transition (open/close/minimise/restore) is running, draw only
     * the window chrome so app content is never laid out at odd interim sizes.
     * anim_kind==NONE (idle, or snapping) still gets full content as before.
     * On the canvas the finished picture is scaled instead (wm_view). */
    bool transition = !wm_has_picture(w) && wm_in_transition(w);

    /* Fullscreen: just the app on black. No chrome, shadow, or cache. */
    if (w->fullscreen && !transition && !wm_in_transition(w)) {
        w->rect = a;                           /* straight to the screen: at its place there */
        full_paint(w);
        w->rect = world;
        return;
    }

    /* Depth: a resting window casts --sh2, the focused one --sh3. Settled
     * windows use the hollow variant: the opaque body drawn next hides
     * everything under it, so blending there is wasted work. Transitions keep
     * the full shadow (their body is faded over the backdrop). A maximized
     * window has nothing to cast a shadow on, except beside it on the canvas. */
    bool shadow = !w->maximized || transition || canvas_on();
    u32 st = 0;
    const u32 *px = transition ? NULL : window_picture(w, &st);
    if (px) {
        i32 r = scaled(c, CDL_R_WINDOW) + 1;
        for (u32 i = 0; i < vis->n; i++) {
            blit_box_t b = vis->box[i];
            gfx_set_clip_base(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
            bool inside = b.x0 >= a.x + 2 * canvas_on() && b.x1 <= a.x + a.w - 2 * canvas_on() && b.y0 >= a.y + r && b.y1 <= a.y + a.h - r;
            if (shadow && !inside) draw_shadow(w, c, a, w->opacity == 255);
            draw_picture(w, c, a, px, st);
            if (canvas_on() && !inside) draw_edge(w, c, a);
        }
        gfx_clear_clip_base();
    } else {                                   /* a transition's empty frame, or no memory */
        if (shadow) draw_shadow(w, c, a, w->opacity == 255 && !transition);
        bool frame_only = transition || canvas_on();
        w->rect = a;                           /* the frame is drawn in screen pixels; on the canvas no app runs here */
        wm_corners(a.x, a.y, a.w, a.h, false);
        window_paint(w, frame_only);
        u8 ga = glass_alpha();
        if (ga < 255) { u32 key[FROST_KEYS]; glass_keys(key); gfx_glass_keyed(a.x, a.y, a.w, a.h, key, ga); }
        wm_corners(a.x, a.y, a.w, a.h, true);
        w->rect = world;
        if (canvas_on()) draw_edge(w, c, a);
    }

    /* The arrange menu hangs below the bar and may pass the window's edge, so
     * it is drawn after the corners and never lands in the pixel cache. */
    if (!transition && w->showing_snap_layouts) wm_draw_snap_layouts(w);

    /* Fade: overlay the background colour at (255-opacity) inside the rounded
     * window shape so open/restore read as a fade-in and close/minimise as a
     * fade-out. Opacity is 255 for settled windows, so this is a no-op then. */
    if (w->opacity < 255 && !(px && canvas_on()))            /* there the picture itself fades */
        gfx_rect_rounded_blend(a.x, a.y, a.w, a.h, scaled(c, CDL_R_WINDOW), COL_BG, 255 - w->opacity);
}

/* The window itself, square corners and all, at its own place in the current
 * target: frame, bar and (not during a transition) the app's content. */
static void window_paint(window_t *w, bool transition) {
    if (w->fullscreen && !transition) { full_paint(w); return; }
    i32 wx = w->rect.x, wy = w->rect.y, wd = w->rect.w, ht = w->rect.h;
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
        shell_win_icon(w, wx + WM_BAR_PAD_L, iy, TK_BAR_ICON);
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
    /* Scaled content: the app lays out at its logical size, and what it draws comes
     * out at the window's (gfx_zoom_begin): larger, not stretched. */
    if (hang_is_hung(w)) hang_draw(w, wx + 1, wy + TITLEBAR_H, wd - 2, ht - TITLEBAR_H - 1);   /* not responding */
    else {
        cs_save_t cs;
        cs_enter(w, NULL, &cs);
        if (cs.on) gfx_zoom_begin(wx, wy + TITLEBAR_H, wm_content_scale(w));
        app_paint(w);
        gfx_zoom_end();
        cs_leave(w, NULL, &cs);
    }
    gfx_clear_clip_base();
    }

    /* The focused window's edge carries the Flow accent (drawn by draw_edge on the canvas). */
    if (!canvas_on()) gfx_rect_rounded_outline(wx, wy, wd, ht, CDL_R_WINDOW, w->focused ? chrome->border_focus : chrome->border);
}

/* Where the pointer is, for apps that draw hover states in their content. */
void wm_pointer(i32 *x, i32 *y) {
    *x = s_wm_mouse_x; *y = s_wm_mouse_y;
    if (s_cs_cur) {                            /* inside a scaled window's content */
        *x = cscale_to_content(s_cs_cur->ox, *x, s_cs_cur->s);
        *y = cscale_to_content(s_cs_cur->oy, *y, s_cs_cur->s);
    }
}

/* Snap preview while a window is dragged to an edge (set by wm_handle_mouse,
 * drawn above the windows): accent tint with a 2 px accent edge. */
static struct { bool on; int mode; rect_t at, to; spring_t fade; glide_t glide; u64 us; } s_ghost;
static i32 s_hover_px, s_hover_py;

/* A title-bar press on a filled or snapped window: it comes off at its floating
 * size once the pointer moves 6 px, under the pointer at the same share of the
 * title bar. */
static struct { bool on; i32 px, py; } s_unsnap;
static void wm_unsnap_for_drag(window_t *w) {
    s_unsnap.on = false;
    rect_t r = w->restore_rect;
    if (r.w < MIN_WIN_W || r.h < MIN_WIN_H) app_default_size(w->app, (i32)SCREEN_W, (i32)SCREEN_H, &r.w, &r.h);
    i32 share = w->rect.w > 0 ? (s_unsnap.px - w->rect.x) * 1000 / w->rect.w : 500;
    r.x = s_unsnap.px - r.w * share / 1000;
    if (!canvas_on()) {
        if (r.x < 0) r.x = 0;
        if (r.x + r.w > (i32)SCREEN_W) r.x = (i32)SCREEN_W - r.w;
    }
    r.y = w->rect.y;
    if (canvas_on()) wm_lead(w, r);            /* it shrinks into the hand */
    else { w->rect = w->target_rect = r; if (w->anim_kind == WM_ANIM_NONE) w->animating = false; }
    w->maximized = false;
    w->snap = 0;
    w->drag_ox = s_unsnap.px - r.x;
    w->drag_oy = s_unsnap.py - r.y;
    gui_damage_full();
}

static void wm_draw_ghost(void) {
    if (!s_ghost.on && !s_ghost.fade.pos) return;
    rect_t r = s_ghost.at;
    u32 k = (u32)(s_ghost.fade.pos < 0 ? 0 : s_ghost.fade.pos > SPRING_ONE ? SPRING_ONE : s_ghost.fade.pos);
    gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->ac, (u8)((g_theme->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT) * k >> 16));
    for (i32 i = 0; i < 2; i++) gfx_ring_blend(r.x + i, r.y + i, r.w - 2 * i, r.h - 2 * i, TK_R_POP - i, g_theme->ac, (u8)(255u * k >> 16));
}

/* The drop place for a drag with the pointer there on the screen. It grows out of
 * the window, moves from one place to the next, and fades when there is none. */
static void ghost_aim(const window_t *w, int mode) {
    if (mode == SNAP_NONE) {
        if (s_ghost.on) motion_go(&s_ghost.fade, 0, MOTION_EXIT);
        s_ghost.on = false;
        return;
    }
    rect_t room = shell_free();
    snap_rect_t z = snap_zone(mode, room.w, room.h);
    s_ghost.to = rect_make(room.x + z.x + 6, room.y + z.y + 6, z.w - 12, z.h - 12);
    if (!s_ghost.on) {
        if (!s_ghost.fade.pos) { s_ghost.at = canvas_rect(w->rect); motion_init(&s_ghost.fade, 0, MOTION_STANDARD); s_ghost.glide.on = false; s_ghost.us = perf_now_us(); }
        motion_go(&s_ghost.fade, SPRING_ONE, MOTION_STANDARD);
        shell_sound(2 /* UI_SND_SNAP */);
    }
    s_ghost.on = true; s_ghost.mode = mode;
}
static void ghost_damage(void) { rect_t r = s_ghost.at; gui_damage(r.x - 2, r.y - 2, r.w + 4, r.h + 4); }
bool wm_ghost_tick(void) {
    bool fades = !spring_settled(&s_ghost.fade), moves = s_ghost.on && (s_ghost.at.x != s_ghost.to.x || s_ghost.at.y != s_ghost.to.y || s_ghost.at.w != s_ghost.to.w || s_ghost.at.h != s_ghost.to.h);
    u64 us = perf_now_us(), dt = us - s_ghost.us;
    if (!fades && !moves) return false;
    if (dt < 4000) return false;                             /* the loop turns faster than anything can be seen */
    s_ghost.us = us;
    ghost_damage();
    if (fades) {
        spring_step(&s_ghost.fade, motion_scale((u32)(dt / 1000)));
        if (motion_reduced() || spring_settled(&s_ghost.fade)) s_ghost.fade.pos = s_ghost.fade.target;
    }
    if (moves) {
        rect_t a = s_ghost.at, t = s_ghost.to;
        i32 e[4] = { a.x, a.y, a.x + a.w, a.y + a.h }, to[4] = { t.x, t.y, t.x + t.w, t.y + t.h };
        bool more = !motion_reduced() && glide_step(&s_ghost.glide, e, to, GLIDE_SNAP, dt > FLIGHT_DT_MAX_US ? FLIGHT_DT_MAX_US : (u32)dt);
        s_ghost.at = more ? rect_make(e[0], e[1], e[2] - e[0], e[3] - e[1]) : t;
    }
    ghost_damage();
    return true;
}

/* The windows on show, bottom to top: those of this desktop and the sticky
 * ones (desktop == 0xFF). */
static int wm_stack(int order[MAX_WINDOWS]) {
    int cnt = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active || windows[i].minimized) continue;
        if (!wm_shown(&windows[i])) continue;
        order[cnt++] = i;
    }
    for (int a = 0; a < cnt-1; a++)
        for (int b = a+1; b < cnt; b++)
            if (windows[order[a]].z_order > windows[order[b]].z_order) {
                int tmp = order[a]; order[a] = order[b]; order[b] = tmp;
            }
    return cnt;
}

/* The pointer or a button did something: what is under the pointer may look
 * different, and so may the window it just left. With act (a button, the wheel,
 * a key) the focused window too. */
static void hover_update(const int *order, int cnt, bool moved, bool act) {
    const window_t *was = s_wm_hover_top;
    s_wm_hover_top = NULL;
    for (int i = cnt - 1; i >= 0; i--) {
        const window_t *w = &windows[order[i]];
        if (s_wm_mouse_x >= w->rect.x - 16 && s_wm_mouse_x < w->rect.x + w->rect.w + 16 &&
            s_wm_mouse_y >= w->rect.y - 16 && s_wm_mouse_y < w->rect.y + w->rect.h + 16) {
            s_wm_hover_top = w; break;
        }
    }
    for (int i = 0; i < cnt; i++) {
        window_t *w = &windows[order[i]];
        bool hover = w == was || w == s_wm_hover_top;
        if ((hover && (moved || was != s_wm_hover_top)) || (act && w->focused)) w->touch++;
    }
}
void wm_touch_input(bool act) {
    int order[MAX_WINDOWS], cnt = wm_stack(order);
    hover_update(order, cnt, true, act);
}

/* A picture that has a surface: not mid-transition, not full screen (that is
 * drawn straight to the screen). */
static bool wm_has_picture(const window_t *w) {
    return wm_in_transition(w) ? canvas_on() : !w->fullscreen;
}

/* Would a frame now show something new in a window? Apps that move on their own
 * ask for their frames themselves. */
bool wm_surfaces_due(void) {
    int order[MAX_WINDOWS], cnt = wm_stack(order);
    for (int i = 0; i < cnt; i++) {
        window_t *w = &windows[order[i]];
        if (!wm_has_picture(w)) continue;
        wcache_query_t q;
        wm_surface_query(w, &q);
        q.live = false;
        if (wcache_decide(&w->wcache, &q) != WC_KEEP) return true;
    }
    return false;
}

/* Let the apps draw, before the frame is composed: the windows whose picture is
 * wrong, then, top first, those that may have changed, until budget_us is spent.
 * The rest keep their last picture and come first-come in a later frame, but none
 * waits longer than a second. live: also the apps that move on their own. */
#define WM_RENDER_LATE_MS 1000u
void wm_render_surfaces(u32 budget_us, bool live) {
    int order[MAX_WINDOWS], cnt = wm_stack(order);
    for (int i = 0; i < MAX_WINDOWS; i++) {            /* tucked away: its picture only takes memory */
        window_t *w = &windows[i];
        if (w->surface && w->active && w->minimized && !w->animating) {
            surface_destroy(w->surface); w->surface = 0; w->wcache.valid = false;
            mip_free(&w->mips);
        }
    }
    hover_update(order, cnt, false, false);            /* a window may have opened under a still pointer */
    u64 t0 = perf_now_us();
    for (int i = cnt - 1; i >= 0; i--) {
        window_t *w = &windows[order[i]];
        if (!wm_has_picture(w)) continue;
        wcache_query_t q;
        wm_surface_query(w, &q);
        if (!live && !w->focused) q.live = false;
        wcache_action_t a = wcache_decide(&w->wcache, &q);
        if (a == WC_KEEP) continue;
        if (a == WC_WANT && perf_now_us() - t0 >= budget_us &&
            (u32)(q.now_ms - w->wcache.captured_ms) < WM_RENDER_LATE_MS) continue;
        window_render(w);
    }
}

void wm_draw_all(void) {
    for (int i = 0; i < s_plan.cnt; i++) draw_window(i);      /* wm_plan_frame() ran before the backdrop */
    wm_draw_ghost();
    snap_assist_draw();
}

/* -- Mouse handling ------------------------------------------------------- */

static void wm_mouse_world(mouse_t *m);
static i32 s_group_x, s_group_y;           /* where the lead window of a group drag was */
void wm_pointer_screen(i32 *x, i32 *y) { *x = s_scr_x; *y = s_scr_y; }

/* -- The window menu (right-click on a title bar) ------------------------- */
enum { WMI_MIN = 1, WMI_MAX, WMI_LEFT, WMI_RIGHT, WMI_CENTER, WMI_PIN, WMI_CLOSE, WMI_FULL, WMI_NEW, WMI_SIZE = 32, WMI_FLOW = 48 };
static const u32 WM_SIZES[] = { 65536u, 81920u, 98304u, 131072u, 196608u };   /* 100 125 150 200 300 % */
static cm_item_t s_size_items[5] = {
    { "100 %", NULL,     UI_GLYPH_NONE, WMI_SIZE + 0, 0, 0, 0 }, { "125 %", NULL, UI_GLYPH_NONE, WMI_SIZE + 1, 0, 0, 0 },
    { "150 %", NULL, UI_GLYPH_NONE, WMI_SIZE + 2, 0, 0, 0 },    { "200 %", NULL, UI_GLYPH_NONE, WMI_SIZE + 3, 0, 0, 0 },
    { "300 %", NULL, UI_GLYPH_NONE, WMI_SIZE + 4, 0, 0, 0 },
};
static void winmenu_pick(void *ctx, u16 id) {
    window_t *w = wm_find_instance((u32)(uintptr_t)ctx);
    if (!w) return;
    switch (id) {
    case WMI_MIN:    wm_minimize(w); break;
    case WMI_MAX:    wm_maximize(w); break;
    case WMI_LEFT:   wm_snap_window(w, SNAP_LEFT, true); break;
    case WMI_RIGHT:  wm_snap_window(w, SNAP_RIGHT, true); break;
    case WMI_CENTER: wm_center(w); break;
    case WMI_FULL:   wm_set_fullscreen(w, true); break;
    case WMI_PIN:    wm_pin(w, !w->pinned); break;
    case WMI_CLOSE:  wm_close(w); break;
    case WMI_NEW:    if (w->app == APP_LINUX) wl_prog_start(w->prog); else shell_launch_new(w->app); break;
    default:
        if (id >= WMI_FLOW && id < WMI_FLOW + FLOW_MAX && id - WMI_FLOW != w->desktop) {
            char msg[64]; ksprintf(msg, "It is in %s now.", wm_desktop_name((u32)id - WMI_FLOW));
            wm_desktop_move_window(w, (u32)id - WMI_FLOW);
            notify_push(shell_win_name(w), msg, g_theme->ac);
        }
        if (id >= WMI_SIZE && id < WMI_SIZE + 5) {
            u32 s = WM_SIZES[id - WMI_SIZE];
            w->cscale = s == CSCALE_ONE ? 0 : cscale_step(s);
            wm_touch(w);
        }
        break;
    }
    gui_damage_full();
}
static void winmenu_open(window_t *w, i32 x, i32 y) {
    for (u32 i = 0; i < 5; i++)
        s_size_items[i].flags = cscale_get(w->cscale) == cscale_step(WM_SIZES[i]) ? CM_CHECK : 0;
    static cm_item_t flows[FLOW_MAX]; static char names[FLOW_MAX][DESK_NAME_MAX];
    u32 nf = wm_desktop_count();
    for (u32 i = 0; i < nf; i++) {
        kstrncpy(names[i], wm_desktop_name(i), DESK_NAME_MAX - 1);
        flows[i] = (cm_item_t){ names[i], NULL, UI_GLYPH_NONE, (u16)(WMI_FLOW + i), i == w->desktop ? CM_CHECK : 0, 0, 0 };
    }
    cm_item_t all[11] = {
        { "New window",                        NULL,     UI_GLYPH_PLUS,    WMI_NEW, 0, 0, 0 },
        { "Move to Flow",                      NULL,     UI_GLYPH_LAYERS,  0, CM_SUB, (u8)nf, flows },
        { "Content size",                      NULL,     UI_GLYPH_ZOOM,    0, CM_SUB, 5, s_size_items },
        { "Minimize",                          NULL,     UI_GLYPH_MINUS,   WMI_MIN,    CM_SEP, 0, 0 },
        { w->maximized ? "Restore" : "Maximize", NULL,   UI_GLYPH_FULL,    WMI_MAX,    0, 0, 0 },
        { "Full screen",  w->app == APP_LINUX ? "Ctrl+Alt+F" : "F11", UI_GLYPH_NONE, WMI_FULL, 0, 0, 0 },
        { "Snap left",                         canvas_on() ? "Win+Shift+Left" : "Win+Left",  UI_GLYPH_ARRANGE, WMI_LEFT, CM_SEP, 0, 0 },
        { "Snap right",                        canvas_on() ? "Win+Shift+Right" : "Win+Right", UI_GLYPH_ARRANGE, WMI_RIGHT, 0, 0, 0 },
        { "Center",                            NULL,     UI_GLYPH_NONE,    WMI_CENTER, 0, 0, 0 },
        { canvas_on() ? "Keep in view" : "Show in every Flow", NULL, UI_GLYPH_NONE, WMI_PIN,
          (u8)(CM_SEP | (w->pinned ? CM_CHECK : 0)), 0, 0 },
        { "Close",                             "Alt+F4", UI_GLYPH_CLOSE,   WMI_CLOSE,  CM_SEP, 0, 0 },
    };
    (void)x; (void)y;
    wm_pointer_screen(&x, &y);                 /* x, y are world positions on the canvas */
    bool more = w->app == APP_LINUX ? wl_prog_multi(w->prog) : wm_app_multi(w->app);
    cm_item_t it[11]; u32 n = 0;
    for (u32 i = 0; i < 11; i++) if ((i != 0 || more) && (i != 1 || nf > 1)) it[n++] = all[i];
    ctxmenu_open(x, y, it, n, winmenu_pick, (void *)(uintptr_t)w->instance_id);
}

void wm_handle_mouse(mouse_t *m) {
    /* launcher input is now pre-routed in gui.c */
    s_scr_x = m->x; s_scr_y = m->y;
    mouse_t world = *m;                        /* windows and apps live in world positions */
    canvas_to_world(&world.x, &world.y);
    s_wm_mouse_x = world.x; s_wm_mouse_y = world.y;
    if (snap_assist_mouse(m)) { g_cursor_shape = CURSOR_ARROW; return; }   /* the Snap Assist picker is open */
    wm_mouse_world(&world);
}

static void wm_mouse_world(mouse_t *m) {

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
                if (!w->active || w->minimized || !wm_shown(w)) continue;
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
            i32 mnw, mnh, mxw, mxh; win_limits(w, &mnw, &mnh, &mxw, &mxh);
            bool from_left = w->resize_edge == RESIZE_LEFT || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_BL;
            bool from_top = w->resize_edge == RESIZE_TOP || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_TR;
            bool reflows = canvas_on() == keyboard_shift_held();
            if (mxw && reflows && r.w > mxw) { if (from_left) r.x += r.w - mxw; r.w = mxw; }
            if (mxh && r.h > mxh && reflows) { if (from_top) r.y += r.h - mxh; r.h = mxh; }
            if (r.w < mnw) { r.w = mnw; if (w->resize_edge == RESIZE_LEFT || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_BL) r.x = w->restore_rect.x + w->restore_rect.w - mnw; }
            if (r.h < mnh) { r.h = mnh; if (w->resize_edge == RESIZE_TOP || w->resize_edge == RESIZE_TL || w->resize_edge == RESIZE_TR) r.y = w->restore_rect.y + w->restore_rect.h - mnh; }
            /* On the canvas the content grows with the window; on the classic
             * desktop it reflows. Shift does the other one. */
            bool stretch = canvas_on() != keyboard_shift_held();
            u32 ns = cscale_step(cscale_after_resize(w->resize_s0, w->restore_rect.w, r.w, stretch));
            if (ns != cscale_get(w->cscale)) { w->cscale = ns == CSCALE_ONE ? 0 : ns; wm_touch(w); }
            if (canvas_on()) wm_lead(w, r);
            else w->rect = r;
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
            if (s_unsnap.on) {
                if (kabs(m->x - s_unsnap.px) < 6 && kabs(m->y - s_unsnap.py) < 6) return;   /* not a drag yet */
                wm_unsnap_for_drag(w);
                s_group_x = w->target_rect.x; s_group_y = w->target_rect.y;
            }
            wm_damage_window(w);                     /* where it was */
            i32 nx = m->x - w->drag_ox;
            i32 ny = m->y - w->drag_oy;
            
            if (!canvas_on()) {
            /* 8px Magnetic snap zone (resistance) */
            #define SNAP_ZONE 8
            if (nx < SNAP_ZONE && nx > -SNAP_ZONE) nx = 0;
            if (ny < SNAP_ZONE && ny > -SNAP_ZONE) ny = 0;
            if (nx + w->rect.w > (i32)SCREEN_W - SNAP_ZONE && nx + w->rect.w < (i32)SCREEN_W + SNAP_ZONE) 
                nx = (i32)SCREEN_W - w->rect.w;
            if (ny + w->rect.h > (i32)SCREEN_H - (i32)TASKBAR_H - SNAP_ZONE && ny + w->rect.h < (i32)SCREEN_H - (i32)TASKBAR_H + SNAP_ZONE)
                ny = (i32)SCREEN_H - (i32)TASKBAR_H - w->rect.h;
            }

            if (canvas_on()) {
                rect_t size = w->animating ? w->target_rect : w->rect;
                wm_lead(w, rect_make(nx, ny, size.w, size.h));
            } else {
                w->rect.x = nx;
                w->rect.y = ny;
                if (w->rect.y < TOPBAR_H) w->rect.y = TOPBAR_H;
                if (w->rect.y > (i32)SCREEN_H - (i32)TASKBAR_H - TITLEBAR_H)
                    w->rect.y = (i32)SCREEN_H - (i32)TASKBAR_H - TITLEBAR_H;
            }

            /* Drag to an edge of the screen to snap: the top edge fills, the left
             * and right edges take a half, the corners a quarter (snapmath.c).
             * The ghost shows where it will land, inset 6 px. Seen from further
             * away the canvas has no edges. */
            {
                i32 sw = (i32)SCREEN_W, uh = canvas_on() ? (i32)SCREEN_H : (i32)SCREEN_H - (i32)TASKBAR_H;
                bool near = canvas_camera()->zoom == CAMERA_ONE && !w->selected;
                ghost_aim(w, near ? snap_mode_at(s_scr_x, s_scr_y, sw, uh, snap_corner_size(sw, uh)) : SNAP_NONE);
            }
            wm_damage_window(w);                     /* where it is now */
            if (w->selected) {                       /* the other selected windows come along */
                i32 lx = canvas_on() ? nx : w->rect.x, ly = canvas_on() ? ny : w->rect.y;
                i32 dx = lx - s_group_x, dy = ly - s_group_y;
                if (dx || dy) {
                    for (int k = 0; k < MAX_WINDOWS; k++) {
                        window_t *o = &windows[k];
                        if (o == w || !o->active || !o->selected || o->minimized) continue;
                        wm_damage_window(o); wm_shift(o, dx, dy); wm_damage_window(o);
                    }
                    s_group_x = lx; s_group_y = ly;
                }
            }
        } else {
            gui_damage_full();                       /* drop: focus, snap, cache refresh */
            w->dragging = false;
            s_unsnap.on = false;
            if (s_ghost.on) {
                int mode = s_ghost.mode;
                ghost_aim(w, SNAP_NONE);
                wm_focus(w);
                /* What it comes back to: this size, with all of it in sight. */
                rect_t back = wm_place(w), room = wm_in_view(shell_free());
                if (canvas_on()) back = rect_of(fit_inside(fit_of(back), fit_of(room)));
                if (mode == SNAP_FULL) wm_maximize(w);
                else wm_snap_focused(mode);
                w->restore_rect = back;
            } else if (canvas_on() && canvas_camera()->zoom == CAMERA_ONE && !w->selected) {   /* its title bar stays in reach */
                rect_t at = wm_place(w), to = rect_of(fit_reachable(fit_of(at), fit_of(wm_in_view(shell_free())), TITLEBAR_H, 120));
                if (to.x != at.x || to.y != at.y) wm_glide(w, to);
            }
        }
        return;
    }
    if (s_ghost.on) ghost_aim(NULL, SNAP_NONE);

    /* -- 3. Find topmost window under cursor ------------------------------ */
    window_t *hit = NULL; u32 hz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (!w->active || w->minimized || !wm_shown(w)) continue;
        if (rect_contains(w->rect, m->x, m->y) && w->z_order >= hz) {
            hit = w; hz = w->z_order;
        }
    }
    for (int i = 0; i < MAX_WINDOWS; i++)      /* its arrange menu may hang past the window */
        if (windows[i].active && windows[i].showing_snap_layouts && rect_contains(wm_snap_rect(&windows[i]), s_scr_x, s_scr_y)) hit = &windows[i];

    /* The arrange menu belongs to one window; it closes on any click that is
     * not inside it (handled below) and when another window is under a click. */
    if (m->left_clicked)
        for (int i = 0; i < MAX_WINDOWS; i++)
            if (&windows[i] != hit) windows[i].showing_snap_layouts = false;

    /* A Linux program's window: all that happens over its content is the program's. */
    if (hit && hit->app == APP_LINUX && !hit->showing_snap_layouts && (hit->maximized || detect_resize_edge(hit, m->x, m->y) == RESIZE_NONE) && wl_win_mouse(hit, m)) {
        if (m->left_clicked && !hit->selected) deskdrag_select_none();
        return;
    }

    /* -- 3b. Scroll wheel -> the window under the cursor. Handled here, BEFORE
     *        the click gate below, so a bare wheel spin (no click) works. Most
     *        apps read w->scroll as a line offset and clamp it in their own
     *        draw; the browser has a pixel scroller. Wheel up decreases the
     *        offset (moves toward the top). ------------------------------- */
    bool hit_hung = hit && hang_is_hung(hit);
    if (hit && hit->focused && !hit_hung && (m->x != s_hover_px || m->y != s_hover_py)) {
        s_hover_px = m->x; s_hover_py = m->y;
        wm_touch(hit);                             /* hover states live in app content */
        if (hit->app == APP_BROWSER && !hit->minimized) {
            cs_save_t sv; cs_enter(hit, m, &sv);
            app_browser_hover(hit, m->x, m->y);
            cs_leave(hit, m, &sv);
        }
    }
    if (m->scroll_delta != 0 && hit && !hit->minimized && !hit_hung) {
        rect_t scr = wm_client_rect(hit);
        if (rect_contains(scr, m->x, m->y)) {
            cs_save_t sv; cs_enter(hit, m, &sv);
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
            cs_leave(hit, m, &sv);
        }
    }

    /* -- 4. Continuous left-hold for paint-style apps --------------------- */
    {   /* Selecting text: the focused window keeps the drag wherever the pointer goes. */
        window_t *fw = wm_focused();
        if (m->left && !m->left_clicked && fw && fw != hit && fw->text_drag && !fw->minimized) {
            cs_save_t sv; cs_enter(fw, m, &sv);
            if (fw->app == APP_EDITOR) app_editor_drag(fw, m->x, m->y);
            else if (fw->app == APP_NOTES) app_notes_drag(fw, m->x, m->y);
            else if (fw->app == APP_TERMINAL) app_terminal_drag(fw, m->x, m->y);
            else if (fw->app == APP_BROWSER) app_browser_drag(fw, m->x, m->y);
            cs_leave(fw, m, &sv);
            return;
        }
    }
    if (m->left && !m->left_clicked && hit && hit->focused && !hit_hung) {
        rect_t cr = wm_client_rect(hit);
        bool in_client = rect_contains(cr, m->x, m->y);
        cs_save_t sv; cs_enter(hit, m, &sv);
        if (in_client) {
            if (hit->app == APP_PAINT) app_paint_click(hit, m->x, m->y, m);
            if (hit->app == APP_PHOTOS) app_photos_click(hit, m->x, m->y, m);
        }
        if (hit->app == APP_SETTINGS) app_settings_drag(hit, m->x, m->y);
        if (hit->app == APP_EDITOR) app_editor_drag(hit, m->x, m->y);
        if (hit->app == APP_NOTES) app_notes_drag(hit, m->x, m->y);
        if (hit->app == APP_TERMINAL) app_terminal_drag(hit, m->x, m->y);
        if (hit->app == APP_BROWSER) app_browser_drag(hit, m->x, m->y);
        cs_leave(hit, m, &sv);
        return;
    }

    /* -- Right-click on a title bar: the window menu. Must run before the
     *    left-click gate below, which returns early. ---------------------- */
    if (m->right_clicked && hit &&
        m->y >= hit->rect.y && m->y < hit->rect.y + TITLEBAR_H) {
        wm_focus(hit);
        winmenu_open(hit, m->x, m->y);
        return;
    }
    /* Right-click inside a window: the app's own menu. */
    if (m->right_clicked && hit && !hit_hung && rect_contains(wm_client_rect(hit), m->x, m->y)) {
        extern void app_files_rclick(window_t *w, i32 x, i32 y);
        wm_focus(hit);
        bool took = false;
        cs_save_t sv; cs_enter(hit, m, &sv);
        switch (hit->app) {
        case APP_FILES:    app_files_rclick(hit, m->x, m->y); took = true; break;
        case APP_EDITOR:   took = app_editor_rclick(hit, m->x, m->y); break;
        case APP_NOTES:    took = app_notes_rclick(hit, m->x, m->y); break;
        case APP_TERMINAL: took = app_terminal_rclick(hit, m->x, m->y); break;
        case APP_BROWSER:  took = app_browser_rclick(hit, m->x, m->y); break;
        default: break;
        }
        cs_leave(hit, m, &sv);
        if (took) return;
    }

    /* A slider drag in Settings commits (saves) on release, wherever it ends. */
    if (m->left_released) {
        window_t *fw = wm_focused();
        cs_save_t sv; if (fw) cs_enter(fw, m, &sv);
        if (fw && fw->app == APP_SETTINGS) app_settings_release(fw);
        if (fw && fw->app == APP_PHOTOS) app_photos_release(fw, m->x, m->y);
        if (fw && fw->app == APP_PAINT) app_paint_release(fw, m->x, m->y);
        if (fw) fw->text_drag = false;
        if (fw && fw->app == APP_EDITOR) app_editor_release(fw);
        if (fw && fw->app == APP_NOTES) app_notes_release(fw);
        if (fw && fw->app == APP_TERMINAL) app_terminal_release(fw);
        if (fw) cs_leave(fw, m, &sv);
    }

    /* Only discrete clicks from here */
    if (!m->left_clicked) return;
    if (hit && !hit->selected) deskdrag_select_none();       /* another window: the group lets go */
    if (!hit) return;

    /* Focus the clicked window */
    wm_focus(hit);

    /* Click in the arrange menu */
    if (hit->showing_snap_layouts) {
        rect_t sr = wm_snap_rect(hit);
        if (rect_contains(sr, s_scr_x, s_scr_y)) {
            i32 row = wm_snap_row(s_scr_y - sr.y);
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
            if (control == WM_CONTROL_MAX) {
                if (canvas_camera()->zoom != CAMERA_ONE) canvas_show(hit);   /* from further away: go to it first */
                else hit->showing_snap_layouts = !was;
            }
            return;
        }
    }
    hit->showing_snap_layouts = false;

    /* -- 6. Edge/corner resize -------------------------------------------- */
    if (!hit->maximized) {
        u32 edge = detect_resize_edge(hit, m->x, m->y);
        if (edge != RESIZE_NONE) {
            hit->resizing     = true;
            hit->snap         = 0;              /* resized by hand: floating at this size */
            hit->resize_edge  = edge;
            hit->drag_ox      = m->x;
            hit->drag_oy      = m->y;
            hit->restore_rect = hit->rect;
            hit->resize_s0    = cscale_get(hit->cscale);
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
            if (canvas_camera()->zoom != CAMERA_ONE) canvas_show(hit);       /* go to it, at 100 % */
            else wm_maximize(hit);
            return;
        }
        last_ms = now; last_id = hit->instance_id;
        /* Drag away from a fill or a snap to get the old size back, under the
         * pointer (keeping the pointer's share of the title bar). */
        /* That happens once the pointer has really moved (wm_unsnap_for_drag):
         * a click on the title bar only focuses. */
        s_unsnap.on = hit->maximized || hit->snap;
        s_unsnap.px = m->x; s_unsnap.py = m->y;
        hit->dragging = true;
        hit->drag_ox  = m->x - hit->rect.x;
        hit->drag_oy  = m->y - hit->rect.y;
        s_group_x = hit->rect.x; s_group_y = hit->rect.y;
        return;
    }

    /* -- 8. Client-area click — pass absolute screen coords to all handlers */
    rect_t cr = wm_client_rect(hit);
    if (rect_contains(cr, m->x, m->y) && hang_click(hit, m->x, m->y)) return;   /* Wait / Close on a frozen app */
    if (rect_contains(cr, m->x, m->y)) {
        cs_save_t sv; cs_enter(hit, m, &sv);
        APP_GUARD_BEGIN(hit, false)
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
        APP_GUARD_END()
        cs_leave(hit, m, &sv);
    }
}

/* -- Keyboard routing: ONLY to focused window ----------------------------- */
void wm_handle_key(char c, window_t *w) {
    if (!w) return;
    if (w->app == APP_LINUX) { wl_win_key(w); return; }      /* the key itself, not the character: wl_win_keys */
    if (clip_app_key(w, c)) return;   /* central Ctrl+C/X/V for registered apps */
    cs_save_t cs; cs_enter(w, NULL, &cs);   /* apps lay out keys (page down, lines) at the size they draw */
    APP_GUARD_BEGIN(w, false)         /* hangs are interrupted (gui/hang.c), faults close the app (gui/appguard.c) */
    hang_qa_key(w, c);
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
    APP_GUARD_END()
    cs_leave(w, NULL, &cs);
}

/* A sidebar icon or the empty-Flow button is under (x, y). */
bool desktop_point_taken(i32 x, i32 y) {
    if (says_empty() && rect_contains(empty_button_rect(), x, y)) return true;
    for (int i = 0; i < ICON_COUNT; i++) if (rect_contains(sidebar_icon_rect(i), x, y)) return true;
    return false;
}

void desktop_handle_mouse(mouse_t *m) {
    s_empty_hover = says_empty() && rect_contains(empty_button_rect(), m->x, m->y);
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
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = &windows[i];
        if (w->active && !w->minimized && w->anim_kind != WM_ANIM_MINIMIZE && w->anim_kind != WM_ANIM_CLOSE && wm_on_current_desktop(w)) wm_minimize(w);
    }
    wm_unfocus();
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

bool wm_flows_peek(const char *user, flows_t *out) {
    char p[80]; ksprintf(p, "/home/%s/.flows", user);
    fs_node_t *f = vfs_resolve_path(p);
    if (!f || !f->size || f->size >= FLOWS_FILE_MAX) return false;
    flows_init(out);
    flows_parse(out, vfs_file_str(f), f->size);
    flows_upgrade(out);
    return true;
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
    notify_set_focus_hold(g_flows.focus[g_current_desktop] != 0);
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
    flows_t was = g_flows;
    if (flows_upgrade(&g_flows)) {                   /* the names of today; what was saved under the old ones comes along */
        for (u32 i = 0; i < g_desks.count; i++) if (kstrcmp(desks_name(&was.desks, i), desks_name(&g_desks, i))) wm_flow_layout_renamed(desks_name(&was.desks, i), desks_name(&g_desks, i));
        desks_save();
    }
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
    char was[DESK_NAME_MAX];
    kstrncpy(was, desks_name(&g_desks, d), DESK_NAME_MAX - 1); was[DESK_NAME_MAX - 1] = 0;
    if (desks_rename(&g_desks, d, name)) { desks_save(); wm_flow_layout_renamed(was, desks_name(&g_desks, d)); }   /* its saved layout follows */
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
        if (w->desktop == d) wm_set_flow(w, into);
        if (w->desktop > d) w->desktop--;            /* the same Flow under its new number */
    }
    canvas_flow_removed(d);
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
    if (w->pinned) wm_pin(w, false);
    wm_set_flow(w, d);
    if (d != g_current_desktop && w->focused) { w->focused = false; wm_refocus_after(w); }
    gui_damage_full();
}

bool wm_desktop_switch_pending(u32 *from) {
    if (!s_desk_pending) return false;
    s_desk_pending = false;
    *from = s_desk_from;
    return true;
}

void wm_switch_desktop(u32 d) {
    if (d >= g_desks.count) return;
    if (d == g_current_desktop) canvas_unzoom();
    canvas_flow_enter(d);                               /* the camera is where it was left there */
    if (d != g_current_desktop) {
        /* Not saved here: a file write mid-switch stalled the slide's first frame.
         * The session signature includes the current Flow, so gui.c's settle-and-
         * save pass writes it a few seconds later (and lock / log-out save at once). */
        if (!s_desk_pending) s_desk_from = g_current_desktop;   /* two quick switches slide from where the eye was */
        s_desk_pending = true;
        shell_sound(1 /* UI_SND_FLOW */);
    }
    g_current_desktop = d;
    snap_assist_close();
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

/* The session (~/.session) and saved Flow layouts live in gui/wm_session.c. */

/* Instant part of the desktop layer's look: shortcut hover and whether the
 * hero shows (a maximized window hides it). */
u32 desktop_layer_key(void) {
    u32 k = says_empty() ? 1u : 0u;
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
    return snap_assist_active();
}

bool wm_direct_active(void) { return wm_full_window() != NULL; }

bool wm_flyout_open(void) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (windows[i].active && windows[i].showing_snap_layouts) return true;
    return snap_assist_active();
}

bool wm_pointer_owner(i32 x, i32 y) {
    if (wm_busy()) return true;
    canvas_to_world(&x, &y);
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const window_t *w = &windows[i];
        if (w->active && !w->minimized && wm_shown(w) && rect_contains(w->rect, x, y))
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
