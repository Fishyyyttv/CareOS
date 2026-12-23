/* CareOS gui/wl/wl_core.h -- the Wayland compositor's core: wire format,
 * objects, surfaces, xdg-shell windows and popups, seat, clipboard. Pure: it
 * knows neither sockets nor CareOS windows; wl_ops_t is all it needs. Used by
 * gui/wl/wl_careos.c in the kernel and tests/host/wl_host.c on a PC.
 *
 * One task calls it. Clients are never trusted: a bad message ends its client
 * (wl_client_dead) and touches nobody else. Coordinates are logical pixels;
 * a window's are relative to its window geometry, i.e. without the shadow the
 * program may draw around itself. */
#ifndef CAREOS_WL_CORE_H
#define CAREOS_WL_CORE_H
#include "pure.h"

typedef struct wl_client wl_client_t;
typedef struct { i32 x, y, w, h; } wl_rect_t;
/* Premultiplied ARGB pixels, valid until the core is called again. */
typedef struct { const u32 *px; u32 stride; i32 w, h; bool opaque; i32 pw, ph; } wl_view_t;   /* stride in pixels; w, h logical, pw, ph pixels */

/* What wl_ops_t.top_changed reports. */
#define WL_CH_PICTURE 1u
#define WL_CH_SIZE    2u               /* its picture has a new size (view.w, view.h) */
#define WL_CH_TITLE   4u
#define WL_CH_LIMITS  8u
#define WL_CH_MAX     16u              /* it asks: maximize; answer with wl_top_configure */
#define WL_CH_UNMAX   32u
#define WL_CH_FULL    64u
#define WL_CH_UNFULL  128u
#define WL_CH_MIN     256u
#define WL_CH_MOVE    512u             /* it asks to be dragged with the button that is down */
#define WL_CH_RESIZE  1024u            /* ... to be resized by .edges: 1 top 2 bottom 4 left 8 right */

typedef struct wl_top {                /* a window */
    char  title[128], app_id[64];
    i32   min_w, min_h, max_w, max_h;  /* 0: no limit */
    u32   edges;
    struct wl_top *parent;             /* a dialog's window, or NULL */
    wl_client_t *client;
    void *win;                         /* the user's */
} wl_top_t;

#define WL_ST_ACTIVE 1u
#define WL_ST_MAX    2u
#define WL_ST_FULL   4u
#define WL_ST_RESIZE 8u

typedef struct {
    /* The connection: bytes taken (> 0), 0 when it is full, < 0 when it is gone.
     * The core drops the fds itself once the bytes were taken. */
    i64  (*send)(void *io, const u8 *b, u32 n, void **fds, u32 nfds);
    void (*fd_drop)(void *fd);
    i64  (*fd_size)(void *fd);                               /* < 0: not a file with a size */
    bool (*fd_read)(void *fd, u64 off, void *to, u32 n);     /* false: not all there */
    void *(*fd_text)(const char *s, u32 n);                  /* a new file holding s; NULL if none */
    void *(*clip_take)(void);                                /* the end a program writes its copied text into */
    void (*clip_give)(void *fd);                             /* write the clipboard's text into fd, then drop it */
    void (*top_new)(wl_top_t *);
    void (*top_gone)(wl_top_t *);
    void (*top_changed)(wl_top_t *, u32 what);
    void (*bounds)(wl_top_t *, wl_rect_t *r);                /* where its popups may be, in its coordinates */
    void (*popups_changed)(void);
    bool (*late)(void);                                      /* the time for this client is up; may be NULL */
    void (*fd_say)(void *fd, const char *s, u32 n);          /* write s into fd, then drop it */
} wl_ops_t;

void wl_init(const wl_ops_t *ops, i32 out_w, i32 out_h);
void wl_output_size(i32 w, i32 h);

