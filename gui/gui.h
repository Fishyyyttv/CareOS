#ifndef GUI_H
#define GUI_H

/* =============================================================================
 * CareOS GUI -- gui.h
 * Linear 32-bpp framebuffer, resolution-independent layout
 * ============================================================================= */

#include "kernel.h"
#include "window_chrome.h"
#include "motion.h"
#include "flight.h"
#include "tokens.h"

typedef struct web_page web_page_t;

/* -- Screen dimensions (set at runtime from multiboot) -------------------- */
extern u32 SCREEN_W;
extern u32 SCREEN_H;
extern u32 SCREEN_PITCH;    /* bytes per row */
extern u32 *FRAMEBUFFER;    /* linear framebuffer pointer */
extern u32 GFX_FONT_SCALE;   /* Bitmap text scale; kept 1 at 1080p for crisp UI text */
extern u32 GFX_FONT_W;   /* active family's BODY advance  */
extern u32 GFX_FONT_H;   /* active family's BODY line height */

/* -- Geometry ------------------------------------------------------------- */
typedef struct { i32 x, y; }         point_t;
typedef struct { i32 x, y, w, h; }   rect_t;

static inline bool rect_contains(rect_t r, i32 x, i32 y) {
    return x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h;
}
static inline rect_t rect_make(i32 x, i32 y, i32 w, i32 h) {
    rect_t r={x,y,w,h}; return r;
}

/* -- Mouse ---------------------------------------------------------------- */
typedef struct {
    i32  x, y;
    bool left, right;
    bool left_clicked, left_released;
    bool right_clicked, right_released;
    i32  scroll_delta;
    bool middle, middle_clicked, middle_released;
} mouse_t;

/* -- 32-bpp color packing (Macro for constant initializers) --------------- */
#define rgb(r, g, b) (((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))

/* -- CareOS Design Tokens & Theming --------------------------------------- */
typedef struct {
    u32 *pixels;
    u32 w, h;
    u32 pitch;
    i32 ox, oy;     /* what (x, y) the first pixel is: a window draws at its own place into its surface */
} gfx_buffer_t;

typedef struct widget_s widget_t;

typedef enum {
    WIDGET_PANEL,
    WIDGET_BUTTON,
    WIDGET_LABEL,
    WIDGET_INPUT,
    WIDGET_SCROLLBAR,
} widget_type_t;

struct widget_s {
    widget_type_t type;
    rect_t   rect;       /* relative to parent */
    rect_t   abs_rect;   /* absolute screen coords (cached) */
    u32      id;
    u32      color;
    u32      bg_color;
    char     text[64];
    
    void     (*draw)(widget_t *self, gfx_buffer_t *target);
    void     (*on_click)(widget_t *self, mouse_t *m);
    
    widget_t *parent;
    widget_t *first_child;
    widget_t *next_sibling;
    
    void     *data;      /* type-specific data */
};

#include "theme_types.h"
#include "theme_defaults.h"

extern theme_t *g_theme;

/* -- Color Helpers (kept for compatibility during migration) -------------- */
#define COL_BG          (g_theme->bg)
#define COL_SURFACE     (g_theme->surface)
#define COL_SURFACE2    (g_theme->surface2)
#define COL_SURFACE3    (g_theme->surface3)
#define COL_PRIMARY     (g_theme->primary)
#define COL_ACCENT      (g_theme->accent)
#define COL_TEXT        (g_theme->text)
#define COL_DIM         (g_theme->dim)
#define COL_MUTED       (g_theme->muted)
#define COL_BORDER      (g_theme->border)
#define COL_GREEN       (g_theme->success)
#define COL_RED         (g_theme->error)
#define COL_YELLOW      (g_theme->warning)
#define COL_TASKBAR     (g_theme->taskbar)
#define COL_WINBAR      (g_theme->winbar)
#define COL_SHADOW      (g_theme->shadow)
#define COL_HOVER       (g_theme->hover)
#define COL_INPUT_BG    (g_theme->input_bg)
#define COL_CURSOR      (g_theme->cursor)
#define COL_GLASS_TINT  (g_theme->glass_tint)
#define COL_SELECTION   (g_theme->selection)
#define THEME_GLASS_ALPHA  (g_theme->glass_alpha)
#define THEME_SHADOW_ALPHA (g_theme->shadow_alpha)
#define COL_WHITE       CD_WHITE
#define COL_BLACK       CD_BLACK

/* -- Clipboard ------------------------------------------------------------ */
#define CLIPBOARD_SIZE 4096
extern char g_clipboard[CLIPBOARD_SIZE];
extern u32  g_clipboard_len;
extern bool g_clipboard_is_cut;

/* -- Multi-desktop -------------------------------------------------------- */
#define DESKTOP_COUNT 4
extern u32 g_current_desktop;

/* -- Idle / screensaver --------------------------------------------------- */
extern u32 g_last_activity_tick;

/* Set by anything that wants to lock the session (Spotlight, a power menu);
 * the desktop loop honours it by running the login/lock flow. */
extern volatile bool g_lock_request;

#define TASKBAR_H       52     /* the Shelf: one bar attached to the bottom edge */
#define TOPBAR_H        0      /* CareOS Next has no menu bar; the Shelf carries status */
#define SIDEBAR_W       0      /* v10: no app sidebar; apps live in the launcher */
#define TITLEBAR_H      40

#define kabs(x) ((x) < 0 ? -(x) : (x))
#define max(a,b) ((a) > (b) ? (a) : (b))

#define COL_ORANGE      CD_ORANGE
#define COL_CYAN        CD_CYAN
#define COL_PURPLE      CD_PURPLE
#define COL_TRANSPARENT 0xFF000001U       /* not a colour: draw no background */

/* ── Care Design Language (CDL) tokens ─────────────────────────────────────
 * One source of truth for radii, shadows, glass, and animation timing so every
 * built-in surface reads as one intentional system. Change it here, not in the
 * individual widgets. Radii are the values from the CDL spec:
 *   buttons/inputs 10, menus 12, windows 22, cards 14, dock 24.               */
#define CDL_SP            8       /* base spacing grid unit */
#define CDL_R_BUTTON      TK_R_BUTTON
#define CDL_R_INPUT       TK_R_BUTTON
#define CDL_R_MENU        TK_R_POP
#define CDL_R_WINDOW      WM_CHROME_RADIUS
#define CDL_R_CARD        TK_R_WINDOW
#define CDL_R_DOCK        TK_R_SHELF

/* Soft drop shadow: large, very soft, low opacity → surfaces feel like they
 * float. Approximated by stacked, growing rounded blends (no real Gaussian). */
#define CDL_SHADOW_BLUR   28      /* halo reach in px */
#define CDL_SHADOW_ALPHA  40      /* ~15% ink at the core */
#define CDL_SHADOW_DY     10      /* light comes from above → offset down */

/* Selective glass: blurred wallpaper + ~25% tint + hairline. Used on the dock,
 * menus, notifications, launcher — NOT on window bodies (they stay opaque). */
#define CDL_GLASS_ALPHA   64      /* ~25% tint over the blurred backdrop */
#define CDL_GLASS_BLUR    6

/* Animation: one duration + one easing family for opens/closes/minimise.
 * Kept short so windows feel snappy rather than floaty. */
#define CDL_ANIM_MS       160
#define NOTIFY_LIFE_MS      5000u               /* toast on screen */
#ifdef CAREOS_QA_REST
#define GUI_SCREENSAVER_MS  15000u                /* QA_REST=1: the rest screen in seconds */
#else
#define GUI_SCREENSAVER_MS  (5u * 60u * 1000u)  /* matches the old observed 5 min */
#endif
#define GUI_AUTOLOCK_MS     (10u * 60u * 1000u) /* was really 100 min before */
#define GUI_FRAME_MIN_MS    16u                  /* approximately 60 presents/s */
#define WM_RENDER_BUDGET_US 8000u                /* of a frame, for windows that may have changed */

/* Pointer shapes. wm_handle_mouse sets g_cursor_shape from what is under the
 * cursor (resize edge / corner / move) and mouse_draw_cursor renders it. */
typedef enum {
    CURSOR_ARROW = 0,
    CURSOR_RESIZE_H,     /* ↔  left / right edge         */
    CURSOR_RESIZE_V,     /* ↕  top / bottom edge         */
    CURSOR_RESIZE_NWSE,  /* ⤢  TL / BR corner            */
    CURSOR_RESIZE_NESW,  /* ⤡  TR / BL corner            */
    CURSOR_MOVE,         /* ✛  dragging a window         */
    CURSOR_TEXT,         /* I  over text a program edits */
    CURSOR_HAND          /* over a link                  */
} cursor_shape_t;
extern cursor_shape_t g_cursor_shape;


