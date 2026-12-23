/* gui/canvas.c -- the spatial canvas: where the desktop's camera looks. */
#include "theme.h"
#include "canvas.h"
#include "flight.h"
#include "perf.h"
#include "shellprefs.h"
#include "alttab.h"
#include "flowmap.h"
#include "careshell.h"
#include "tokens.h"
#include "flows.h"
#include "ui.h"

#define CANVAS_REST_MS 100u          /* no new position for this long: the camera rests */

static bool s_on, s_moving, s_changed;
static u32 s_moved_ms;
static camera_t s_cam;
static flight_t s_fly;
static bool s_pan;
static i32 s_pan_x, s_pan_y;
static struct { bool set; i64 x, y; u32 zoom; } s_view[FLOW_MAX];      /* how each Flow was left */
#define NO_FLOW 0xFFu
static u32 s_flow = NO_FLOW;                                 /* the one the camera is in */
static camera_t s_last;                                      /* where it was when the pinned windows last followed */
static struct { u32 flow, zoom; i64 x, y; } s_back = { NO_FLOW, 0, 0, 0 };     /* before one looked at everything */

bool canvas_on(void) { return s_on; }
bool canvas_moving(void) { return s_moving; }

const camera_t *canvas_camera(void) {
    static camera_t home;
    if (s_on) return &s_cam;
    camera_home(&home, (i32)SCREEN_W, (i32)SCREEN_H);
    return &home;
}

void canvas_look(i64 x, i64 y, u32 zoom) {
    if (!s_on) return;
    flight_stop(&s_fly);
    camera_t was = s_cam;
    s_cam.sw = (i32)SCREEN_W; s_cam.sh = (i32)SCREEN_H;
    camera_set(&s_cam, x, y, zoom);
    if (was.x == s_cam.x && was.y == s_cam.y && was.zoom == s_cam.zoom) return;
    s_moving = s_changed = true;
    s_moved_ms = timer_ms();
}
static void settle(void) {
    const window_t *f = wm_focused();
    camera_snap(&s_cam, f ? f->rect.x : 0, f ? f->rect.y : 0);
    s_moving = false; s_changed = true;
}

/* Pinned windows keep their place on the screen. */
static void carry_pinned(const camera_t *was) {
    i32 dx = (i32)((s_cam.x + 32768) >> 16) - (i32)((was->x + 32768) >> 16), dy = (i32)((s_cam.y + 32768) >> 16) - (i32)((was->y + 32768) >> 16);
    if (!dx && !dy) return;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->active && w->pinned && !w->dragging && !w->fullscreen) wm_shift(w, dx, dy);
    }
}

static void carry(void) {
    if (s_on && s_last.sw) carry_pinned(&s_last);
    s_last = s_cam;
    if (!s_on) s_last.sw = 0;
}

/* Where the camera will be once it rests. */
static camera_t target(void) { camera_t t; flight_target(&s_fly, &s_cam, &t); return t; }

static void fly(i64 x, i64 y, u32 zoom, const window_t *on) {
    if (!s_on) return;
    s_cam.sw = (i32)SCREEN_W; s_cam.sh = (i32)SCREEN_H;
    camera_t to = s_cam;
    camera_set(&to, x, y, zoom);
    rect_t r = on ? (on->animating ? on->target_rect : on->rect) : rect_make(0, 0, 0, 0);
    camera_snap(&to, r.x, r.y);                     /* it lands on whole pixels, with no last nudge */
    if (motion_reduced()) { canvas_look(to.x, to.y, to.zoom); settle(); return; }
    if (!s_fly.on && to.x == s_cam.x && to.y == s_cam.y && to.zoom == s_cam.zoom) return;
    flight_go(&s_fly, &s_cam, &to);
    s_moving = true;
}

bool canvas_tick(void) {
    static u64 s_us;
    u64 us = perf_now_us(), dt = us - s_us;
    s_us = us;
    if (s_fly.on) {
        bool more = flight_step(&s_fly, &s_cam, dt > 1000000u ? 1000000u : (u32)dt);
        s_moving = s_changed = true; s_moved_ms = timer_ms();
        if (!more) settle();
    } else if (s_moving && timer_ms() - s_moved_ms >= CANVAS_REST_MS) settle();   /* drawn once more, at full quality */
    carry();
    bool c = s_changed;
    s_changed = false;
    return c;
}

