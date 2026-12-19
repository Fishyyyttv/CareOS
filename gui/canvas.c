/* gui/canvas.c -- the spatial canvas: where the desktop's camera looks. */
#include "canvas.h"

#define CANVAS_REST_MS 100u          /* no new position for this long: the camera rests */

static bool s_on, s_moving, s_changed;
static u32 s_moved_ms;
static camera_t s_cam;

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

bool canvas_tick(void) {
    if (s_moving && timer_ms() - s_moved_ms >= CANVAS_REST_MS) settle();   /* drawn once more, at full quality */
    bool c = s_changed;
    s_changed = false;
    return c;
}

void canvas_unzoom(void) {
    if (!s_on || s_cam.zoom == CAMERA_ONE) return;
    canvas_look(s_cam.x, s_cam.y, CAMERA_ONE);
    settle();
}
void canvas_show(const window_t *w) {
    if (!s_on) return;
    canvas_look((i64)(2 * w->rect.x + w->rect.w) * 32768,          /* the middle of what the Shelf leaves free */
                (i64)(2 * w->rect.y + w->rect.h + (i32)TASKBAR_H) * 32768, CAMERA_ONE);
    settle();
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
    canvas_look((i64)(x0 + x1) * 32768, (i64)(y0 + y1) * 32768 + ((i64)TASKBAR_H << 31) / z, z);
    settle();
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
    const camera_t *c = canvas_camera();
    *x = (i32)(c->x >> 16) - c->sw / 2; *y = (i32)(c->y >> 16) - c->sh / 2;
}

void canvas_enable(bool on) {
    if (on == s_on) return;
    if (on) camera_home(&s_cam, (i32)SCREEN_W, (i32)SCREEN_H);
    s_on = on; s_moving = false; s_changed = true;
    if (!on) wm_bring_home();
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
        w->anim_from = rect_make(r.x + 20, r.y + 14, r.w - 40, r.h - 28);
        made++;
    }
    s_demo = rect_make(ox, oy, DEMO_COLS * DEMO_CW, (i32)((made + DEMO_COLS - 1) / DEMO_COLS) * DEMO_CH);
    return made;
}