/* -- Application IDs ------------------------------------------------------ */
typedef enum {
    APP_NONE=0, APP_TERMINAL, APP_NOTES, APP_FILES,
    APP_SYSMON, APP_CALC, APP_ABOUT, APP_HELP,
    APP_BROWSER, APP_SETTINGS, APP_PKGMGR,
    APP_EDITOR, APP_PAINT, APP_CLOCK, APP_NETMON, APP_USERS, APP_MAZE, APP_3D, APP_DOOM,
    APP_PIP, APP_SCRIPT,
    APP_PHOTOS, APP_TIMELINE, APP_THEMESTUDIO,
    APP_CAREFLOW,
    APP_CALENDAR,                /* v0.10; ids are saved in ~/.session and pins: append only */
    APP_LINUX                    /* a window of a Linux program (gui/wl/wl_careos.c); not started by id, never saved */
} app_id_t;


/* -- Typography & Icons --------------------------------------------------- */
typedef enum {
    FONT_CAPTION, /* 11px */
    FONT_BODY,    /* 13px */
    FONT_H3,      /* 16px */
    FONT_H2,      /* 20px */
    FONT_H1       /* 28px */
} font_size_t;

/* v10 type roles (gui/font_roles.c). Size slots 0..4 per role, in px:
 *   UI (Figtree) 11 13 15 17 20 · DISPLAY (Bricolage) 17 22 28 52 64 · MONO 11 13 14 16 20
 * Weight: UI regular/bold = Figtree 400/700; DISPLAY = Bricolage 700/800. */
typedef enum { FONT_ROLE_UI = 0, FONT_ROLE_DISPLAY, FONT_ROLE_MONO, FONT_ROLE_COUNT } font_role_t;
typedef enum { FONT_W_REGULAR = 0, FONT_W_BOLD } font_weight_t;
void gfx_str_role(i32 x, i32 y, const char *s, u32 fg, font_role_t role, u32 slot, font_weight_t w);
i32  gfx_str_role_width(const char *s, font_role_t role, u32 slot, font_weight_t w);
i32  gfx_str_role_width_n(const char *s, u32 n, font_role_t role, u32 slot, font_weight_t w);
i32  gfx_role_line_h(font_role_t role, u32 slot);
/* v0.10 exact drawing (plan "Rebuild: exact drawing"): */
i32  gfx_role_label_y(i32 box_y, i32 box_h, font_role_t role, u32 slot, font_weight_t w);  /* centre by ink */
i32  gfx_role_baseline(font_role_t role, u32 slot, font_weight_t w);                       /* line top to baseline */
/* Layout math may use Q8 fractions; it rounds once, here, to whole pixels. */
static inline i32 px_round(i32 q8) { return q8 >= 0 ? (q8 + 128) >> 8 : -((-q8 + 128) >> 8); }
/* The one centring helper: a w x h box centred in r, whole pixels. An odd
 * leftover pixel always goes right/below, so equal parents centre equally. */
static inline rect_t center_in(rect_t r, i32 w, i32 h) {
    rect_t o; o.x = r.x + (r.w - w) / 2; o.y = r.y + (r.h - h) / 2; o.w = w; o.h = h; return o;
}
void gfx_str_role_fit(i32 x, i32 y, i32 maxw, const char *s, u32 fg,
                      font_role_t role, u32 slot, font_weight_t w);
/* Clock digits (Bricolage Bold, digits/':'/AM PM only): slots 0..4 = 72 96 120 144 168 px. */
void gfx_str_clock(i32 x, i32 y, const char *s, u32 fg, u32 slot);
i32  gfx_str_clock_width(const char *s, u32 slot);
i32  gfx_clock_cap_top(u32 slot);       /* digit top below the line top */
i32  gfx_clock_cap_h(u32 slot);         /* digit height */
void gfx_str_huge(i32 x, i32 y, const char *s, u32 fg);   /* 120 px */
i32  gfx_str_huge_width(const char *s);
/* CareOS Next headings, Bricolage 700 at 24 / 26 / 30 / 34 / 36 px (nearest). */
void gfx_str_head(i32 x, i32 y, const char *s, u32 fg, u32 px);
void gfx_title(i32 x, i32 y, const char *s, u32 fg);      /* page titles, at font.size.title */
i32  gfx_title_h(void);
i32  gfx_str_head_width(const char *s, u32 px);
i32  gfx_head_line_h(u32 px);
i32  gfx_head_baseline(u32 px);
/* Word-wrapped role text; returns the height used (fg COL_TRANSPARENT = measure only). */
i32  gfx_str_role_wrap(i32 x, i32 y, i32 maxw, const char *s, u32 fg,
                       font_role_t role, u32 slot, font_weight_t w, i32 gap);

/* Active font metrics. Variables, not constants -- font_set_family() updates
 * them. No call site uses these in a constant expression, so every existing
 * user keeps compiling unchanged.
 *
 * The (i32) cast is load-bearing, not decoration. These were the plain-int
 * literals 8 and 13; GFX_FONT_W/H are u32. Without the cast, any surrounding
 * `int - FONT_H` promotes to unsigned, so a negative intermediate wraps to
 * ~4.29e9 and a following /2 yields ~2.1e9 -- e.g. centring a text row inside
 * a bar shorter than the line height. Casting back to i32 preserves the exact
 * signed arithmetic every call site was written against. */
#define FONT_W  ((i32)GFX_FONT_W)
#define FONT_H  ((i32)GFX_FONT_H)

/* Line height of any text size, in device pixels, GFX_FONT_SCALE applied.
 * FONT_H only covers FONT_BODY; headings have their own line heights and they
 * are not a fixed multiple of the body one (JetBrains Mono H3 is 21 where BODY
 * is 17; Classic is 13 for both). Layouts that stack a heading above body text
 * must ask for the heading's own height or the two rows collide. */
i32 gfx_line_h_ex(font_size_t size);

void gfx_str_ex(i32 x, i32 y, const char *s, u32 fg, u32 bg, font_size_t size);
void gfx_str_centered_ex(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg, font_size_t size);
i32  gfx_str_width_ex(const char *s, font_size_t size);
i32  gfx_str_width_n(const char *s, u32 n, font_size_t size);
void gfx_rect_blend(i32 x, i32 y, i32 w, i32 h, u32 color, u8 alpha);
void gfx_draw_icon(app_id_t app, i32 x, i32 y, i32 size, u32 color);

/* -- Window resize edges -------------------------------------------------- */
#define RESIZE_NONE    0
#define RESIZE_LEFT    1
#define RESIZE_RIGHT   2
#define RESIZE_TOP     3
#define RESIZE_BOTTOM  4
#define RESIZE_TL      5
#define RESIZE_TR      6
#define RESIZE_BL      7
#define RESIZE_BR      8

/* Minimum window dimensions */
#define MIN_WIN_W   280
#define MIN_WIN_H   220

#include "wcache.h"
#include "surface.h"
#include "region.h"
#include "mip.h"
#include "shadow9.h"
#include "textbuf.h"

/* -- Window --------------------------------------------------------------- */
#define MAX_WINDOWS  48


