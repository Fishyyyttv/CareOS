/* gui/camera.c -- the spatial canvas's camera (pure, fixed point, host-tested). */
#include "camera.h"

static i64 clamp(i64 v) { return v < -CAMERA_LIMIT ? -CAMERA_LIMIT : v > CAMERA_LIMIT ? CAMERA_LIMIT : v; }
static i64 floor_div(i64 a, i64 b) { i64 q = a / b; return a % b < 0 ? q - 1 : q; }

void camera_home(camera_t *c, i32 sw, i32 sh) {
    c->sw = sw; c->sh = sh; c->zoom = CAMERA_ONE;
    c->x = (i64)sw << 15; c->y = (i64)sh << 15;
}
bool camera_is_home(const camera_t *c) {
    return c->zoom == CAMERA_ONE && c->x == (i64)c->sw << 15 && c->y == (i64)c->sh << 15;
}
void camera_set(camera_t *c, i64 x, i64 y, u32 zoom) {
    c->x = clamp(x); c->y = clamp(y);
    c->zoom = zoom < CAMERA_ZOOM_MIN ? CAMERA_ZOOM_MIN : zoom > CAMERA_ZOOM_MAX ? CAMERA_ZOOM_MAX : zoom;
}

static i64 to_screen(i64 cam, u32 zoom, i32 size, i32 w) {
    return ((((i64)w * 65536 - cam) * zoom) >> 16) + ((i64)size << 15);
}
/* Q16 world position under Q16 screen position s. */
static i64 to_world(i64 cam, u32 zoom, i32 size, i64 s) {
    return floor_div((s - ((i64)size << 15)) * 65536, zoom) + cam;
}
i64 camera_sx(const camera_t *c, i32 wx) { return to_screen(c->x, c->zoom, c->sw, wx); }
i64 camera_sy(const camera_t *c, i32 wy) { return to_screen(c->y, c->zoom, c->sh, wy); }

static i32 whole(i64 s) { return (i32)((s + 32768) >> 16); }
camera_box_t camera_box(const camera_t *c, i32 wx, i32 wy, i32 w, i32 h) {
    camera_box_t b = { whole(camera_sx(c, wx)), whole(camera_sy(c, wy)),
                       whole(camera_sx(c, wx + w)), whole(camera_sy(c, wy + h)) };
    return b;
}
void camera_to_world(const camera_t *c, i32 sx, i32 sy, i32 *wx, i32 *wy) {
    *wx = (i32)(to_world(c->x, c->zoom, c->sw, (i64)sx * 65536 + 32768) >> 16);
    *wy = (i32)(to_world(c->y, c->zoom, c->sh, (i64)sy * 65536 + 32768) >> 16);
}

void camera_snap(camera_t *c, i32 wx, i32 wy) {
    const u32 near = CAMERA_ONE / 50u;
    if (c->zoom >= CAMERA_ONE - near && c->zoom <= CAMERA_ONE + near) c->zoom = CAMERA_ONE;
    i64 sx = camera_sx(c, wx), sy = camera_sy(c, wy);
    c->x += (sx - (i64)whole(sx) * 65536) * 65536 / (i64)c->zoom;
    c->y += (sy - (i64)whole(sy) * 65536) * 65536 / (i64)c->zoom;
}

u32 camera_mip_level(u32 zoom) {
    u32 l = 0;
    while (l < CAMERA_MIP_MAX && zoom <= CAMERA_ONE >> (l + 1)) l++;
    return l;
}
i64 camera_u(const camera_t *c, i32 wx, i32 sx, u32 level) {
    return ((to_world(c->x, c->zoom, c->sw, (i64)sx * 65536 + 32768) - (i64)wx * 65536) >> level) - 32768;
}
i64 camera_v(const camera_t *c, i32 wy, i32 sy, u32 level) {
    return ((to_world(c->y, c->zoom, c->sh, (i64)sy * 65536 + 32768) - (i64)wy * 65536) >> level) - 32768;
}
u32 camera_sample_step(const camera_t *c, u32 level) {
    return (u32)((((u64)1 << 32) / c->zoom) >> level);
}