/* ── clients ─────────────────────────────────────────────────────────────── */
wl_client_t *wl_client_new(void *io);
void wl_client_input(wl_client_t *c, const u8 *b, u32 n, void **fds, u32 nfds);   /* takes the fds */
bool wl_client_behind(const wl_client_t *c);   /* .late stopped it: give it no more, call wl_client_run */
void wl_client_run(wl_client_t *c);            /* go on with what it was given */
void wl_client_flush(wl_client_t *c);
bool wl_client_dead(const wl_client_t *c);     /* it broke the rules, or its connection is gone: free it */
void wl_client_free(wl_client_t *c);           /* its windows go first (top_gone) */
void *wl_client_io(const wl_client_t *c);
void wl_client_ping(wl_client_t *c, u32 ms);   /* "are you there?", unless one is unanswered */
u32  wl_client_silent(const wl_client_t *c, u32 ms);   /* so long it has not answered; 0: it has */
bool wl_client_waiting(const wl_client_t *c);  /* events that did not fit yet */

/* ── windows ─────────────────────────────────────────────────────────────── */
bool wl_top_view(wl_top_t *t, wl_view_t *v);
/* As wl_top_view, and where the picture changed since this was last asked (in its
 * pixels; w 0: nowhere). *all: anything may have, it is another picture. */
bool wl_top_news(wl_top_t *t, wl_view_t *v, wl_rect_t *r, bool *all);
void wl_top_configure(wl_top_t *t, i32 w, i32 h, u32 states);   /* only sent when it changes something */
bool wl_top_settled(wl_top_t *t);              /* its picture was drawn knowing the last configure */
/* Its window shows it scale / 120 times as large: the program is asked to draw that
 * many pixels, and views come with them once it does. Menus too. */
void wl_top_scale(wl_top_t *t, u32 scale);
void wl_top_adopt(wl_top_t *t);                /* the size it has now is the one it was told */
void wl_top_close(wl_top_t *t);
void wl_top_frame(wl_top_t *t, u32 ms);        /* it was shown: let it draw the next picture */
void wl_top_popups_done(wl_top_t *t);          /* close its menus */
u32  wl_popup_count(void);                     /* bottom first */
wl_top_t *wl_popup_get(u32 i, wl_rect_t *r, wl_view_t *v);      /* r in its window's coordinates */

/* ── seat ────────────────────────────────────────────────────────────────── */
bool wl_popup_hit(wl_top_t *t, i32 x, i32 y);                   /* a popup of t is there */
void wl_pointer_move(wl_top_t *t, i32 x, i32 y, u32 ms);        /* t NULL: over none of them */
void wl_pointer_button(u32 btn, bool down, u32 ms);             /* evdev: 0x110 left 0x111 right 0x112 middle */
void wl_pointer_wheel(i32 notches, bool sideways, u32 ms);      /* > 0: down, right */
bool wl_popup_grab(void);                                       /* a menu is open that an outside click closes */
void wl_popup_dismiss(void);
/* The pointer's look over a program: 0 the program gave none yet, 1 hidden,
 * 2 a picture (v, its hot spot), 3 a shape number of wp_cursor_shape_device_v1. */
u32  wl_cursor(wl_view_t *v, i32 *hx, i32 *hy, u32 *shape);
void wl_kbd_focus(wl_top_t *t);                                 /* NULL: none; keys held are let go */
void wl_key(u32 evdev, bool down, u32 ms);                      /* repeats and stray releases are dropped */
void wl_mods(u32 held, u32 locked);                             /* 1 shift 2 lock 4 ctrl 8 alt 64 super 128 altgr */
void wl_set_keymap(u32 layout);                                 /* KBD layout number, see wl_keymap.c */
const char *wl_keymap_text(u32 layout, u32 *len);               /* len with the final 0 */
void wl_clip_changed(bool has_text);                            /* CareOS's clipboard has other text now */
/* Something dragged by CareOS's own hand: files (their addresses, one to a line, each ended by \r\n) or text. */
void wl_drag_begin(bool files, const char *s, u32 n);
void wl_drag_move(wl_top_t *t, i32 x, i32 y, u32 ms);           /* t NULL: over none of them */
bool wl_drag_wanted(void);                                      /* the program under it would take it */
void wl_drag_end(bool drop);                                    /* let go here, or called off */
bool wl_drag_landing(void);                                     /* let go, and the program has not answered yet: call it off some time */
#endif