typedef struct window {
    bool      active, focused, minimized, dragging;
    u32       instance_id; /* monotonic identity; slot addresses are reused */
    bool      resizing;
    u32       resize_edge;
    app_id_t  app;
    char      title[32];
    rect_t    rect;
    i32       drag_ox, drag_oy;

    char     *text_buf;        /* heap; grows via win_reserve() up to WIN_TEXT_MAX */
    u32       text_cap;
    u32       text_len;
    char      input_buf[256];
    u32       input_len;
    u32       scroll;
    u32       cursor_pos;
    u32       sel_anchor;      /* text selection: from here to cursor_pos (gui/tedit.h) */
    struct tundo *undo;        /* text undo history, made on first edit */
    bool      text_drag;       /* a text selection drag is in progress (left button held) */
    bool      selected;        /* picked by a box on the desktop: drags move them together (gui/deskdrag.h) */
    u32       cscale;          /* content drawn this much larger, Q16, 0 = 1 (gui/cscale.h) */
    u32       resize_s0;       /* cscale when the resize began */
    struct { u8 unit; u32 a, b; } tdrag;   /* what the press picked (a tdrag_t, gui/tedit.h) */

    struct wl_top *wl;         /* APP_LINUX: the program's side, NULL once it is gone (gui/wl/wl_careos.c) */
    i32       wl_w, wl_h;      /* the content size it was last asked for */
    i32       wl_vw, wl_vh;    /* a size of its own the window took over */
    u32       wl_ms;           /* when it was asked */
    bool      wl_close;        /* it was asked to close */
    u32       wl_close_at;     /* when (timer_ms) */
    u16       prog;            /* APP_LINUX: which program (gui/wl/wl_apps.h) */

    struct fs_node *fm_dir;
    u32             fm_sel;

    /* Calculator: opaque storage for a calc_t (apps/calc_engine.h). It holds
     * doubles, which kernel-flag (-mno-sse) code must never touch, so only
     * FP-built apps/ code interprets it. */
    u64   calc_state[16];

    u32   sysmon_tick;
    u32   z_order;
    u32   tab;            /* generic tab index */
    u32   sysmon_hist_pos;
    u32   sysmon_cpu_hist[64];
    u32   sysmon_mem_hist[64];
    u32   pkgmgr_tab;

    /* Settings app */
    u32   settings_tab;
    u32   settings_field;
    char  settings_old_pass[32];
    char  settings_new_pass[32];
    char  settings_status[96];
    u32   settings_status_color;

    /* Browser app */
#define BROW_URL_MAX 1024      /* search and sign-in URLs run well past 255 characters */
    char  browser_url[BROW_URL_MAX];
    char  browser_content[65536];
    char  browser_title[128];
    bool  browser_loading;
    u8    browser_redirects;     /* redirect hops in the current load */
    bool  browser_push_history;  /* record the URL once this load finishes */
    bool  browser_autohttps;     /* https:// was assumed; retry http:// on failure */
    u32   browser_content_ver;   /* bumped whenever the shown page changes */
    web_page_t *browser_page;    /* native renderer page, when a document is loaded */
    /* This window's link hit-boxes (blink_t[], apps/app_browser.c) as drawn,
     * plus the window position they were drawn at. */
    void *browser_links;
    u32   browser_nlinks;
    i32   browser_links_wx, browser_links_wy;
    /* Rendered page-area cache: skip HTML re-layout while nothing changed. */
    u32  *bview_px;
    i32   bview_w, bview_h, bview_scroll;      /* as the page is laid out */
    i32   bview_rw, bview_rh;                  /* the picture's own size: larger with enlarged content (gfx_zoom) */
    u32   bview_ver, bview_theme, bview_font;
    bool  bview_valid;
    /* Each tab keeps its loaded page, so switching tabs does not re-fetch. */
    char *browser_tab_content[4];
    u32   browser_tab_len[4];
    bool  browser_tab_loaded[4];
    bool  browser_url_active;
    i32   browser_scroll;
    u32   browser_history_pos;
    char  browser_history[10][BROW_URL_MAX];
    u32   browser_history_count;
    /* Browser tabs */
    u32   browser_tab_count;
    u32   browser_tab_sel;
    char  browser_tab_url[4][BROW_URL_MAX];
    char  browser_tab_title[4][48];
    i32   browser_tab_scroll[4];
    /* Browser bookmarks */
    u32   browser_bm_count;
    char  browser_bm_url[8][128];
    char  browser_bm_title[8][32];
    bool  browser_bm_open;       /* bookmarks dropdown visible */
    /* Browser find / source */
    char  browser_find_buf[64];
    u32   browser_find_len;
    bool  browser_find_active;
    bool  browser_source_view;
    u32   browser_find_count;
    u32   browser_find_cur;

    /* Editor app */
    char  editor_path[FS_PATH_MAX];
    bool  editor_modified;
    bool  editor_show_sidebar;
    u32   editor_sidebar_tab;

    /* Paint app */
    u32   paint_color;
    bool  paint_drawing;
    i32   paint_last_x, paint_last_y;

    /* Clock / NetMon */
    u32   clock_tick;
    u32   netmon_rx, netmon_tx, netmon_ms;   /* last counter sample (NetMon) */

    /* Users app */
    u32   users_sel;
    u32   um_sel;
    char  um_input_name[32];
    char  um_input_pass[32];
    u32   um_field;
    char  users_status[96];
    u32   users_status_color;

    /* Package manager */
    u32   pkgmgr_sel;
    char  pkgmgr_status[128];
    bool  pkgmgr_installing;

    /* WM: maximize/restore */
    bool   maximized;
    bool   fullscreen;      /* borderless, covers the whole screen (games) */
    rect_t restore_rect;
    u8     snap;            /* SNAP_* zone it is snapped to (0 floating); restore_rect is the floating rect */
    bool   fs_max;          /* what it was before it took the whole screen: filled, */
    u8     fs_snap;         /* snapped there, */
    rect_t fs_rect;         /* or floating here */

    /* Animation state */
    bool   animating;
    rect_t target_rect;
    u32    anim_start_tick;
    u8     opacity;       /* 0-255 */
    u8     anim_kind;     /* WM_ANIM_* : open / close / minimise transition */
    rect_t anim_from;     /* where the transition starts: dock slot or a scaled-down copy */
    bool   pinned;        /* on the canvas: it travels with the camera */
    glide_t glide;        /* on the canvas: moving to target_rect (gui/flight.h) */
    bool   glide_hand;    /* ... because it is dragged or resized */
    spring_t anim_sp;     /* transition progress, Q16: 0 = at anim_from, 1 = at target_rect (home) */
    u8     hover_edge;    /* RESIZE_* edge the cursor is over, for the highlight */

    /* Snap layout flyout */
    u32    hover_start_tick;
    bool   showing_snap_layouts;

    /* Multi-desktop */
    u32    desktop;       /* index into the desktop list; shown only when g_current_desktop matches */

    widget_t *root;
    gfx_buffer_t win_buffer;

    void          *term_state;   /* Terminal wrap/scroll state (apps/app_terminal.c) */
    void          *app_state;    /* per-app state (Files, ...); kfree'd when the window closes */
    /* Its picture (gui/surface.h), and when that was drawn (gui/wcache.h). */
    u32            surface;
    u32            touch;        /* counts what may have changed the content: wm_touch */
    wcache_state_t wcache;
    mip_chain_t    mips;       /* smaller copies of the surface, for the zoomed-out canvas */
    struct { bool on; bool hung; u8 edge; u32 cscale; i32 vw, vh; } part;   /* a Linux window's picture as last drawn (window_part) */
    bool           glass;      /* the surface has see-through pixels (gui/frost.h) */
    u8             ring;       /* the focus ring as drawn now, 0..255: it fades in and out */
    u32            ring_ms;
} window_t;

/* Window transition kinds (window_t.anim_kind) */
#define WM_ANIM_NONE      0
#define WM_ANIM_OPEN      1
#define WM_ANIM_CLOSE     2
#define WM_ANIM_MINIMIZE  3
#define WM_ANIM_RESTORE   4

/* Snapping modes */
#define SNAP_NONE       0
#define SNAP_LEFT       1
#define SNAP_RIGHT      2
#define SNAP_TOP        3
#define SNAP_BOTTOM     4
#define SNAP_TL         5
#define SNAP_TR         6
#define SNAP_BL         7
#define SNAP_BR         8
#define SNAP_FULL       9

/* Window text buffer size */
#define WIN_TEXT_BUF  4096                 /* initial text_buf capacity */
#define WIN_TEXT_MAX  (1024u * 1024u)      /* hard ceiling per window */

/* -- Desktop icon --------------------------------------------------------- */
typedef struct {
    char     label[16];
    app_id_t app;
    i32      x, y;
    bool     hover;
    bool     selected;
    u32      icon_color;
} desktop_icon_t;

/* -- Keyboard routing: ONLY to focused window ----------------------------- */
void wm_handle_key(char c, window_t *w);

/* -- Mouse ---------------------------------------------------------------- */
/* (Defined at top of header) */


/* -- Widget types (used by gfx.c) ----------------------------------------- */
typedef struct {
    rect_t rect;
    char   label[32];
    bool   hover;
    bool   pressed;
    bool   active;
    u32    bg;
    u32    fg;
} button_t;

#define TEXTINPUT_MAX 256

typedef struct {
    rect_t rect;
    char   buf[256];
    u32    len;
    u32    cursor;
    bool   focused;
    bool   hover;
    char   placeholder[64];
    u32    fg;
    u32    bg;
    u32    anchor;      /* selection: from here to cursor (gui/tedit.h) */
} textinput_t;