void canvas_unzoom(void) {
    camera_t t = target();
    if (s_on && s_flow == g_current_desktop && t.zoom != CAMERA_ONE) fly(t.x, t.y, CAMERA_ONE, wm_focused());
}
/* The screen has another size: the corner of the view stays where it is, in every Flow. */
void canvas_screen_changed(void) {
    if (!s_on || !s_cam.sw) return;
    flight_stop(&s_fly);
    for (u32 i = 0; i < FLOW_MAX; i++) {
        if (!s_view[i].set) continue;
        s_view[i].x += ((i64)SCREEN_W - s_cam.sw) * 2147483648ll / s_view[i].zoom;
        s_view[i].y += ((i64)SCREEN_H - s_cam.sh) * 2147483648ll / s_view[i].zoom;
    }
    s_back.flow = NO_FLOW;
    i64 x = s_cam.x - (i64)s_cam.sw * 2147483648ll / s_cam.zoom, y = s_cam.y - (i64)s_cam.sh * 2147483648ll / s_cam.zoom;
    s_cam.sw = (i32)SCREEN_W; s_cam.sh = (i32)SCREEN_H;
    camera_set(&s_cam, x + (i64)s_cam.sw * 2147483648ll / s_cam.zoom, y + (i64)s_cam.sh * 2147483648ll / s_cam.zoom, s_cam.zoom);
    camera_snap(&s_cam, 0, 0);
    s_changed = true;
}
void canvas_show(const window_t *w) {
    if (!s_on || !w) return;
    rect_t r = w->animating ? w->target_rect : w->rect;
    rect_t f = w->fullscreen ? rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H) : shell_free();     /* the middle of what the bars leave free */
    fly((i64)(2 * r.x + r.w + (i32)SCREEN_W - 2 * f.x - f.w) * 32768,
        (i64)(2 * r.y + r.h + (i32)SCREEN_H - 2 * f.y - f.h) * 32768, CAMERA_ONE, w);
}
/* Looks at the box from (x0, y0) to (x1, y1), as close as it fits between the bars. */
static void look_at_box(i32 x0, i32 y0, i32 x1, i32 y1, i32 margin) {
    rect_t f = shell_free();
    u32 uw = (u32)(f.w - 2 * margin), uh = (u32)(f.h - 2 * margin);
    u32 zx = (u32)(((u64)uw << 16) / (u32)(x1 - x0)), zy = (u32)(((u64)uh << 16) / (u32)(y1 - y0));
    u32 z = zx < zy ? zx : zy;
    if (z > CAMERA_ONE) z = CAMERA_ONE;
    if (z < CAMERA_ZOOM_MIN) z = CAMERA_ZOOM_MIN;
    i64 ox = (i32)SCREEN_W - 2 * f.x - f.w, oy = (i32)SCREEN_H - 2 * f.y - f.h;       /* twice how far off the middle that is */
    fly((i64)(x0 + x1) * 32768 + ox * 2147483648ll / z, (i64)(y0 + y1) * 32768 + oy * 2147483648ll / z, z, NULL);
}
static bool same_look(const camera_t *a, const camera_t *b) {
    return kabs((i32)(a->zoom - b->zoom)) <= 600 && kabs((i32)((a->x - b->x) >> 16)) <= 8 && kabs((i32)((a->y - b->y) >> 16)) <= 8;
}
void canvas_see_all(void) {
    if (!s_on) return;
    camera_t was = target();
    if (wm_flow_window_count(g_current_desktop)) canvas_fit();
    else fly((i64)SCREEN_W * 32768, (i64)SCREEN_H * 32768, CAMERA_ONE, NULL);       /* nothing here: where it began */
    camera_t t = target();
    if (!same_look(&t, &was)) { s_back.flow = s_flow; s_back.x = was.x; s_back.y = was.y; s_back.zoom = was.zoom; return; }
    if (s_back.flow == s_flow) { fly(s_back.x, s_back.y, s_back.zoom, NULL); s_back.flow = NO_FLOW; }     /* it was all in view: back */
    else if (wm_focused()) canvas_show(wm_focused());
}
void canvas_tidy(void) {
    flowmap_box_t b[MAX_WINDOWS]; window_t *list[MAX_WINDOWS]; u32 n = 0;
    if (!s_on) return;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w->active || w->minimized || w->fullscreen || w->pinned || w->desktop != g_current_desktop ||
            w->anim_kind == WM_ANIM_CLOSE || w->anim_kind == WM_ANIM_MINIMIZE) continue;
        rect_t r = w->animating ? w->target_rect : w->rect;
        u32 at = n++;                                     /* in reading order, as they lie now */
        for (; at > 0; at--) {
            rect_t o = list[at - 1]->animating ? list[at - 1]->target_rect : list[at - 1]->rect;
            i32 row = r.y / 400 - o.y / 400;
            if (row > 0 || (row == 0 && r.x >= o.x)) break;
            list[at] = list[at - 1];
        }
        list[at] = w;
    }
    if (!n) { notify_push("Canvas", "There are no windows here to tidy up.", g_theme->ac); return; }
    for (u32 i = 0; i < n; i++) {
        rect_t r = list[i]->maximized || list[i]->snap ? list[i]->restore_rect : list[i]->animating ? list[i]->target_rect : list[i]->rect;
        b[i] = (flowmap_box_t){ 0, 0, r.w, r.h };
    }
    i32 w, h, ox, oy;
    rect_t f = shell_free();
    flowmap_tidy(b, n, 32, f.w, f.h, &w, &h);
    canvas_origin(&ox, &oy);                          /* around where one is */
    ox += f.x + (f.w - w) / 2; oy += f.y + (f.h - h) / 2;
    for (u32 i = 0; i < n; i++) {
        list[i]->maximized = false; list[i]->snap = 0;
        list[i]->target_rect = list[i]->restore_rect = rect_make(ox + b[i].x, oy + b[i].y, b[i].w, b[i].h);
        list[i]->animating = true;
    }
    look_at_box(ox, oy, ox + w, oy + h, 24);
}

