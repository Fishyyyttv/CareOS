/* careui/careui.h -- CareUI, the native widget toolkit for CareOS user-mode apps.
 *
 * Freestanding C11: no libc, no heap (every widget lives in the cu_ctx you
 * provide), no dependency on the kernel. It renders into an xRGB32 surface and
 * reads events from a backend callback, so it runs the same in a CareOS app,
 * a host test harness, or anything that can hand it pixels and events.
 *
 * Look: the same design tokens as the built-in apps (gui/theme.c dark/light
 * palettes, coral "care" accent, 8x12 Classic font, rounded controls).
 *
 * Widgets: label, button, text field, list, checkbox, slider, tabs, menu bar +
 * popup menus, scroll view, vbox/hbox layout containers, spacer.
 * Keyboard: Tab / Shift-Tab focus ring, Space/Enter activate, arrows on
 * list/slider/tabs, full text-field editing, Esc closes menus.
 *
 * Minimal use:
 *     static cu_ctx ui;                      // ~20 KB, put it in .bss
 *     cu_init(&ui, surface, cu_theme_dark());
 *     int col = cu_vbox(&ui, cu_root(&ui));
 *     cu_label(&ui, col, "Hello");
 *     int b = cu_button(&ui, col, "OK", CU_BTN_PRIMARY);
 *     cu_on_activate(&ui, b, on_ok, 0);
 *     cu_run(&ui, &backend);                 // or drive cu_layout/draw/dispatch
 *
 * Build for CareOS apps with -ffreestanding -nostdlib; careui.c supplies
 * memcpy/memset/memmove fallbacks unless CAREUI_NO_MEMFUNCS is defined.
 */
#ifndef CAREUI_H
#define CAREUI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAREUI_VERSION 1

/* ---- limits ------------------------------------------------------------- */
#define CU_MAX_WIDGETS   128
#define CU_MAX_MENUS     16
#define CU_NONE          (-1)

/* ---- geometry / surface ------------------------------------------------- */
typedef struct { int x, y, w, h; } cu_rect;

typedef struct {
    uint32_t *px;          /* 0x00RRGGBB */
    int w, h;
    int stride;            /* in pixels */
} cu_surface;

/* ---- theme -------------------------------------------------------------- */
typedef struct {
    uint32_t ground, surface, surface2, raised, track, border;
    uint32_t text, dim, muted;
    uint32_t primary, on_primary, accent, selection, hover;
    uint32_t input_bg, success, warning, error;
    int      is_dark;
} cu_theme;

const cu_theme *cu_theme_dark(void);    /* same values as gui/theme.c */
const cu_theme *cu_theme_light(void);

/* ---- events ------------------------------------------------------------- */
typedef enum {
    CU_EV_NONE = 0,
    CU_EV_KEY,            /* key, ch, mods */
    CU_EV_MOUSE_MOVE,     /* x, y */
    CU_EV_MOUSE_DOWN,     /* x, y, button (1 left, 2 right, 3 middle) */
    CU_EV_MOUSE_UP,
    CU_EV_WHEEL,          /* x, y, dy (+ = scroll down, in rows) */
    CU_EV_TICK,           /* now_ms in `ms` (caret blink, double click) */
    CU_EV_QUIT,           /* window close / lifecycle quit request */
    CU_EV_PAUSE,          /* lifecycle: app moved to PAUSED */
    CU_EV_RESUME,         /* lifecycle: app resumed */
    CU_EV_THEME           /* theme changed: key = 1 dark, 0 light */
} cu_event_type;

enum {
    CU_KEY_BACKSPACE = 8, CU_KEY_TAB = 9, CU_KEY_ENTER = 13, CU_KEY_ESC = 27, CU_KEY_SPACE = 32,
    CU_KEY_LEFT = 0x100, CU_KEY_RIGHT, CU_KEY_UP, CU_KEY_DOWN, CU_KEY_HOME, CU_KEY_END,
    CU_KEY_DELETE, CU_KEY_PGUP, CU_KEY_PGDN
};
enum { CU_MOD_SHIFT = 1, CU_MOD_CTRL = 2, CU_MOD_ALT = 4 };