#define MAX_NOTIFICATIONS 4
#define NOTIF_LIFETIME    400   /* ticks */

typedef struct {
    bool   active;
    char   title[32];
    char   msg[64];
    char   body[128];
    u32    color;
    u32    icon_color;
    u32    born_tick;
    i32    y_off;
} notification_t;

/* Widget draw API */
void button_draw(const button_t *b);
bool button_hit(const button_t *b, i32 mx, i32 my);
void button_update(button_t *b, const mouse_t *m);
bool button_take_click(button_t *b, const mouse_t *m);
void textinput_draw(const textinput_t *t);
void textinput_key(textinput_t *t, char c);
void textinput_handle_mouse(textinput_t *t, const mouse_t *m);

/* -- GFX API -------------------------------------------------------------- */
void theme_switch(bool dark);
/* Keep what is on the screen and fade to what is drawn next (the spatial look;
 * the rest change at once). Safe to call several times for one change. */
void gui_fade_begin(void);
void gfx_fade_from(const u32 *old, u8 done);   /* 0: all old, 255: all new */
void gfx_screen_copy(u32 *px);                 /* the last finished picture, SCREEN_W x SCREEN_H */
void theme_set_glass(u32 pct, bool reduce);   /* Settings > Appearance */
/* Glass, the spatial look's material: how solid the tint is (0..255) for windows
 * and for the shell's panels, and the light line along the inner edge. */
typedef struct { u8 window, panel, rim; } theme_glass_t;
theme_glass_t theme_glass(void);
bool glass_on(void);                          /* the canvas is on, and nothing asks for solid surfaces */
void gui_set_brightness_live(u32 pct);         /* software dim, not saved */
void gfx_init(u32 *fb, u32 w, u32 h, u32 pitch);
extern bool gfx_gpu_present;                        /* present via VMSVGA when up */
extern bool gfx_gmr_present;                        /* present via GMR blits when bound */
extern bool gfx_vgpu_present;                       /* present via VirtIO-GPU when up ("novgpu" turns it off) */
const char *gfx_present_path(void);                 /* "virtio-gpu", "gmr", "gpu" (VMSVGA copy) or "cpu" */
bool gfx_backend_on(void);                          /* a device reads the back buffer itself */
void gfx_backend_pause(bool paused);                /* CPU copy for a while (benchmark A/B) */
void gfx_flip_deferred(void);                       /* the desktop loop's flip: no wait for the host */
void gfx_present_settle(void);                      /* wait for it: before painting the screen buffer */
extern u32 gfx_settle_count, gfx_settle_us_total, gfx_settle_us_worst;
extern u32  gfx_flip_count, gfx_flip_us_worst;      /* flip stats (reset by perf-bench) */
extern u64  gfx_flip_us_total;
/* v0.10 partial frames: compose and present only a damage box (gui/damage.c). */
void gfx_frame_clip_set(i32 x, i32 y, i32 w, i32 h);
void gfx_frame_clip_end_pass(void);              /* one box composed; keep it for the flip */
void gfx_frame_clip_clear(void);
void gfx_nightlight_px(u32 *px, u32 n, u32 strength);
void gfx_nightlight_pass(u32 strength);         /* warm the finished frame (Night light) */
bool gfx_frame_partial(void);
bool gfx_frame_box(rect_t *out);                   /* the box, when partial */
i32  wm_shadow_margin(void);
#define WM_SHADOW_MARGIN wm_shadow_margin()                         /* window shadow reach past its rect (blur 40) */
extern u32  gfx_last_present_px;                    /* pixels sent to the screen by the last flip */
extern u64  gfx_present_px_total;                   /* since the last perf-bench reset */
void gfx_set_pixel_format(u8 r_shift, u8 g_shift, u8 b_shift); /* B-01 */
void gfx_dirty(i32 x, i32 y, i32 w, i32 h);                   /* P-02 */
void gfx_flip(void);
void gfx_clear(u32 color);

/* Wallpaper cache: compose the static desktop backdrop once and blit it back
 * each frame instead of re-rendering it. blit() returns false when no valid
 * cache exists (draw the wallpaper normally, then capture()). Invalidate on any
 * theme/accent/wallpaper change. */
void gfx_wallpaper_cache_invalidate(void);
void gfx_hue_rotate_screen(u32 degrees);
bool wm_desktop_switch_pending(u32 *from);   /* true once per desktop switch, with the desktop we left */

/* -- Desktop overview (gui/overview.c) ------------------------------------- */
void overview_toggle(void);
void overview_close(void);
bool overview_open(void);
bool overview_visible(void);                 /* open, or still sliding away */
bool overview_animating(void);
bool overview_covers_scene(void);            /* its thumbnails replace the windows this frame */
void overview_draw(mouse_t *m);
bool overview_handle_mouse(mouse_t *m);      /* true when it consumed the event */
bool overview_key(char c);                   /* true when it consumed the key */
bool gfx_wallpaper_cache_valid(void);
bool gfx_wallpaper_cache_blit(void);
bool gui_wall_gave_up(void);                              /* the moving background rests: too slow a machine */
void gfx_wallpaper_cache_capture(void);
/* Parallax variant of the cache blit: shifts the cached backdrop a few px
 * opposite the cursor (edge-clamped) for depth, still one pass, no re-render. */
bool gfx_wallpaper_parallax_blit(i32 cursor_x, i32 cursor_y);

/* Desktop backdrop cache: the fully composited static chrome (wallpaper +
 * frosted sidebar + widget panels). Those panels run a per-frame blur + soft
 * shadow that dominated the frame; capturing the result once and blitting it
 * lets interaction frames skip that work entirely. Invalidate whenever the
 * chrome's content changes (theme, clock tick, hover). */
void gfx_desktop_cache_invalidate(void);
bool gfx_desktop_cache_blit(void);
bool gfx_desktop_cache_blit_region(const blit_region_t *r);   /* only these parts (screen pixels, inside the frame) */
void gfx_desktop_cache_capture(void);
bool gfx_desktop_cache_valid(void);
void gfx_desktop_cache_put(i32 x, i32 y, i32 w, i32 h, const u32 *px);   /* a widget drew itself anew (gui/widgethost.c) */

void gfx_setpixel(i32 x, i32 y, u32 color);
void gfx_hline(i32 x, i32 y, i32 len, u32 color);
void gfx_vline(i32 x, i32 y, i32 len, u32 color);
/* -- Graphics Primitives -------------------------------------------------- */
void gfx_rect(i32 x, i32 y, i32 w, i32 h, u32 color);
void gfx_rect_outline(i32 x, i32 y, i32 w, i32 h, u32 color);
void gfx_rect_alpha(i32 x, i32 y, i32 w, i32 h, u32 color, u8 alpha);
void gfx_rect_rounded(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color);
void gfx_rect_rounded_outline(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color);
void gfx_rect_blend(i32 x, i32 y, i32 w, i32 h, u32 color, u8 alpha);
void gfx_shadow(i32 x, i32 y, i32 w, i32 h);
void gfx_shadow_ext(i32 x, i32 y, i32 w, i32 h, u32 alpha);
void gfx_circle(i32 cx, i32 cy, i32 r, u32 color);
void gfx_circle_fill(i32 cx, i32 cy, i32 r, u32 color);

/* ── CDL primitives (foundation for glass, soft shadows, animation) ──────── */
u32  gfx_isqrt(u32 v);
/* Alpha-blended rounded-rect fill — composites only inside the rounded shape,
 * so no square corners leak past the radius (unlike gfx_rect_blend). */
void gfx_rect_rounded_blend(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, u8 alpha);
/* Separable box blur of the current target in place, over [x,y,w,h]. */
void gfx_blur_region(i32 x, i32 y, i32 w, i32 h, i32 radius);
/* Modern soft drop shadow (CDL defaults / explicit). Draw BEFORE the surface. */
void gfx_shadow_soft(i32 x, i32 y, i32 w, i32 h, i32 r);
void gfx_shadow_soft_ex(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy);
/* Glass panel = blur the backdrop + tint + top highlight + hairline border. */
void gfx_glass_panel(i32 x, i32 y, i32 w, i32 h, i32 r);
void gfx_glass_panel_ex(i32 x, i32 y, i32 w, i32 h, i32 r, u32 tint, u8 alpha, i32 blur);
/* Time-eased 0..256 progress (ease-out cubic), and an integer lerp helper. */
u32  cdl_ease_out(u32 elapsed_ms, u32 duration_ms);
i32  cdl_lerp(i32 a, i32 b, u32 t256);