/* How Flow `flow` was left, or how it starts. */
static void left_at(u32 flow, i64 *x, i64 *y, u32 *zoom) {
    if (flow < FLOW_MAX && s_view[flow].set) { *x = s_view[flow].x; *y = s_view[flow].y; *zoom = s_view[flow].zoom; return; }
    *x = (i64)SCREEN_W * 32768; *y = (i64)SCREEN_H * 32768; *zoom = CAMERA_ONE;
}
static void keep(void) {
    if (!s_on || s_flow >= FLOW_MAX) return;
    camera_t t = target();
    s_view[s_flow].set = true; s_view[s_flow].x = t.x; s_view[s_flow].y = t.y; s_view[s_flow].zoom = t.zoom;
}
void canvas_flow_enter(u32 flow) {
    if (!s_on || flow == s_flow) return;
    keep();
    s_flow = flow;
    i64 x, y; u32 zoom; left_at(flow, &x, &y, &zoom);
    flight_stop(&s_fly);
    s_cam.sw = (i32)SCREEN_W; s_cam.sh = (i32)SCREEN_H;
    camera_set(&s_cam, x, y, zoom);
    carry();
    s_pan = s_moving = false; s_changed = true;
}
void canvas_flow_removed(u32 flow) {
    keep();
    for (u32 i = flow; i + 1 < FLOW_MAX; i++) s_view[i] = s_view[i + 1];
    s_view[FLOW_MAX - 1].set = false;
    s_back.flow = NO_FLOW;
    if (s_flow == flow) s_flow = NO_FLOW; else if (s_flow != NO_FLOW && s_flow > flow) s_flow--;
}
void canvas_views_clear(void) { kmemset(s_view, 0, sizeof s_view); s_flow = s_back.flow = NO_FLOW; }
bool canvas_view_get(u32 flow, i32 *x, i32 *y, u32 *zoom) {
    if (!s_on || flow >= FLOW_MAX) return false;
    if (flow == s_flow) keep();
    if (!s_view[flow].set) return false;
    *x = (i32)(s_view[flow].x >> 16); *y = (i32)(s_view[flow].y >> 16); *zoom = s_view[flow].zoom;
    return true;
}
void canvas_view_set(u32 flow, i32 x, i32 y, u32 zoom) {
    if (flow >= FLOW_MAX) return;
    s_view[flow].set = true; s_view[flow].x = (i64)x << 16; s_view[flow].y = (i64)y << 16; s_view[flow].zoom = zoom;
}
void canvas_corner(u32 flow, i32 *x, i32 *y) {
    *x = *y = 0;
    if (!s_on) return;
    i64 cx, cy; u32 zoom;
    if (flow == s_flow) { camera_t t = target(); cx = t.x; cy = t.y; } else left_at(flow, &cx, &cy, &zoom);
    *x = (i32)(cx >> 16) - (i32)SCREEN_W / 2; *y = (i32)(cy >> 16) - (i32)SCREEN_H / 2;
}
void canvas_origin(i32 *x, i32 *y) { canvas_corner(g_current_desktop, x, y); }

