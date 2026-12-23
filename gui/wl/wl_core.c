/* CareOS gui/wl/wl_core.c -- wire format, object tables, globals, shared
 * memory. See wl_core.h. */
#define WL_PROTO_TABLES
#include "wl_int.h"
#include <stdarg.h>

const wl_ops_t *wl_ops;
i32 wl_out_w, wl_out_h;
u32 wl_serial;
static wl_client_t *s_clients;
static u64 s_mem;                                          /* of all clients */

static const struct { u8 iface, ver; } GLOBALS[] = {
    { WLI_wl_compositor, 6 }, { WLI_wl_subcompositor, 1 }, { WLI_wl_shm, 1 }, { WLI_wl_output, 4 }, { WLI_wl_seat, 8 },
    { WLI_wl_data_device_manager, 3 }, { WLI_xdg_wm_base, 6 }, { WLI_wp_viewporter, 1 }, { WLI_wp_cursor_shape_manager_v1, 1 },
    { WLI_zxdg_decoration_manager_v1, 1 }, { WLI_org_kde_kwin_server_decoration_manager, 1 }, { WLI_wp_fractional_scale_manager_v1, 1 },
};
#define NGLOBALS (sizeof GLOBALS / sizeof GLOBALS[0])

void wl_init(const wl_ops_t *ops, i32 w, i32 h) { wl_ops = ops; wl_out_w = w; wl_out_h = h; }

/* ── events ───────────────────────────────────────────────────────────────── */
static bool out_room(wl_client_t *c, u32 n) {
    if (c->outlen + n > WL_OUT_MAX) { c->dead = true; return false; }
    if (c->outlen + n > c->outcap) {
        u32 cap = c->outcap ? c->outcap : 4096;
        while (cap < c->outlen + n) cap *= 2;
        u8 *b = (u8 *)kmalloc(cap);
        if (!b) { c->dead = true; return false; }
        if (c->out) { kmemcpy(b, c->out, c->outlen); kfree(c->out); }
        c->out = b; c->outcap = cap;
    }
    return true;
}
static void evv(wl_client_t *c, u32 id, u32 op, const char *sig, va_list ap) {
    void *fd = 0;
    if (c->dead) { for (const char *s = sig; *s; s++) if (*s == 'h') wl_ops->fd_drop(va_arg(ap, void *)); else if (*s == 's') (void)va_arg(ap, const char *); else if (*s == 'a') { (void)va_arg(ap, const u32 *); (void)va_arg(ap, u32); } else (void)va_arg(ap, u32); return; }
    u32 start = c->outlen, n = start + 8;
    if (!out_room(c, 1024)) { return; }                     /* no event is longer: titles never go back out */
    for (const char *s = sig; *s; s++) {
        if (*s == 'h') { fd = va_arg(ap, void *); continue; }
        if (*s == 's') {
            const char *t = va_arg(ap, const char *);
            u32 l = (u32)kstrlen(t) + 1, pad = (l + 3) & ~3u;
            if (l > 512) { l = 1; pad = 4; t = ""; }
            kmemset(c->out + n, 0, 4 + pad); kmemcpy(c->out + n, &l, 4); kmemcpy(c->out + n + 4, t, l); n += 4 + pad;
        } else if (*s == 'a') {
            const u32 *w = va_arg(ap, const u32 *); u32 k = va_arg(ap, u32) * 4;
            kmemcpy(c->out + n, &k, 4); if (k) kmemcpy(c->out + n + 4, w, k); n += 4 + k;
        } else { u32 v = va_arg(ap, u32); kmemcpy(c->out + n, &v, 4); n += 4; }
    }
    u32 h[2] = { id, (n - start) << 16 | op };
    kmemcpy(c->out + start, h, 8);
    c->outlen = n;
    if (fd) { if (c->nofds < WL_FDS_MAX) c->ofds[c->nofds++] = fd; else { wl_ops->fd_drop(fd); c->dead = true; } }
}
static void ev_id(wl_client_t *c, u32 id, u32 op, const char *sig, ...) { va_list ap; va_start(ap, sig); evv(c, id, op, sig, ap); va_end(ap); }
void wl_ev(wl_obj_t *o, u32 op, const char *sig, ...) { va_list ap; va_start(ap, sig); evv(o->c, o->id, op, sig, ap); va_end(ap); }
static void err_id(wl_client_t *c, u32 id, u32 code, const char *text) {
    if (c->dead) return;
    ev_id(c, 1, EV_wl_display_error, "uus", id, code, text);
    c->dead = true;
}
void wl_err(wl_obj_t *o, u32 code, const char *text) { err_id(o->c, o->id, code, text); }