/* ── Accent colour engine (drives primary/accent/selection theme-wide) ───── */
void        theme_set_accent(u32 idx);
u32         theme_get_accent(void);
u32         theme_accent_count(void);
const char *theme_accent_name(u32 idx);
u32         theme_accent_swatch(u32 idx);
u32         theme_accent_color(u32 idx, bool dark);   /* fill colour of an accent in a theme */
/* Token helpers over a surface other than the window (gui/theme.c). */
u32         tk_soft(u32 under);     /* accent tint: 15 % Dusk, 10 % Daylight */
u32         tk_line(u32 under);     /* accent edge, 50 % */
u32         tk_hover(u32 under);    /* neutral hover */
u32         theme_neutral(u32 designed); /* one of the CD_PANEL / CD_VEIL colours, in the wallpaper's hue */
u32         tk_hair(u32 under);     /* hairline */
u32         tk_hair2(u32 under);    /* stronger hairline (fields, popovers) */
/* Sample a vivid dominant colour from the active wallpaper (0xRRGGBB). Returns
 * false if no wallpaper is loaded. Backs the "Auto" (Material-You) accent. */
bool        wallpaper_dominant_color(u32 *out_rgb);
struct palette_s;
bool        wallpaper_palette(struct palette_s *out, u32 *us);   /* false: a drawn wallpaper, or no picture */

/* ── Desktop widgets (gui/widgets.c) ─────────────────────────────────────── */
void widgets_init(void);
void widgets_draw(mouse_t *m);          /* desktop layer, behind windows */
u32  widgets_layer_key(void);           /* changes when the widgets would look different */
bool widgets_dragging(void);
u32  desktop_layer_key(void);           /* shortcut hover + hero visibility */
bool widgets_handle_mouse(mouse_t *m);  /* true if a widget consumed the click/drag */
void cpu_brand(char *out);             /* 52 bytes (apps/app_settings.c) */
void clock_read_local(rtc_time_t *out); /* RTC + desktop timezone, date-normalised */
i32  clock_day_of_week(i32 y, i32 m, i32 d);  /* 0 = Sunday */

void gfx_char(i32 x, i32 y, char c, u32 fg, u32 bg);
void gfx_str(i32 x, i32 y, const char *s, u32 fg, u32 bg);
void gfx_str_centered(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg);
void gfx_str_bg_none(i32 x, i32 y, const char *s, u32 fg); /* transparent bg */

/* -- WM API --------------------------------------------------------------- */
void      wm_init(void);
void      app_default_size(app_id_t app, i32 sw, i32 sh, i32 *w, i32 *h);
window_t *wm_open(app_id_t app, const char *title, i32 x, i32 y, i32 w, i32 h);
window_t *wm_find_instance(u32 id);
bool      wm_app_multi(app_id_t app);    /* the app can have more than one window */
window_t *wm_open_new(app_id_t app, const char *title, i32 x, i32 y, i32 w, i32 h);   /* a further window, if it can */
void      wm_close(window_t *w);
void      wm_focus(window_t *w);
void      wm_unfocus(void);                      /* the keyboard belongs to the desktop itself */
bool      wm_glided(void);                       /* a window moved on the canvas since the last call (its box is damaged) */
void      wm_draw_all(void);
void      wm_touch(window_t *w);                 /* its content may have changed: redraw it soon */
void      wm_touch_app(app_id_t app);
void      wm_touch_input(bool act);
bool      wm_surfaces_due(void);
void      wm_render_surfaces(u32 budget_us, bool live);
bool      wm_direct_active(void);                /* a full-screen app, drawn without a surface, is showing */
bool      wm_flyout_open(void);                  /* the arrange menu or the snap picker is on the screen */
bool      wm_animate_all(void);
void      wm_draw_snap_layouts(window_t *w);
void      wm_handle_mouse(mouse_t *m);
void      wm_handle_key(char c, window_t *w);
window_t *wm_focused(void);
window_t *wm_find_app(app_id_t app);           /* its last used window in this Flow, else in any */
window_t *wm_find_prog(app_id_t app, u32 prog);
window_t *wm_app_here(app_id_t app);           /* the one to go to, brought here if the app has just one; NULL: open one */
void      wm_bring_here(window_t *w);          /* from another Flow into this one, in view */
void      wm_cycle_focus(int dir);
void      wm_snap_focused(int mode);
/* Snapping and Flow layouts (daily/flows; gui/snapmath.h, gui/wm_session.c). */
void      wm_snap_window(window_t *w, int mode, bool animate);   /* SNAP_*; SNAP_NONE floats it again */
void      wm_snap_key(int dir);            /* Super+arrow on the focused window: 0 left 1 right 2 up 3 down */
bool      wm_flow_layout_save(u32 d);      /* "Save this Flow's layout" (~/.layouts, by Flow name) */
u32       wm_flow_layout_restore(u32 d);   /* puts the saved layout back; windows placed or opened */
bool      wm_flow_layout_exists(u32 d);
void      wm_flow_layout_renamed(const char *from, const char *to);
void      wm_flow_layout_cmd(u32 d, bool save);   /* save / restore and say what happened (toast) */
void      wm_minimize_all(void);
void      wm_minimize(window_t *w);
void      wm_close_all(void);
window_t *wm_get_window(int i);
void      wm_maximize(window_t *w);               /* or back */
void      wm_set_fullscreen(window_t *w, bool on);   /* borderless, whole screen */
bool      app_browser_live(const window_t *w);   /* a video plays in this browser window */
bool      wm_chrome_hidden(void);          /* a true-fullscreen window hides the menu bar */
bool      wm_fullscreen_active(void);      /* a maximized window is showing */

void desktop_draw(void);
void desktop_handle_mouse(mouse_t *m);
bool desktop_point_taken(i32 x, i32 y);    /* a sidebar icon or the empty-Flow button */
void wm_pointer_screen(i32 *x, i32 *y);    /* the pointer in screen pixels */
void taskbar_draw(void);
void taskbar_handle_mouse(mouse_t *m);
bool taskbar_contains(i32 x, i32 y);
bool taskbar_animate(const mouse_t *m);    /* dock auto-hide step; true while moving */
bool taskbar_slot_rect(app_id_t app, u32 prog, rect_t *out);   /* the app's dock icon, false if the dock is hidden */
void wm_damage_window(const window_t *w);   /* window + shadow into this frame's damage */
bool wm_drag_active(void);                  /* a window is being dragged */
bool wm_busy(void);                        /* a window drag / resize / snap flyout is live */
void wm_plan_frame(void);                  /* before the backdrop: who covers whom in this pass */
const blit_region_t *wm_plan_backdrop(void);    /* what no window covers */
bool wm_backdrop_seen(rect_t r);                /* some of r is not under a window */
u32  wm_plan_drawn(void);                  /* windows with something to show in the last pass */
void wm_bring_home(void);                  /* every window back within reach on the screen */
bool wm_direct_active(void);               /* a window fills the screen */
bool wm_ring_tick(void);                   /* focus rings on the canvas fade: true while one does */
bool wm_in_hand(void);                     /* a window is being dragged or resized */
bool wm_ghost_tick(void);                  /* the drop place of a drag moves or fades (its box is damaged) */
bool wm_screen_changed(void);              /* another resolution: the windows fit it now; true when that was so */
bool wm_pointer_owner(i32 x, i32 y);       /* busy, or a visible window is under (x,y) */
void desktop_clear_hover(void);

/* -- App API -------------------------------------------------------------- */
void app_terminal_init(window_t *w);
void app_terminal_draw(window_t *w);
void app_terminal_key(window_t *w, char c);
void app_terminal_click(window_t *w, i32 x, i32 y);

/* Title-bar toolbar hook (Phase 3): an app may draw controls in the title
 * bar right of the traffic lights. app_toolbar_draw returns true when the app
 * drew a toolbar (the title is then not drawn); app_toolbar_click returns
 * true when the app consumed the click (no window drag starts). */
bool app_toolbar_draw(window_t *w, rect_t bar);
bool app_toolbar_click(window_t *w, i32 x, i32 y);
bool app_terminal_toolbar(window_t *w, rect_t bar);
bool app_terminal_toolbar_click(window_t *w, i32 x, i32 y);