void canvas_fit(void) {
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0; bool any = false;
    if (!s_on) return;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const window_t *w = wm_get_window(i);
        if (!w->active || w->minimized || !wm_on_current_desktop(w)) continue;
        rect_t r = w->animating ? w->target_rect : w->rect;
        if (!any || r.x < x0) x0 = r.x;
        if (!any || r.y < y0) y0 = r.y;
        if (!any || r.x + r.w > x1) x1 = r.x + r.w;
        if (!any || r.y + r.h > y1) y1 = r.y + r.h;
        any = true;
    }
    if (!any || x1 <= x0 || y1 <= y0) return;
    look_at_box(x0, y0, x1, y1, 36);
}
void canvas_next(int dir) {
    camera_box_t box[MAX_WINDOWS]; window_t *list[MAX_WINDOWS];
    window_t *f = wm_focused(); int n = 0, at = -1;
    if (!s_on) return;
    camera_t t = target();
    i32 x = (i32)(t.x >> 16), y = (i32)(t.y >> 16);
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w->active || w->minimized || (w->pinned && w != f) || !wm_shown(w) ||
            w->anim_kind == WM_ANIM_CLOSE || w->anim_kind == WM_ANIM_MINIMIZE) continue;
        rect_t r = w->animating ? w->target_rect : w->rect;
        box[n] = (camera_box_t){ r.x, r.y, r.x + r.w, r.y + r.h };
        if (w == f) { at = n; x = r.x + r.w / 2; y = r.y + r.h / 2; }
        list[n++] = w;
    }
    int k = camera_nearest(box, n, at, x, y, dir);
    if (k < 0) return;
    wm_focus(list[k]);
    canvas_show(list[k]);
}
void canvas_reveal(const window_t *w) {
    if (!s_on || !w) return;
    if (w->fullscreen) { canvas_show(w); return; }
    camera_t t = target();
    rect_t r = w->animating ? w->target_rect : w->rect;
    camera_box_t b = camera_box(&t, r.x, r.y, r.w, r.h);
    rect_t f = shell_free();
    i32 full = b.y1 - b.y0;
    i64 all = (i64)(b.x1 - b.x0) * full;
    if (b.x0 < f.x) b.x0 = f.x;
    if (b.y0 < f.y) b.y0 = f.y;
    if (b.x1 > f.x + f.w) b.x1 = f.x + f.w;
    if (b.y1 > f.y + f.h) b.y1 = f.y + f.h;
    i64 seen = b.x1 > b.x0 && b.y1 > b.y0 ? (i64)(b.x1 - b.x0) * (b.y1 - b.y0) : 0;
    if (t.zoom < CAMERA_ONE / 2 || seen * 3 < all * 2) canvas_show(w);       /* less than two thirds of it */
}
void canvas_zoom(i32 notches, i32 sx, i32 sy) {
    if (!s_on || !notches) return;
    s_cam.sw = (i32)SCREEN_W; s_cam.sh = (i32)SCREEN_H;
    flight_zoom(&s_fly, &s_cam, notches, sx, sy);
    if (motion_reduced()) { camera_t t = target(); canvas_look(t.x, t.y, t.zoom); settle(); }
}