void wl_client_flush(wl_client_t *c) {
    while (c->outlen) {
        i64 r = wl_ops->send(c->io, c->out, c->outlen, c->ofds, c->nofds);
        if (r < 0) { c->dead = true; c->outlen = 0; }
        if (r <= 0) return;
        for (u32 i = 0; i < c->nofds; i++) wl_ops->fd_drop(c->ofds[i]);     /* they went with the first byte */
        c->nofds = 0;
        c->outlen -= (u32)r;
        for (u32 i = 0; i < c->outlen; i++) c->out[i] = c->out[i + (u32)r];
    }
}

/* ── objects ──────────────────────────────────────────────────────────────── */
static wl_obj_t *get(wl_client_t *c, u32 id) {
    if (id >= 0xff000000u) return id - 0xff000000u < c->nsrv ? c->srv[id - 0xff000000u] : 0;
    return id < c->cap ? c->tab[id] : 0;
}
static bool grow(wl_client_t *c, u32 id) {
    if (id < c->cap) return true;
    u32 cap = c->cap ? c->cap : 64;
    while (cap <= id) cap *= 2;
    wl_obj_t **t = (wl_obj_t **)kmalloc(cap * sizeof *t);
    if (!t) return false;
    kmemset(t, 0, cap * sizeof *t);
    if (c->tab) { kmemcpy(t, c->tab, c->cap * sizeof *t); kfree(c->tab); }
    c->tab = t; c->cap = cap;
    return true;
}
bool wl_mem(wl_client_t *c, u64 n) { if (c->mem + n > WL_MEM_MAX || s_mem + n > WL_MEM_ALL) return false; c->mem += n; s_mem += n; return true; }
void wl_unmem(wl_client_t *c, u64 n) { c->mem -= n; s_mem -= n; }
void *wl_make(wl_client_t *c, u32 id, u32 iface, u32 ver, u32 size) {
    if (c->dead) return 0;
    if (!id) {                                              /* one of the server's */
        u32 k = 0;
        while (k < c->nsrv && c->srv[k]) k++;
        if (k == c->nsrv) {
            wl_obj_t **t = k < 1024 ? (wl_obj_t **)kmalloc((k + 16) * sizeof *t) : 0;
            if (!t) { c->dead = true; return 0; }
            kmemset(t, 0, (k + 16) * sizeof *t);
            if (c->srv) { kmemcpy(t, c->srv, k * sizeof *t); kfree(c->srv); }
            c->srv = t; c->nsrv = k + 16;
        }
        id = 0xff000000u + k;
    }
    wl_obj_t *o = wl_mem(c, size) ? (wl_obj_t *)kmalloc(size) : 0;
    if (!o || (id < 0xff000000u && !grow(c, id))) { if (o) kfree(o); err_id(c, 1, 2, "out of memory"); return 0; }
    kmemset(o, 0, size);
    o->id = id; o->iface = (u8)iface; o->ver = (u8)ver; o->size = (u16)size; o->c = c;
    if (id >= 0xff000000u) c->srv[id - 0xff000000u] = o; else c->tab[id] = o;
    c->nobj++;
    return o;
}
void wl_free(wl_obj_t *o) {
    wl_client_t *c = o->c;
    if (o->id >= 0xff000000u) c->srv[o->id - 0xff000000u] = 0;
    else { c->tab[o->id] = 0; ev_id(c, 1, EV_wl_display_delete_id, "u", o->id); }
    c->nobj--; wl_unmem(c, o->size);
    kfree(o);
}
void wl_run_cbs(wl_cb_t **list, u32 ms) {
    while (*list) { wl_cb_t *k = *list; *list = k->next; wl_ev(&k->h, EV_wl_callback_done, "u", ms); wl_free(&k->h); }
}
u32 *wl_pixels(wl_client_t *c, i32 w, i32 h) {
    u64 n = (u64)(u32)w * (u32)h * 4;
    bool ok = w > 0 && h > 0 && w <= WL_DIM_MAX && h <= WL_DIM_MAX && wl_mem(c, n);
    u32 *p = ok ? (u32 *)kmalloc((u32)n) : 0;
    if (!p) { if (ok) wl_unmem(c, n); err_id(c, 1, 2, "out of memory"); }
    return p;
}
void wl_pixels_free(wl_client_t *c, u32 *px, i32 w, i32 h) { if (px) { wl_unmem(c, (u64)(u32)w * (u32)h * 4); kfree(px); } }