void app_notes_init(window_t *w);
void app_notes_draw(window_t *w);
void app_notes_key(window_t *w, char c);
void app_notes_click(window_t *w, i32 x, i32 y);

void app_files_init(window_t *w);
void app_files_draw(window_t *w);
void app_files_key(window_t *w, char c);
void app_files_close(window_t *w);
void app_notes_close(window_t *w);
void app_editor_close(window_t *w);
void app_editor_drag(window_t *w, i32 x, i32 y);             /* button held: resize the bottom panel */
void app_editor_release(window_t *w);
bool app_editor_rclick(window_t *w, i32 x, i32 y);          /* right-click: the text menu; false if not on the code */
void app_notes_drag(window_t *w, i32 x, i32 y);
void app_notes_release(window_t *w);
bool app_notes_rclick(window_t *w, i32 x, i32 y);
void app_terminal_drag(window_t *w, i32 x, i32 y);
void app_terminal_release(window_t *w);
bool app_terminal_rclick(window_t *w, i32 x, i32 y);
bool app_browser_rclick(window_t *w, i32 x, i32 y);
void app_browser_drag(window_t *w, i32 x, i32 y);
bool app_editor_scroll(window_t *w, i32 x, i32 y, i32 delta); /* wheel over the terminal */
bool app_editor_toolbar(window_t *w, rect_t bar);
bool app_editor_toolbar_click(window_t *w, i32 x, i32 y);
bool app_browser_toolbar(window_t *w, rect_t bar);
bool app_browser_toolbar_click(window_t *w, i32 x, i32 y);
bool app_files_toolbar(window_t *w, rect_t bar);
bool app_files_toolbar_click(window_t *w, i32 x, i32 y);
void app_terminal_run(window_t *w, const char *cmd);   /* type + run a command */

void app_sysmon_draw(window_t *w);
void app_sysmon_tick(window_t *w);

void app_calc_init(window_t *w);
void app_calc_draw(window_t *w);
void app_calc_key(window_t *w, char c);

void app_about_init(window_t *w);
void app_about_draw(window_t *w);

/* -- New app APIs --------------------------------------------------------- */
void app_settings_init(window_t *w);
void app_settings_draw(window_t *w);
void app_settings_key(window_t *w, char c);
void app_settings_click(window_t *w, i32 x, i32 y, mouse_t *m);
void app_settings_drag(window_t *w, i32 x, i32 y);     /* slider drag (button held) */
bool app_settings_scroll(window_t *w, i32 x, i32 y, i32 delta); /* wheel over the sidebar */
void app_settings_release(window_t *w);              /* commit a slider drag */

void app_browser_init(window_t *w);
void app_browser_draw(window_t *w);
void app_browser_key(window_t *w, char c);

void app_pkgmgr_init(window_t *w);
void app_pkgmgr_draw(window_t *w);
void app_pkgmgr_key(window_t *w, char c);

void app_doom_init(window_t *w);
void app_doom_draw(window_t *w);
void app_doom_key(window_t *w, char c);
bool app_doom_wants_mouse(void);   /* DOOM is fullscreen and focused: capture the mouse */
bool app_doom_new_frame(void);   /* DOOM published a frame since last asked */
void app_careflow_init(window_t *w);
void app_careflow_draw(window_t *w);
void app_careflow_click(window_t *w, i32 x, i32 y);
void app_careflow_key(window_t *w, char c);
void app_pip_init(window_t *w);
void app_settings_apply_theme(u32 mode);   /* 0 dark, 1 light, 2 auto: the Settings switch, for Pip too */
void app_pip_draw(window_t *w);
void app_pip_click(window_t *w, i32 x, i32 y);
void app_pip_key(window_t *w, char c);

void app_script_init(window_t *w);
void app_script_close(window_t *w);
void app_script_draw(window_t *w);
void app_script_click(window_t *w, i32 x, i32 y, mouse_t *m);
void app_script_key(window_t *w, char c);
window_t *app_script_open_src(const char *title, const char *id, const char *src, u32 len, u32 perms);
u32  app_script_parse_perms(const char *list);
u32  app_script_native_count(void);
const char *app_script_native_name(u32 i);
const char *app_script_native_sig(u32 i);
void app_editor_init(window_t *w);
void app_editor_draw(window_t *w);
void app_editor_key(window_t *w, char c);
void app_editor_click(window_t *w, i32 x, i32 y, mouse_t *m);

void app_paint_init(window_t *w);
void app_paint_draw(window_t *w);
void app_paint_key(window_t *w, char c);

void app_clock_draw(window_t *w);
void app_clock_click(window_t *w, i32 x, i32 y);
void app_calendar_draw(window_t *w);
void app_calendar_click(window_t *w, i32 x, i32 y);
void app_calendar_key(window_t *w, char c);
void app_netmon_draw(window_t *w);

void app_users_init(window_t *w);
void app_users_draw(window_t *w);
void app_users_key(window_t *w, char c);

void app_maze_init(window_t *w);
void app_maze_draw(window_t *w);
void app_maze_key(window_t *w, char c);

void app_3d_init(window_t *w);
void app_3d_draw(window_t *w);
void app_3d_key(window_t *w, char c);

/* -- Notification system -------------------------------------------------- */
#define NOTIFY_MAX 4
void notify_push(const char *title, const char *msg, u32 color);
void notify_draw(void);
void notify_tick(void);
bool notify_active(void);
bool notify_handle_mouse(mouse_t *m);
/* gui/notify.c: one store for toasts and the Notification Center. Actions
 * may be NULL; on_action(which) gets 0 or 1 when a button is pressed. */
void notify_push_ex(app_id_t app, const char *title, const char *body,
                    const char *action0, const char *action1, void (*on_action)(u32 which));
void notify_set_dnd(bool on);          /* Do Not Disturb: history only, no toasts */
bool notify_dnd(void);
u32  notify_count(void);
void notify_clear_all(void);
void notify_center_set_visible(bool on);
void notify_center_draw(i32 x, const mouse_t *m);   /* 360 px column at x */
bool notify_center_click(i32 x, mouse_t *m);
typedef struct { app_id_t app; char app_name[16]; char title[48]; char when[16]; } notify_preview_t;
/* The Panel's list, and Later (notifications held for another Flow or by Focus). */
typedef struct { u32 id; app_id_t app; u8 flow; bool held; char app_name[20]; char title[48]; char body[96]; char when[16];
                 bool unread; u32 seq; char clock[12]; } notify_item_t;
/* Notification Center (gui/notif_center.c) and its policy (apps/notif_prefs.h). */
typedef struct { char name[20]; app_id_t app; } notify_sender_t;
void notify_set_focus_hold(bool on);   /* Focus on the Flow in front: hold for Later */
u32  notify_unread_count(void);
void notify_mark_all_read(void);
bool notify_app_muted(const char *app);
bool notify_set_app_muted(const char *app, bool muted);   /* saved to ~/.shell */
u32  notify_senders(notify_sender_t *out, u32 max);
u32  notify_items(notify_item_t *out, u32 max);         /* newest first */
void notify_dismiss(u32 id);
u32  notify_later_count(void);
void notify_release(void);
void notify_next_sound(int snd);   /* SND_* for the next notification only; -1 = silent */                              /* the Flow in front or its Focus changed */
bool notify_toast_animating(void);
u32  notify_previews(notify_preview_t *out, u32 max);   /* newest first, no bodies */

/* -- Additional GFX helpers ----------------------------------------------- */
void gfx_gradient_rect(i32 x, i32 y, i32 w, i32 h, u32 c1, u32 c2);
void gfx_str_clipped(i32 x, i32 y, i32 max_w, const char *s, u32 fg, u32 bg);
void gfx_set_clip(i32 x, i32 y, i32 w, i32 h);
void gfx_clear_clip(void);
/* Window-level clip: app gfx_set_clip() calls intersect with it, and
 * gfx_clear_clip() restores it rather than disabling clipping. */
void gfx_set_clip_base(i32 x, i32 y, i32 w, i32 h);
void gfx_clear_clip_base(void);
bool gfx_get_clip(rect_t *out);   /* false when unclipped; see gfx.c */
i32  gfx_str_width(const char *s);
void gfx_str_right(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg);
void gfx_bar(i32 x, i32 y, i32 w, i32 h, u32 bg, u32 fg, u32 pct);
void gfx_line(i32 x0, i32 y0, i32 x1, i32 y1, u32 color);
void gfx_triangle_fill(i32 x0, i32 y0, i32 x1, i32 y1, i32 x2, i32 y2, u32 c);
void gfx_str_bold(i32 x, i32 y, const char *s, u32 fg, u32 bg);