bool canvas_panning(void) { return s_pan; }
bool canvas_handle_mouse(mouse_t *m, bool care) {
    if (!s_on || wm_direct_active()) { s_pan = false; return false; }
    if (s_pan) {
        if (m->x != s_pan_x || m->y != s_pan_y) {
            flight_pan(&s_fly, &s_cam, m->x - s_pan_x, m->y - s_pan_y);
            if (motion_reduced()) { camera_t t = target(); canvas_look(t.x, t.y, t.zoom); }
        }
        s_pan_x = m->x; s_pan_y = m->y;
        s_pan = m->middle || m->left;
        g_cursor_shape = CURSOR_MOVE;
        return true;
    }
    if (launcher_open || overview_visible() || shelf_popover_open() || alttab_active() || wm_busy() || wm_flyout_open()) return false;
    if (taskbar_contains(m->x, m->y)) return false;
    bool empty = !wm_pointer_owner(m->x, m->y);
    if (m->scroll_delta && (care || (empty && shellprefs_wheel_zooms()))) {
        canvas_zoom(-m->scroll_delta, m->x, m->y);       /* the drivers report wheel up as negative (gui/mouse.c) */
        return true;
    }
    if (m->middle_clicked || (m->left_clicked && care && empty)) {
        s_pan = true; s_pan_x = m->x; s_pan_y = m->y;
        g_cursor_shape = CURSOR_MOVE;
        return true;
    }
    return false;
}

void canvas_to_world(i32 *x, i32 *y) {
    if (s_on) camera_to_world(canvas_camera(), *x, *y, x, y);
}
rect_t canvas_rect(rect_t r) {
    if (!s_on) return r;
    camera_box_t b = camera_box(canvas_camera(), r.x, r.y, r.w, r.h);
    return rect_make(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
}
rect_t canvas_unrect(rect_t r) {
    if (!s_on) return r;
    i32 x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    canvas_to_world(&x0, &y0); canvas_to_world(&x1, &y1);
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}
void canvas_enable(bool on) {
    if (on == s_on) return;
    flight_stop(&s_fly);
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (w->active && w->pinned) wm_pin(w, false);
    }
    s_on = on; s_pan = s_moving = false; s_changed = true;
    if (on) {
        canvas_views_clear();
        s_last.sw = 0;
        canvas_flow_enter(g_current_desktop);
    } else wm_bring_home();
    gfx_desktop_cache_invalidate();
    theme_refresh();                                /* its colours may come from the wallpaper */
}

#define DEMO_COLS 5
#define DEMO_CW   1160
#define DEMO_CH   820
static rect_t s_demo;
void canvas_demo_center(i64 *x, i64 *y) {
    *x = (i64)(2 * s_demo.x + s_demo.w) * 32768; *y = (i64)(2 * s_demo.y + s_demo.h) * 32768;
}
u32 canvas_demo(u32 n) {
    static const struct { app_id_t app; const char *title; } A[] = {
        { APP_TERMINAL, "Terminal" }, { APP_FILES, "Files" }, { APP_NOTES, "Notes" }, { APP_PHOTOS, "Photos" },
        { APP_HELP, "Help" }, { APP_CALC, "Calculator" }, { APP_PAINT, "Sketch" } };
    i32 ox, oy; u32 made = 0;
    canvas_enable(true);
    canvas_origin(&ox, &oy);
    for (u32 i = 0; i < n; i++) {
        u32 k = i % (u32)(sizeof A / sizeof *A);
        window_t *w = wm_open_new(A[k].app, A[k].title, 0, 0, 1080, 740);
        if (!w) break;
        rect_t r = rect_make(ox + (i32)(i % DEMO_COLS) * DEMO_CW + 40, oy + (i32)(i / DEMO_COLS) * DEMO_CH + 40, 1080, 740);
        w->rect = w->restore_rect = w->target_rect = r;       /* the opening transition ends here */
        w->anim_from = rect_make(r.x + 43, r.y + 30, r.w - 86, r.h - 60);
        made++;
    }
    s_demo = rect_make(ox, oy, DEMO_COLS * DEMO_CW, (i32)((made + DEMO_COLS - 1) / DEMO_COLS) * DEMO_CH);
    return made;
}
