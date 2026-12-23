/* CareOS gui/wl/wl_int.h -- what the compositor core's files share. */
#ifndef CAREOS_WL_INT_H
#define CAREOS_WL_INT_H
#include "wl_core.h"
#include "wl_proto.h"

#define WL_IN_MAX   131072u            /* a message (its length is 16 bits) and as much again */
#define WL_OUT_MAX  (1024u * 1024u)    /* waiting for a program that does not read */
#define WL_FDS_MAX  64u
#define WL_IDS_MAX  32768u
#define WL_DIM_MAX  16384
#define WL_MEM_MAX  (256u * 1024u * 1024u)   /* pictures, objects and regions of one program */
#define WL_MEM_ALL  (384u * 1024u * 1024u)   /* ... of all of them: half of CareOS's heap */
#define WL_DEPTH    16                 /* subsurfaces within subsurfaces */

typedef struct { u32 id; u8 iface, ver; u16 size; wl_client_t *c; } wl_obj_t;    /* every object begins with it */
typedef struct { u32 u; const char *s; wl_obj_t *o; void *fd; } wl_arg_t;

struct wl_client {
    void *io; bool dead; struct wl_client *next;
    wl_obj_t **tab; u32 cap, nobj;     /* by id */
    wl_obj_t **srv; u32 nsrv;          /* by id - 0xff000000: objects the server made */
    u8 *in; u32 inlen; bool behind;
    void *fds[WL_FDS_MAX]; u32 nfds;   /* came, not asked for yet */
    u8 *out; u32 outlen, outcap; void *ofds[WL_FDS_MAX]; u32 nofds;
    u64 mem;
    u32 ping, ping_ms; bool pinged;
};

typedef struct { u32 refs; void *fd; u32 size; } wl_poold_t;
typedef struct { wl_obj_t h; wl_poold_t *d; } wl_pool_t;
struct wl_buf;
typedef struct { u32 refs; wl_poold_t *pool; u32 off, stride; i32 w, h; bool alpha; struct wl_buf *obj; } wl_bufd_t;
typedef struct wl_buf { wl_obj_t h; wl_bufd_t *d; } wl_buf_t;
typedef struct wl_cb { wl_obj_t h; struct wl_cb *next; } wl_cb_t;
typedef struct { i32 x0, y0, x1, y1; bool add; } wl_rop_t;
typedef struct { u32 n, cap; wl_rop_t *op; } wl_rgnd_t;                /* the last rectangle a point lies in decides */
typedef struct { wl_obj_t h; wl_rgnd_t r; } wl_rgn_t;

typedef struct {                       /* what a commit takes over */
    bool has_buf, has_input, vp_src, vp_dst;
    wl_bufd_t *buf;
    i32 bx0, by0, bx1, by1;            /* damage in buffer pixels */
    i32 sx0, sy0, sx1, sy1;            /* damage in surface pixels */
    wl_cb_t *cbs;
    i32 scale, sx, sy, sw, sh, dw, dh; /* sx.. 24.8 fixed */
    wl_rgnd_t *input;                  /* NULL: everywhere */
} wl_st_t;

enum { ROLE_NONE, ROLE_TOP, ROLE_POPUP, ROLE_SUB, ROLE_CURSOR, ROLE_DRAG };
struct wl_xs; struct wl_vp;
typedef struct wl_surf {
    wl_obj_t h; u8 role;
    wl_st_t pend, cache; bool cached;
    u32 *px; i32 pw, ph; bool alpha;   /* our copy of its picture */
    i32 w, h_;                         /* logical size, 0 without a picture (h is the object) */
    i32 sx, sy, sw, sh; bool scaled;   /* the part of px shown, 24.8 fixed; scaled: not 1:1 */
    wl_rect_t fresh;                   /* what of it changed since its window was put together (w 0: nothing) */
    wl_cb_t *cbs; wl_rgnd_t *input;
    struct wl_surf *parent; struct wl_subs *sub;      /* as a subsurface */
    struct wl_surf **kids, **pkids; u32 nk, npk, ck, cpk;   /* bottom first, itself (NULL) among them; pkids: pending */
    struct wl_xs *xs; struct wl_vp *vp; struct wl_frac *frac;
    u32 told;                          /* the scale it was last asked to draw at, 120ths; 0: never */
} wl_surf_t;
typedef struct wl_frac { wl_obj_t h; wl_surf_t *s; } wl_frac_t;
typedef struct wl_subs { wl_obj_t h; wl_surf_t *s; i32 x, y, px, py; bool sync; } wl_subs_t;
typedef struct wl_vp { wl_obj_t h; wl_surf_t *s; } wl_vp_t;

typedef struct { wl_obj_t h; i32 w, hgt, ax, ay, aw, ah, ox, oy; u32 anchor, grav, adj; } wl_pos_t;
struct wl_tl; struct wl_pop;
typedef struct wl_xs {
    wl_obj_t h; wl_surf_t *s; struct wl_tl *tl; struct wl_pop *pop;
    bool configured, acked, geo_set, pgeo_set; u32 last, ack;
    wl_rect_t geo, pgeo;
    u32 *comp; i32 cw, ch; u32 cz; bool dirty, comp_opaque;      /* cz: comp's pixels, 120ths of a logical one */
    u64 laid;                          /* wl_surf_laid when comp was drawn */
    u64 dlaid;                         /* ... when the program's own picture was last shown as it is; 0: comp was */
    wl_rect_t news; bool news_all;     /* wl_top_news */
} wl_xs_t;
typedef struct wl_tl {
    wl_obj_t h; wl_top_t t; wl_xs_t *xs; struct wl_tl *next;
    bool mapped; u32 want; i32 vw, vh; i32 lim[4]; bool lim_set;
    u32 scale;                         /* 120ths, see wl_top_scale; 0: 1 */
    i32 cw, ch; u32 cst; bool settled, asked;      /* the last configure; the program drew after it; asked for one */
} wl_tl_t;
typedef struct wl_pop { wl_obj_t h; wl_xs_t *xs, *parent; wl_pos_t pos; wl_rect_t r; bool grab, over, shown; } wl_pop_t;