/* -- WM helpers ----------------------------------------------------------- */
rect_t wm_client_rect(window_t *w);

/* -- Mouse driver --------------------------------------------------------- */
void mouse_init(void);
bool mouse_present(void);                      /* a PS/2 mouse answered */
void mouse_update(mouse_t *m);
void mouse_peek(i32 *x, i32 *y);                /* where the pointer will be once the waiting events are read */
u64  mouse_take_oldest(void);                   /* TSC of the first event since the last call, 0 = none */
/* Game capture: while on, the pointer stays put and hidden and motion is
 * accumulated as raw deltas for mouse_take_relative(). */
void mouse_set_relative(bool on);
bool mouse_is_relative(void);
void mouse_take_relative(i32 *dx, i32 *dy, int *buttons);   /* buttons: 1 L, 2 R */
void mouse_draw_cursor(i32 x, i32 y);

/* -- Widget System -------------------------------------------------------- */
widget_t *widget_create(widget_type_t type, i32 x, i32 y, i32 w, i32 h);
void widget_add_child(widget_t *parent, widget_t *child);
void widget_destroy(widget_t *wi);   /* frees wi and its whole subtree */
void widget_update_abs_rect(widget_t *wi, i32 px, i32 py);
void widget_draw_recursive(widget_t *wi, gfx_buffer_t *target);
void layout_vbox(widget_t *parent, i32 padding, i32 gap);
void layout_hbox(widget_t *parent, i32 padding, i32 gap);

/* -- GFX & Theme ---------------------------------------------------------- */
void gfx_init(u32 *fb, u32 w, u32 h, u32 pitch);
void gfx_set_target(gfx_buffer_t *target);
/* Draw into t (a window's surface, or any buffer) with a clean clip, also in the
 * middle of a frame; gfx_target_end puts target, clip and frame box back. */
typedef struct {
    gfx_buffer_t *target;
    i32  clip[4], base[4], box[4], zoom[3];
    bool clip_on, base_on, box_on;
} gfx_ctx_t;
/* Everything drawn until gfx_zoom_end comes out s (Q16) times as large, around
 * (ox, oy), as sharp as at 1. Positions, sizes and gfx_get_clip stay the drawer's own. */
void gfx_zoom_begin(i32 ox, i32 oy, u32 s);
void gfx_zoom_end(void);
u32  gfx_zoom(void);                                     /* 65536: not enlarged */
u32  gfx_zoom_pause(void);                               /* real pixels for a moment ... */
void gfx_zoom_resume(u32 was);                           /* ... until this, with what pause returned */
i32  gfx_zoom_x64(i32 x);                                /* the real place of x, in 1/64 px */
void gfx_zoom_box(i32 *x, i32 *y, i32 *w, i32 *h);       /* the real pixels of a box */
/* src (alpha = coverage), sw x sh, fills the box. */
void gfx_blend_argb_box(i32 x, i32 y, i32 w, i32 h, const u32 *src, i32 sw, i32 sh);
void gfx_target_begin(gfx_buffer_t *t, gfx_ctx_t *saved);
void gfx_target_end(const gfx_ctx_t *saved);
void gfx_ctx_save(gfx_ctx_t *saved);                     /* as they are now, for a later gfx_target_end */
u32 gfx_getpixel(i32 x, i32 y);
void gfx_read_clipped(i32 x, i32 y, i32 w, i32 h, u32 *dst);
void gfx_present_now(rect_t a, rect_t b);
/* Copy a window's picture (stride in pixels) to (x, y) with rounded corners. */
void gfx_blit_surface(i32 x, i32 y, const u32 *src, i32 w, i32 h, u32 stride, i32 r);
/* The same at another size: the picture fills (x, y, w, h); pixel (x, y) samples
 * it at (u, v), Q16, with du per pixel. smooth: four samples per pixel. */
void gfx_blit_surface_scaled(i32 x, i32 y, i32 w, i32 h, const u32 *src, i32 sw, i32 sh, u32 stride,
                             i64 u, i64 v, u32 du, i32 r, bool smooth);
/* -- The spatial look (gui/frost.h, gui/shadow9.h). Screen only, not surfaces. -- */
const u32 *gfx_frost(void);                   /* the wallpaper, blurred, one pixel per screen pixel; NULL: none */
u32  gfx_frost_us(void);                      /* what the last blur took */
void gfx_frost_drop(void);                    /* blur it again when next asked for */
/* gfx_blit_surface_scaled with smooth corners, over `under` where it is see-through. */
void gfx_blit_window(i32 x, i32 y, i32 w, i32 h, const u32 *src, i32 sw, i32 sh, u32 stride,
                     i64 u, i64 v, u32 du, i32 r, bool smooth, const u32 *under, u8 alpha);
/* A panel of glass. False, with nothing drawn, when there is no glass to draw. */
bool gfx_glass_rect(i32 x, i32 y, i32 w, i32 h, i32 r, u32 tint, u8 alpha);
bool gfx_glass_ground(i32 x, i32 y, i32 w, i32 h, u32 tint, u8 alpha);
u32  gfx_frost_gen(void);
/* Turn what is already drawn there in one of the key colours into glass. */
void gfx_glass_keyed(i32 x, i32 y, i32 w, i32 h, const u32 key[4], u8 alpha);
/* t around body (x, y, w, h), zoom Q16. hollow: nothing under the body. */
void gfx_shadow9(i32 x, i32 y, i32 w, i32 h, i32 r, const shadow9_t *t, u32 zoom, u8 alpha, i32 dy, bool hollow);
void gfx_ring_blend(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, u8 alpha);
void gfx_blit(gfx_buffer_t *src, i32 dx, i32 dy);
/* Row-copy an ARGB image into the target, clipped to (clip_*) and the gfx clip. */
void gfx_blit_argb(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh,
                   i32 clip_x, i32 clip_y, i32 clip_w, i32 clip_h);
/* Copy target pixels (x,y,w,h) into dst; off-target pixels become 0. */
void gfx_snapshot_rect(i32 x, i32 y, i32 w, i32 h, u32 *dst);
/* gfx_shadow_soft_ex look, minus the pixels an opaque rounded body at
 * (x,y,w,h,r) covers -- use only when that body is drawn right after. */
void gfx_shadow_soft_hollow(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy);
/* Blit an ARGB image, skipping its rounded corners (radius r). */
void gfx_blit_argb_rounded(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh, i32 r);
void gfx_blend_mask(i32 x, i32 y, const u8 *mask, i32 w, i32 h, u32 color);
void gfx_blend_argb(i32 x, i32 y, const u32 *src, i32 w, i32 h);
/* A premultiplied ARGB picture over the target, stretched to dw x dh (smoothly) unless that is its size. */
void gfx_blend_premul(i32 x, i32 y, i32 dw, i32 dh, const u32 *src, i32 sw, i32 sh, u32 stride, bool opaque);
void gfx_blend_image(i32 x, i32 y, const u32 *src, i32 w, i32 h, u8 alpha);
void gfx_blit_argb_scaled(i32 cx, i32 cy, const u32 *src, i32 w, i32 h, u32 scale_q16, u8 alpha);
void gui_init(u32 *fb, u32 w, u32 h, u32 pitch);
void gui_run(void);

/* -- Navigation keys ------------------------------------------------------
 * The keyboard driver emits ANSI sequences (ESC [ A ...) for these keys; the
 * GUI loop collapses each sequence into one of these single-byte codes before
 * dispatch, so app key handlers never see a stray ESC. All are >= 0x80, i.e.
 * negative as a (signed) char, so "c >= 32 && c < 127" printable filters
 * ignore them automatically. Compare with (u8)c. */
#define KEY_NAV_UP     0x80
#define KEY_NAV_DOWN   0x81
#define KEY_NAV_RIGHT  0x82
#define KEY_NAV_LEFT   0x83
#define KEY_NAV_HOME   0x84
#define KEY_NAV_END    0x85
#define KEY_NAV_DELETE 0x7F   /* driver sends a bare DEL byte */
#define KEY_NAV_PGUP   0x86
#define KEY_NAV_PGDN   0x87
char gui_read_key(void);      /* keyboard_getchar() + sequence collapsing */