/* ── shared memory ────────────────────────────────────────────────────────── */
void wl_pool_unref(wl_poold_t *d) { if (--d->refs == 0) { wl_ops->fd_drop(d->fd); kfree(d); } }
void wl_buf_unref(wl_bufd_t *d) { if (--d->refs == 0) { wl_pool_unref(d->pool); kfree(d); } }
static void shm_req(wl_obj_t *o, u32 op, wl_arg_t *a) {
    if (op != REQ_wl_shm_create_pool) { wl_destroy(o); return; }
    i32 size = (i32)a[2].u;
    i64 have = wl_ops->fd_size(a[1].fd);
    wl_poold_t *d = size > 0 && have >= size ? (wl_poold_t *)kmalloc(sizeof *d) : 0;
    if (!d) { wl_ops->fd_drop(a[1].fd); wl_err(o, 2, "not a memory file of that size"); return; }
    d->refs = 1; d->fd = a[1].fd; d->size = (u32)size;
    wl_pool_t *p = (wl_pool_t *)wl_make(o->c, a[0].u, WLI_wl_shm_pool, o->ver, sizeof *p);
    if (p) p->d = d; else wl_pool_unref(d);
}
static void pool_req(wl_pool_t *p, u32 op, wl_arg_t *a) {
    if (op == REQ_wl_shm_pool_destroy) { wl_destroy(&p->h); return; }
    if (op == REQ_wl_shm_pool_resize) {
        i32 n = (i32)a[0].u;
        if (n < (i32)p->d->size) wl_err(&p->h, 1, "a pool only grows");
        else if (wl_ops->fd_size(p->d->fd) < n) wl_err(&p->h, 2, "the file is smaller");
        else p->d->size = (u32)n;
        return;
    }
    i32 off = (i32)a[1].u, w = (i32)a[2].u, h = (i32)a[3].u, st = (i32)a[4].u;
    if (a[5].u > 1) { wl_err(&p->h, 0, "a format that was not offered"); return; }
    if (off < 0 || w <= 0 || h <= 0 || w > WL_DIM_MAX || h > WL_DIM_MAX || st < w * 4 || (u64)off + (u64)st * (u32)h > p->d->size) { wl_err(&p->h, 1, "the buffer does not fit its pool"); return; }
    wl_bufd_t *d = (wl_bufd_t *)kmalloc(sizeof *d);
    wl_buf_t *b = d ? (wl_buf_t *)wl_make(p->h.c, a[0].u, WLI_wl_buffer, 1, sizeof *b) : 0;
    if (!b) { if (d) kfree(d); p->h.c->dead = true; return; }
    *d = (wl_bufd_t){ 1, p->d, (u32)off, (u32)st, w, h, a[5].u == 0, b };
    p->d->refs++; b->d = d;
}