typedef struct {
    int      type;
    int      key;         /* CU_KEY_* or ASCII for printable keys */
    int      ch;          /* printable character (32..126) or 0 */
    int      mods;
    int      x, y, button, dy;
    uint32_t ms;
} cu_event;

/* ---- widgets ------------------------------------------------------------ */
typedef enum {
    CU_VBOX = 1, CU_HBOX, CU_LABEL, CU_BUTTON, CU_TEXTFIELD, CU_LIST, CU_CHECKBOX,
    CU_SLIDER, CU_TABS, CU_MENUBAR, CU_SCROLL, CU_SPACER
} cu_kind;

enum {                       /* widget flags */
    CU_HIDDEN    = 1u << 0,
    CU_DISABLED  = 1u << 1,
    CU_NOFILL    = 1u << 2,  /* keep preferred size across the container's cross axis */
    CU_FOCUSABLE = 1u << 3,  /* set by the constructors that take focus */
    CU_PASSWORD  = 1u << 4   /* text field shows bullets */
};
typedef enum { CU_BTN_PRIMARY = 0, CU_BTN_SECONDARY, CU_BTN_GHOST, CU_BTN_DANGER } cu_button_kind;
typedef enum { CU_LABEL_NORMAL = 0, CU_LABEL_DIM, CU_LABEL_HEADING } cu_label_style;

struct cu_ctx;
typedef void (*cu_cb)(struct cu_ctx *ui, int widget, void *ud);

typedef struct {
    uint8_t  kind, flags, style, pad, gap;
    int8_t   weight;                      /* >0: share of spare space on the main axis */
    int16_t  parent, first, last, next;
    cu_rect  r;                           /* laid out, in surface coordinates */
    int16_t  min_w, min_h;
    const char *text;
    const char *const *items;             /* list rows, tab labels, menubar titles */
    char    *buf;                         /* text field storage (caller-owned) */
    int      cap, len, cursor;
    int      value, vmin, vmax, step;     /* slider, checkbox(value 0/1) */
    int      sel, count, scroll, aux;     /* list/tabs selection; scroll offset; aux = content height / menu item */
    cu_cb    on_change, on_activate;
    void    *ud;
} cu_widget;

typedef struct {
    int bar;                              /* owning menubar widget */
    const char *title;
    const char *const *items;
    int n;
} cu_menudef;

/* ---- backend / event loop ------------------------------------------------ */
typedef struct {
    /* Wait up to wait_ms for an event. Return 1 and fill *ev, or 0 on timeout. */
    int  (*poll)(cu_event *ev, unsigned wait_ms, void *ud);
    /* The frame is ready in the surface: copy/flip it to the screen. */
    void (*present)(const cu_surface *s, void *ud);
    unsigned (*now_ms)(void *ud);         /* optional; TICK events use it */
    void *ud;
} cu_backend;

typedef struct cu_ctx {
    cu_surface  surf;
    const cu_theme *theme;
    cu_rect     clip;
    cu_widget   w[CU_MAX_WIDGETS];
    int         nw;
    cu_menudef  menus[CU_MAX_MENUS];
    int         nmenus;
    int         focus, hover, pressed, captured;
    int         dirty, quit, paused, blink;
    uint32_t    now;
    uint32_t    last_click_ms; int last_click_widget, last_click_row;
    /* popup menu */
    struct {
        int active, x, y, w, h, hot, n;
        const char *const *items;
        int bar, menu;                    /* owner menubar menu (-1 for free popups) */
        void (*cb)(struct cu_ctx *, int item, void *);
        void *ud;
    } popup;
    int (*on_quit)(struct cu_ctx *ui, void *ud);   /* return 0 to veto the quit */
    void *on_quit_ud;
    int         open_menu;                /* menubar menu index whose popup is open, or -1 */
} cu_ctx;

/* ---- setup -------------------------------------------------------------- */
void cu_init(cu_ctx *ui, cu_surface surface, const cu_theme *theme);
void cu_resize(cu_ctx *ui, cu_surface surface);
void cu_set_theme(cu_ctx *ui, const cu_theme *theme);
int  cu_root(cu_ctx *ui);                    /* the implicit vbox that fills the surface */