extern const wl_ops_t *wl_ops;
extern i32 wl_out_w, wl_out_h;
extern u32 wl_serial;

/* wl_core.c */
void *wl_make(wl_client_t *c, u32 id, u32 iface, u32 ver, u32 size);   /* NULL: the client is dead */
bool  wl_mem(wl_client_t *c, u64 n);                       /* n bytes more for it; false: too many */
void  wl_unmem(wl_client_t *c, u64 n);
void  wl_free(wl_obj_t *o);                                /* out of the table, id given back */
void  wl_destroy(wl_obj_t *o);                             /* whatever its kind does at its end, then wl_free */
void  wl_ev(wl_obj_t *o, u32 op, const char *sig, ...);    /* u: a word, s: string, a: u32 *, count; h: fd (taken) */
void  wl_err(wl_obj_t *o, u32 code, const char *text);
u32  *wl_pixels(wl_client_t *c, i32 w, i32 h);             /* NULL: too much (the client is dead) */
void  wl_pixels_free(wl_client_t *c, u32 *px, i32 w, i32 h);
void  wl_run_cbs(wl_cb_t **list, u32 ms);
/* wl_surface.c */
void  wl_surface_req(wl_surf_t *s, u32 op, wl_arg_t *a);
void  wl_surface_end(wl_surf_t *s);
void  wl_surface_init(wl_surf_t *s);
void  wl_subs_req(wl_subs_t *u, u32 op, wl_arg_t *a);
void  wl_subs_new(wl_obj_t *mgr, wl_arg_t *a);
void  wl_subs_end(wl_subs_t *u);
void  wl_vp_new(wl_obj_t *mgr, wl_arg_t *a);
void  wl_vp_req(wl_vp_t *v, u32 op, wl_arg_t *a);
void  wl_vp_end(wl_vp_t *v);
void  wl_buf_unref(wl_bufd_t *d);
void  wl_pool_unref(wl_poold_t *d);
wl_surf_t *wl_surf_root(wl_surf_t *s, i32 *ox, i32 *oy);   /* offset of s in it */
wl_surf_t *wl_surf_hit(wl_surf_t *s, i32 x, i32 y, i32 *lx, i32 *ly);
#define WL_ONE 120u                                        /* scales are 120ths */
i32   wl_at(i32 v, u32 z);                                 /* the pixel a logical position is at */
/* z pixels / 120 for a logical one: w, h and *in are pixels, x, y logical. */
void  wl_surf_draw(wl_surf_t *s, u32 *to, i32 w, i32 h, i32 x, i32 y, const wl_rect_t *in, u32 z);   /* only what lies in *in */
bool  wl_surf_dense(const wl_surf_t *s);                   /* a picture in it has more pixels than its size asks for */
void  wl_surf_scale(wl_surf_t *s, u32 z);                  /* ask it, and what is in it, to draw at that scale */
void  wl_frac_new(wl_obj_t *mgr, wl_arg_t *a);
void  wl_frac_end(wl_frac_t *f);
u64   wl_surf_laid(const wl_surf_t *s, i32 x, i32 y, u64 h);   /* a number for which surfaces it shows, where and how */
void  wl_surf_fresh(wl_surf_t *s, i32 x, i32 y, wl_rect_t *u); /* *u grows by what changed, which is forgotten */
void  wl_surf_frame(wl_surf_t *s, u32 ms);
bool  wl_role(wl_surf_t *s, u8 role, wl_obj_t *err, u32 code);
/* wl_xdg.c */
void  wl_xdg_req(wl_obj_t *o, u32 op, wl_arg_t *a);
void  wl_xdg_end(wl_obj_t *o);
void  wl_xdg_commit(wl_surf_t *s);                         /* s has a new state */
void  wl_xdg_dirty(wl_surf_t *root);
void  wl_xdg_unmap(wl_xs_t *x);
wl_tl_t *wl_xs_top(wl_xs_t *x, i32 *ox, i32 *oy);          /* the window x belongs to; where x lies in it */
wl_surf_t *wl_pop_focus(wl_tl_t *t);                       /* a menu of t that takes the keys */
wl_surf_t *wl_xdg_hit(wl_tl_t *t, i32 x, i32 y, i32 *lx, i32 *ly);
wl_client_t *wl_grab_client(void);
bool  wl_xs_view(wl_xs_t *x, wl_view_t *v);
extern wl_tl_t *wl_tops;
#define TL_OF(tp) ((wl_tl_t *)((u8 *)(tp) - offsetof(wl_tl_t, t)))
/* wl_seat.c */
void  wl_seat_req(wl_obj_t *o, u32 op, wl_arg_t *a);
void  wl_seat_bound(wl_obj_t *o);
void  wl_seat_end(wl_obj_t *o);
void  wl_seat_forget(wl_surf_t *s);
void  wl_seat_refocus(void);                               /* popups came or went */
void  wl_seat_top_gone(wl_tl_t *t);
bool  wl_seat_drags(wl_client_t *c);                       /* a button it was told of is down */
void  wl_seat_drag_taken(void);                            /* CareOS goes on with that drag */
void  wl_cursor_frame(wl_client_t *c, u32 ms);
#endif