/* ── globals ──────────────────────────────────────────────────────────────── */
static void output_info(wl_obj_t *o) {
    wl_ev(o, EV_wl_output_geometry, "uuuuussu", 0u, 0u, (u32)(wl_out_w * 254 / 960), (u32)(wl_out_h * 254 / 960), 0u, "CareOS", "Desktop", 0u);
    wl_ev(o, EV_wl_output_mode, "uuuu", 3u, (u32)wl_out_w, (u32)wl_out_h, 60000u);
    if (o->ver >= 2) wl_ev(o, EV_wl_output_scale, "u", 1u);
    if (o->ver >= 4) wl_ev(o, EV_wl_output_name, "s", "CAREOS-1");
    if (o->ver >= 2) wl_ev(o, EV_wl_output_done, "");
}
void wl_output_size(i32 w, i32 h) {
    if (w == wl_out_w && h == wl_out_h) return;
    wl_out_w = w; wl_out_h = h;
    for (wl_client_t *c = s_clients; c; c = c->next)
        for (u32 i = 0; i < c->cap; i++) if (c->tab[i] && c->tab[i]->iface == WLI_wl_output) output_info(c->tab[i]);
}
static void bind(wl_obj_t *reg, wl_arg_t *a) {
    u32 name = a[0].u - 1, ver = a[2].u;
    if (name >= NGLOBALS || !a[1].s || ver < 1 || ver > GLOBALS[name].ver) { wl_err(reg, 0, "no such global"); return; }
    const char *want = wl_ifaces[GLOBALS[name].iface].name;
    u32 n = (u32)kstrlen(want);
    if (kstrlen(a[1].s) != n || kstrncmp(a[1].s, want, n)) { wl_err(reg, 0, "that global is something else"); return; }
    wl_obj_t *o = (wl_obj_t *)wl_make(reg->c, a[3].u, GLOBALS[name].iface, ver, sizeof(wl_obj_t));
    if (!o) return;
    switch (o->iface) {
    case WLI_wl_shm: wl_ev(o, EV_wl_shm_format, "u", 0u); wl_ev(o, EV_wl_shm_format, "u", 1u); break;
    case WLI_wl_output: output_info(o); break;
    case WLI_wl_seat: wl_seat_bound(o); break;
    case WLI_org_kde_kwin_server_decoration_manager: wl_ev(o, 0, "u", 2u); break;
    }
}
static void region_req(wl_rgn_t *g, u32 op, wl_arg_t *a) {
    if (op == REQ_wl_region_destroy) { wl_destroy(&g->h); return; }
    i32 x = (i32)a[0].u, y = (i32)a[1].u, w = (i32)a[2].u, h = (i32)a[3].u;
    if (w <= 0 || h <= 0) return;
    if (g->r.n == g->r.cap) {
        u32 cap = g->r.cap ? g->r.cap * 2 : 8;
        wl_rop_t *n = cap <= 1024 && wl_mem(g->h.c, (cap - g->r.cap) * sizeof *n) ? (wl_rop_t *)kmalloc(cap * sizeof *n) : 0;
        if (!n) { err_id(g->h.c, 1, 2, "a region of too many parts"); return; }
        if (g->r.op) { kmemcpy(n, g->r.op, g->r.n * sizeof *n); kfree(g->r.op); }
        g->r.op = n; g->r.cap = cap;
    }
    i64 x1 = (i64)x + w, y1 = (i64)y + h;
    g->r.op[g->r.n++] = (wl_rop_t){ x, y, x1 > 0x7fffffff ? 0x7fffffff : (i32)x1, y1 > 0x7fffffff ? 0x7fffffff : (i32)y1, op == REQ_wl_region_add };
}

