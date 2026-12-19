/* gui/canvas.c -- the spatial canvas: where the desktop's camera looks. */
#include "theme.h"
#include "canvas.h"
#include "flight.h"
#include "perf.h"
#include "shellprefs.h"
#include "alttab.h"

#define CANVAS_REST_MS 100u          /* no new position for this long: the camera rests */

static bool s_on, s_moving, s_changed;
static u32 s_moved_ms;
static camera_t s_cam;
static flight_t s_fly;
static bool s_pan;
static i32 s_pan_x, s_pan_y;

bool canvas_on(void) { return s_on; }
bool canvas_moving(void) { return s_moving; }

const camera_t *canvas_camera(void) {
    static camera_t home;
    if (s_on && !wm_direct_active()) return &s_cam;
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
    bool c = s_changed;
    s_changed = false;
    return c;
}

void canvas_unzoom(void) {
    camera_t t = target();
    if (s_on && t.zoom != CAMERA_ONE) fly(t.x, t.y, CAMERA_ONE, wm_focused());
}
void canvas_show(const window_t *w) {
    if (!s_on || !w) return;
    rect_t r = w->animating ? w->target_rect : w->rect;
    fly((i64)(2 * r.x + r.w) * 32768,          /* the middle of what the Shelf leaves free */
        (i64)(2 * r.y + r.h + (i32)TASKBAR_H) * 32768, CAMERA_ONE, w);
}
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
    u32 uw = SCREEN_W - 120u, uh = SCREEN_H - (u32)TASKBAR_H - 120u;
    u32 zx = (u32)(((u64)uw << 16) / (u32)(x1 - x0)), zy = (u32)(((u64)uh << 16) / (u32)(y1 - y0));
    u32 z = zx < zy ? zx : zy;
    if (z > CAMERA_ONE) z = CAMERA_ONE;
    if (z < CAMERA_ZOOM_MIN) z = CAMERA_ZOOM_MIN;
    fly((i64)(x0 + x1) * 32768, (i64)(y0 + y1) * 32768 + ((i64)TASKBAR_H << 31) / z, z, NULL);
}
void canvas_next(int dir) {
    camera_box_t box[MAX_WINDOWS]; window_t *list[MAX_WINDOWS];
    window_t *f = wm_focused(); int n = 0, at = -1;
    if (!s_on) return;
    camera_t t = target();
    i32 x = (i32)(t.x >> 16), y = (i32)(t.y >> 16);
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w->active || w->minimized || !wm_on_current_desktop(w) ||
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
    if (!s_on || !w || w->fullscreen) return;
    camera_t t = target();
    rect_t r = w->animating ? w->target_rect : w->rect;
    camera_box_t b = camera_box(&t, r.x, r.y, r.w, r.h);
    i32 full = b.y1 - b.y0, sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - (i32)TASKBAR_H;
    i64 all = (i64)(b.x1 - b.x0) * full;
    if (b.x0 < 0) b.x0 = 0;
    if (b.y0 < 0) b.y0 = 0;
    if (b.x1 > sw) b.x1 = sw;
    if (b.y1 > uh) b.y1 = uh;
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
    rect_t bar;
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
    if (shelf_bar_rect(&bar) && rect_contains(bar, m->x, m->y)) return false;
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
void canvas_origin(i32 *x, i32 *y) {
    camera_t t = s_on && !wm_direct_active() ? target() : *canvas_camera(), *c = &t;
    *x = (i32)(c->x >> 16) - c->sw / 2; *y = (i32)(c->y >> 16) - c->sh / 2;
}

void canvas_enable(bool on) {
    if (on == s_on) return;
    if (on) camera_home(&s_cam, (i32)SCREEN_W, (i32)SCREEN_H);
    flight_stop(&s_fly);
    s_on = on; s_pan = s_moving = false; s_changed = true;
    if (!on) wm_bring_home();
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