/* ---- constructors (return a widget id, or CU_NONE when the pool is full) -- */
int cu_vbox(cu_ctx *ui, int parent);
int cu_hbox(cu_ctx *ui, int parent);
int cu_spacer(cu_ctx *ui, int parent);       /* weight 1 */
int cu_label(cu_ctx *ui, int parent, const char *text);
int cu_button(cu_ctx *ui, int parent, const char *text, cu_button_kind kind);
int cu_textfield(cu_ctx *ui, int parent, char *buf, int cap);   /* buf is NUL-terminated, edited in place */
int cu_checkbox(cu_ctx *ui, int parent, const char *text, int checked);
int cu_slider(cu_ctx *ui, int parent, int vmin, int vmax, int value);
int cu_list(cu_ctx *ui, int parent, const char *const *items, int count);
int cu_tabs(cu_ctx *ui, int parent, const char *const *labels, int count); /* children = pages, in order */
int cu_menubar(cu_ctx *ui, int parent);
int cu_menubar_add(cu_ctx *ui, int bar, const char *title, const char *const *items, int n);
int cu_scroll(cu_ctx *ui, int parent);       /* one child; scrolls vertically */

/* ---- properties ----------------------------------------------------------- */
void cu_on_change(cu_ctx *ui, int id, cu_cb cb, void *ud);
void cu_on_activate(cu_ctx *ui, int id, cu_cb cb, void *ud);   /* button click, Enter, list double-click, menu pick */
void cu_on_quit(cu_ctx *ui, int (*cb)(cu_ctx *, void *), void *ud);
void cu_set_size(cu_ctx *ui, int id, int min_w, int min_h);
void cu_set_weight(cu_ctx *ui, int id, int weight);
void cu_set_padding(cu_ctx *ui, int id, int pad, int gap);
void cu_set_flags(cu_ctx *ui, int id, unsigned set, unsigned clear);
void cu_set_style(cu_ctx *ui, int id, int style);
void cu_set_text(cu_ctx *ui, int id, const char *text);        /* label / button / checkbox text (pointer kept) */
void cu_set_items(cu_ctx *ui, int id, const char *const *items, int count);
void cu_set_value(cu_ctx *ui, int id, int value);              /* slider/checkbox value, list/tab selection */
int  cu_get_value(const cu_ctx *ui, int id);
const char *cu_get_text(const cu_ctx *ui, int id);             /* text field contents */
void cu_set_enabled(cu_ctx *ui, int id, int enabled);
void cu_set_visible(cu_ctx *ui, int id, int visible);
int  cu_menu_picked(const cu_ctx *ui, int bar, int *item);     /* last pick: returns menu idx, item via *item */

/* ---- focus / popups ------------------------------------------------------- */
void cu_focus(cu_ctx *ui, int id);
int  cu_focus_get(const cu_ctx *ui);
void cu_focus_next(cu_ctx *ui, int dir);                       /* +1 / -1 */
void cu_popup(cu_ctx *ui, const char *const *items, int n, int x, int y,
              void (*cb)(cu_ctx *, int item, void *), void *ud);   /* context menu */
void cu_popup_close(cu_ctx *ui);

/* ---- frame ---------------------------------------------------------------- */
void cu_layout(cu_ctx *ui);                  /* arrange against the surface */
void cu_draw(cu_ctx *ui);                    /* lay out if needed, paint the whole UI */
int  cu_dispatch(cu_ctx *ui, const cu_event *ev);   /* 1 if the event changed or used something */
void cu_run(cu_ctx *ui, const cu_backend *be);      /* blocking loop until quit */
void cu_quit(cu_ctx *ui);

/* ---- drawing primitives (for custom widgets / the host harness) ----------- */
void cu_fill(cu_ctx *ui, cu_rect r, uint32_t color);
void cu_blend(cu_ctx *ui, cu_rect r, uint32_t color, int alpha);
void cu_rrect(cu_ctx *ui, cu_rect r, int radius, uint32_t color);
void cu_rrect_border(cu_ctx *ui, cu_rect r, int radius, uint32_t fill, uint32_t border);
void cu_text(cu_ctx *ui, int x, int y, const char *s, uint32_t color);
int  cu_text_w(const char *s);               /* pixels */
#define CU_FONT_W 8
#define CU_FONT_H 12
uint32_t cu_mix(uint32_t a, uint32_t b, int t);   /* t 0..255: a -> b */

#ifdef __cplusplus
}
#endif
#endif