/* ── requests ─────────────────────────────────────────────────────────────── */
void wl_destroy(wl_obj_t *o) {
    switch (o->iface) {
    case WLI_wl_shm_pool: wl_pool_unref(((wl_pool_t *)o)->d); break;
    case WLI_wl_buffer: { wl_bufd_t *d = ((wl_buf_t *)o)->d; d->obj = 0; wl_buf_unref(d); break; }
    case WLI_wl_region: { wl_rgnd_t *r = &((wl_rgn_t *)o)->r; if (r->op) { wl_unmem(o->c, r->cap * sizeof *r->op); kfree(r->op); } break; }
    case WLI_wl_surface: wl_surface_end((wl_surf_t *)o); break;
    case WLI_wl_subsurface: wl_subs_end((wl_subs_t *)o); break;
    case WLI_wp_viewport: wl_vp_end((wl_vp_t *)o); break;
    case WLI_wp_fractional_scale_v1: wl_frac_end((wl_frac_t *)o); break;
    case WLI_xdg_surface: case WLI_xdg_toplevel: case WLI_xdg_popup: wl_xdg_end(o); break;
    case WLI_wl_pointer: case WLI_wl_keyboard: case WLI_wl_data_device: case WLI_wl_data_source: case WLI_wl_data_offer: wl_seat_end(o); break;
    }
    wl_free(o);
}
static void request(wl_obj_t *o, u32 op, wl_arg_t *a) {
    wl_client_t *c = o->c;
    switch (o->iface) {
    case WLI_wl_display:
        if (op == REQ_wl_display_sync) {
            wl_cb_t *k = (wl_cb_t *)wl_make(c, a[0].u, WLI_wl_callback, 1, sizeof *k), *l = k;
            if (k) wl_run_cbs(&l, wl_serial);
        } else {
            wl_obj_t *r = (wl_obj_t *)wl_make(c, a[0].u, WLI_wl_registry, 1, sizeof *r);
            for (u32 i = 0; r && i < NGLOBALS; i++) wl_ev(r, EV_wl_registry_global, "usu", i + 1, wl_ifaces[GLOBALS[i].iface].name, (u32)GLOBALS[i].ver);
        }
        break;
    case WLI_wl_registry: bind(o, a); break;
    case WLI_wl_compositor:
        if (op == REQ_wl_compositor_create_surface) { wl_surf_t *s = (wl_surf_t *)wl_make(c, a[0].u, WLI_wl_surface, o->ver, sizeof *s); if (s) wl_surface_init(s); }
        else wl_make(c, a[0].u, WLI_wl_region, 1, sizeof(wl_rgn_t));
        break;
    case WLI_wl_shm: shm_req(o, op, a); break;
    case WLI_wl_shm_pool: pool_req((wl_pool_t *)o, op, a); break;
    case WLI_wl_region: region_req((wl_rgn_t *)o, op, a); break;
    case WLI_wl_surface: wl_surface_req((wl_surf_t *)o, op, a); break;
    case WLI_wl_subcompositor: if (op) wl_subs_new(o, a); else wl_destroy(o); break;
    case WLI_wl_subsurface: wl_subs_req((wl_subs_t *)o, op, a); break;
    case WLI_wp_viewporter: if (op) wl_vp_new(o, a); else wl_destroy(o); break;
    case WLI_wp_viewport: wl_vp_req((wl_vp_t *)o, op, a); break;
    case WLI_xdg_wm_base: case WLI_xdg_positioner: case WLI_xdg_surface: case WLI_xdg_toplevel: case WLI_xdg_popup:
    case WLI_zxdg_decoration_manager_v1: case WLI_zxdg_toplevel_decoration_v1:
    case WLI_org_kde_kwin_server_decoration_manager: case WLI_org_kde_kwin_server_decoration: wl_xdg_req(o, op, a); break;
    case WLI_wp_fractional_scale_manager_v1: if (op) wl_frac_new(o, a); else wl_destroy(o); break;
    case WLI_wl_buffer: case WLI_wl_output: case WLI_wp_fractional_scale_v1: wl_destroy(o); break;              /* their only request */
    default: wl_seat_req(o, op, a); break;
    }
}

/* One whole message. */
static void message(wl_client_t *c, const u8 *b, u32 size) {
    u32 h[2]; kmemcpy(h, b, 8);
    wl_obj_t *o = get(c, h[0]);
    u32 op = h[1] & 0xffff, at = 8, n = 0;
    if (!o) { err_id(c, 1, 0, "no such object"); return; }
    const wl_iface_t *f = &wl_ifaces[o->iface];
    const char *sig = op < f->nreq ? f->req[op] : 0;
    u32 since = 1;
    if (sig && *sig >= '0' && *sig <= '9') since = (u32)(*sig++ - '0');
    if (!sig || since > o->ver) { err_id(c, 1, 1, "no such request"); return; }
    wl_arg_t a[12]; kmemset(a, 0, sizeof a);
    void *fd = 0; bool ok = true;
    for (; ok && *sig; sig++) {
        bool null_ok = *sig == '?';
        if (null_ok) sig++;
        wl_arg_t *g = &a[n++];
        if (*sig == 'h') {
            if (!c->nfds || fd) { ok = false; break; }
            fd = g->fd = c->fds[0];
            for (u32 i = 1; i < c->nfds; i++) c->fds[i - 1] = c->fds[i];
            c->nfds--;
            continue;
        }
        if (size - at < 4) { ok = false; break; }
        kmemcpy(&g->u, b + at, 4); at += 4;
        if (*sig == 's') {
            if (!g->u) { ok = null_ok; continue; }
            if (g->u > size - at || ((g->u + 3) & ~3u) > size - at || b[at + g->u - 1]) { ok = false; break; }
            g->s = (const char *)(b + at); at += (g->u + 3) & ~3u;
        } else if (*sig == 'o') { g->o = g->u ? get(c, g->u) : 0; ok = g->o || (null_ok && !g->u); }
        else if (*sig == 'n') ok = g->u && g->u < WL_IDS_MAX && !get(c, g->u);
    }
    if (!ok || at != size) { if (fd) wl_ops->fd_drop(fd); err_id(c, 1, 1, "wrong arguments"); return; }
    request(o, op, a);
}