/* -- Launcher ------------------------------------------------------------- */
extern bool launcher_open;
void launcher_draw(mouse_t *m);
void launcher_crashed(void);                   /* CareShell died in it, maybe: closed, its picture made anew */
void overview_drop(void);
bool launcher_visible(void);     /* open, or still animating closed */
bool launcher_animating(void);
bool launcher_caret_tick(void);             /* caret phase flipped: field damaged, partial frame */
bool shelf_pip_rect(rect_t *out);          /* Pip's square in the Shelf */
bool shelf_bar_rect(rect_t *out);          /* the bar, for the heartbeat and hover damage */
bool shelf_popover_open(void);             /* a Flow menu, Panel or Pip popover is open */
void launcher_handle_key(char c);
void launcher_handle_mouse(mouse_t *m);

/* -- Universal Search overlay (gui/usearch_ui.c; Ctrl+Space / Super+Space) -- */
extern bool usearch_open;
void usearch_toggle(void);
bool usearch_visible(void);
void usearch_tick(void);         /* background file index, call once per frame */
void usearch_draw(mouse_t *m);
void usearch_handle_key(char c);
void usearch_handle_mouse(mouse_t *m);

/* -- Session actions (Lock / Log Out / Switch User) ------------------------ */
typedef enum { SESSION_ACT_NONE, SESSION_ACT_LOCK, SESSION_ACT_LOGOUT } session_action_t;
extern volatile session_action_t g_session_action;

/* -- App help aliases ----------------------------------------------------- */
void app_help_init(window_t *w);
void app_help_draw(window_t *w);
void app_help_key(window_t *w, char c);

/* -- NetMon tick ---------------------------------------------------------- */
void app_netmon_tick(window_t *w);

/* -- Click handlers ------------------------------------------------------- */
void app_files_click(window_t *w, i32 x, i32 y, mouse_t *m);
void app_calc_click(window_t *w, i32 x, i32 y);
void app_sysmon_click(window_t *w, i32 x, i32 y);
void app_browser_click(window_t *w, i32 x, i32 y);
void app_browser_scroll(window_t *w, i32 delta);
void app_browser_wheel(window_t *w, i32 x, i32 y, i32 delta);
void app_browser_hover(window_t *w, i32 x, i32 y);
void app_browser_tick(window_t *w);                  /* apply a finished background fetch */
void app_browser_close(window_t *w);                 /* release native page resources */
void app_browser_open_url(window_t *w, const char *url);
void browser_fetch_cancel(u32 owner);   /* apps/browser_fetch.c */
void app_terminal_scroll(window_t *w, i32 delta);   /* + = back in history */
void app_terminal_close(window_t *w);
void app_terminal_set_cwd(window_t *w, const char *path);   /* start a session in a folder */
void app_min_size(app_id_t app, i32 *w, i32 *h);   /* smallest usable window */
bool wm_on_current_desktop(const window_t *w);
bool wm_shown(const window_t *w);             /* to be seen: in the Flow in front */
void wm_set_flow(window_t *w, u32 d);         /* at the same place within the other Flow */
void wm_shift(window_t *w, i32 dx, i32 dy);
void wm_pin(window_t *w, bool on);            /* it stays in view, in every Flow */
void wm_switch_desktop(u32 d);          /* 0..wm_desktop_count()-1 */
u32  wm_desktop_count(void);
const char *wm_desktop_name(u32 d);
int  wm_desktop_new(void);               /* add a desktop and switch to it; -1 when full */
/* gui/taskbar.c: the same with its questions asked */
bool shell_flow_new(bool go);                 /* asks for a name; go: and be there */
void shell_flow_rename(u32 d);
void shell_flow_remove(u32 d);                /* its windows move next door */
bool wm_desktop_delete(u32 d);           /* its windows move to the neighbour */
void wm_desktop_rename(u32 d, const char *name);
void wm_desktop_move_window(window_t *w, u32 d);
void wm_desktops_load(void);             /* this user's ~/.flows */
/* Flows: a desktop with a name, an accent and a Focus switch (gui/flows.h). */
u32  wm_flow_accent(u32 d);              /* TK_AC_* */
void wm_flow_set_accent(u32 d, u32 accent);
bool wm_flow_focus(u32 d);               /* hold every notification while this Flow is in front */
void wm_flow_set_focus(u32 d, bool on);
bool wm_flow_follow(void);               /* "Accent follows the Flow" */
void wm_flow_set_follow(bool on);
bool wm_flow_can_add(void);              /* fewer than six */
u32  wm_flow_window_count(u32 d);
/* Shell preferences kept with the Flows. */
bool wm_pref_reduce_motion(void);
void wm_pref_set_reduce_motion(bool on);
bool wm_pref_ui_sounds(void);
void wm_pref_set_ui_sounds(bool on);
u32  wm_pref_care_key(void);             /* 0 Super, 1 Ctrl Space */
void wm_pref_set_care_key(u32 k);
/* Session file (~/.session): the windows each Flow holds. */
void wm_session_save(void);
u32  wm_session_restore(void);           /* at sign-in; returns how many windows came back */
u32  wm_session_signature(void);
void shell_recent_note(const char *path);   /* a file was opened: "Jump back in" (gui/launcher.c) */
void shell_sound(int which);             /* UI_SND_* (audio_mixer.h); gui/taskbar.c */
void wm_pointer(i32 *x, i32 *y);         /* last pointer position the window manager saw */
void wm_center(window_t *w);
void wm_tile_all(void);                  /* tile every window of this Flow */
void app_pkgmgr_click(window_t *w, i32 x, i32 y);
void app_paint_click(window_t *w, i32 x, i32 y, mouse_t *m);
void app_paint_release(window_t *w, i32 x, i32 y);   /* button up: commit the stroke or shape */
void app_paint_close(window_t *w);                   /* frees the canvas and undo history */

/* Photos (apps/app_photos.c) */
void app_photos_init(window_t *w);
void app_photos_draw(window_t *w);
void app_photos_key(window_t *w, char c);
void app_photos_click(window_t *w, i32 x, i32 y, mouse_t *m);
void app_photos_release(window_t *w, i32 x, i32 y);
void app_photos_close(window_t *w);
window_t *app_photos_open(const char *path);   /* NULL path = picture library */
void app_users_click(window_t *w, i32 x, i32 y);

/* -- System Sounds --------------------------------------------------------- */
void speaker_play(u32 freq);
void speaker_stop(void);
void speaker_beep(u32 freq, u32 ms);
void speaker_set_muted(bool muted);
bool speaker_muted(void);

extern gfx_buffer_t g_screen_buf;
extern gfx_buffer_t *g_target;
/* The target's own rectangle, and the address of pixel (x, y) in it. */
static inline i32 gfx_tx0(void) { return g_target->ox; }
static inline i32 gfx_ty0(void) { return g_target->oy; }
static inline i32 gfx_tx1(void) { return g_target->ox + (i32)g_target->w; }
static inline i32 gfx_ty1(void) { return g_target->oy + (i32)g_target->h; }
static inline u32 *gfx_tpx(i32 x, i32 y) {
    return g_target->pixels + (size_t)(u32)(y - g_target->oy) * (g_target->pitch / 4u) + (size_t)(u32)(x - g_target->ox);
}

/* -- CareHub / Activity Timeline / Theme Studio -------------------------- */
#include "theme_pkg.h"
#include "../kernel/timeline_core.h"
void theme_apply_custom(const theme_pkg_t *t);    /* recolour the active theme from a theme package */
void theme_custom_reset(void);                    /* back to the designed palette */
bool theme_custom_active(void);
void theme_custom_remember(const theme_pkg_t *t); /* kept in ~/.theme.ctheme, re-applied at sign-in */
void theme_custom_restore(void);

/* Activity Timeline (gui/timeline.c, apps/app_timeline.c) */
void timeline_load(void);                         /* at sign-in */
void timeline_save(void);
void timeline_note(u32 kind, const char *app, const char *text);   /* TL_* kinds; no-op unless recording */
void timeline_tick(void);                         /* prune + deferred save */
void app_timeline_init(window_t *w);
void app_timeline_draw(window_t *w);
void app_timeline_key(window_t *w, char c);
void app_timeline_click(window_t *w, i32 x, i32 y);

/* Theme Studio (apps/app_themestudio.c) */
void app_themestudio_init(window_t *w);
void app_themestudio_draw(window_t *w);
void app_themestudio_key(window_t *w, char c);
void app_themestudio_click(window_t *w, i32 x, i32 y);
void app_themestudio_open_pkg(const char *care_path);   /* load a theme package into the editor */

#endif /* GUI_H */