/* What is there, until time is up; at least one message, and all of it if more is to come. */
static void parse(wl_client_t *c, bool all) {
    u32 at = 0;
    c->behind = false;
    while (!c->dead && c->inlen - at >= 8) {
        u32 w; kmemcpy(&w, c->in + at + 4, 4);
        u32 size = w >> 16;
        if (size < 8 || size % 4) { err_id(c, 1, 1, "a broken message"); break; }
        if (c->inlen - at < size) break;
        if (at && !all && wl_ops->late && wl_ops->late()) { c->behind = true; break; }
        message(c, c->in + at, size);
        at += size;
    }
    c->inlen -= at;
    for (u32 i = 0; at && i < c->inlen; i++) c->in[i] = c->in[at + i];
}
void wl_client_run(wl_client_t *c) { if (c->behind) parse(c, false); }
bool wl_client_behind(const wl_client_t *c) { return c->behind; }
void wl_client_input(wl_client_t *c, const u8 *b, u32 n, void **fds, u32 nfds) {
    for (u32 i = 0; i < nfds; i++) {
        if (!c->dead && c->nfds < WL_FDS_MAX) c->fds[c->nfds++] = fds[i];
        else { wl_ops->fd_drop(fds[i]); if (!c->dead) err_id(c, 1, 1, "too many descriptors"); }
    }
    while (n && !c->dead) {
        u32 k = WL_IN_MAX - c->inlen < n ? WL_IN_MAX - c->inlen : n;
        kmemcpy(c->in + c->inlen, b, k); c->inlen += k; b += k; n -= k;
        parse(c, n != 0);
    }
}

/* ── clients ──────────────────────────────────────────────────────────────── */
wl_client_t *wl_client_new(void *io) {
    wl_client_t *c = (wl_client_t *)kmalloc(sizeof *c);
    u8 *in = (u8 *)kmalloc(WL_IN_MAX);
    if (!c || !in) { if (c) kfree(c); if (in) kfree(in); return 0; }
    kmemset(c, 0, sizeof *c);
    c->io = io; c->in = in;
    if (!wl_make(c, 1, WLI_wl_display, 1, sizeof(wl_obj_t))) { if (c->tab) kfree(c->tab); if (c->out) kfree(c->out); kfree(in); kfree(c); return 0; }
    c->next = s_clients; s_clients = c;
    return c;
}
void wl_client_free(wl_client_t *c) {
    c->dead = true;                                           /* nothing is sent from here on */
    for (u32 round = 0; round < 3; round++)                   /* windows first; callbacks belong to surfaces */
        for (u32 i = 0; i < c->cap; i++) {
            wl_obj_t *o = c->tab[i];
            if (!o || (round == 0 && o->iface != WLI_xdg_toplevel && o->iface != WLI_xdg_popup) || (round == 1 && o->iface == WLI_wl_callback)) continue;
            wl_destroy(o);
        }
    for (u32 i = 0; i < c->nsrv; i++) if (c->srv[i]) wl_destroy(c->srv[i]);
    for (wl_client_t **p = &s_clients; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    for (u32 i = 0; i < c->nfds; i++) wl_ops->fd_drop(c->fds[i]);
    for (u32 i = 0; i < c->nofds; i++) wl_ops->fd_drop(c->ofds[i]);
    if (c->tab) kfree(c->tab);
    if (c->srv) kfree(c->srv);
    if (c->out) kfree(c->out);
    s_mem -= c->mem;                                          /* what a failed step left counted */
    kfree(c->in); kfree(c);
}
bool wl_client_dead(const wl_client_t *c) { return c->dead; }
bool wl_client_waiting(const wl_client_t *c) { return c->outlen != 0; }
void *wl_client_io(const wl_client_t *c) { return c->io; }
