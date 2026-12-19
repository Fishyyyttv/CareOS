/* tests/host/test_flight.c -- the canvas's camera in motion. */
#include "flight.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q 65536.0
static camera_t cam(double x, double y, double z) {
    camera_t c; camera_home(&c, 1920, 1080);
    camera_set(&c, (i64)(x * Q), (i64)(y * Q), (u32)(z * Q + 0.5)); return c;
}
static double px(const camera_t *c, double wx) { return (wx - c->x / Q) * (c->zoom / Q) + c->sw / 2.0; }
static double py(const camera_t *c, double wy) { return (wy - c->y / Q) * (c->zoom / Q) + c->sh / 2.0; }
static double wx_at(const camera_t *c, double sx) { return (sx - c->sw / 2.0) / (c->zoom / Q) + c->x / Q; }
static double wy_at(const camera_t *c, double sy) { return (sy - c->sh / 2.0) / (c->zoom / Q) + c->y / Q; }
static bool same(const camera_t *a, const camera_t *b) { return a->x == b->x && a->y == b->y && a->zoom == b->zoom; }
static int settle(flight_t *f, camera_t *c, u32 dt) { int n = 0; while (flight_step(f, c, dt)) assert(++n < 100000); return n; }

static void at_rest_nothing_moves(void) {
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(960, 540, 1), was = c, t;
    assert(!flight_step(&f, &c, 16000) && same(&c, &was));
    flight_target(&f, &c, &t); assert(same(&t, &c));
}
static void lands_exactly_without_overshoot(void) {
    static const u32 DT[] = { 500, 4000, 16667, 33333, 200000 };
    for (unsigned d = 0; d < sizeof DT / sizeof *DT; d++) {
        flight_t f; memset(&f, 0, sizeof f);
        camera_t c = cam(100, 900, 1), to = cam(3100, -200, 1), t;
        double last = 100; int n = 0;
        flight_go(&f, &c, &to);
        flight_target(&f, &c, &t); assert(same(&t, &to));
        while (flight_step(&f, &c, DT[d])) {
            double x = c.x / Q; assert(x >= last - 0.001 && x <= 3100.001); last = x; assert(++n < 100000);
        }
        assert(same(&c, &to));
    }
}
static void same_speed_at_any_frame_rate(void) {
    static const u32 DT[] = { 4000, 8000, 16000, 32000 };
    double at[4];
    for (int d = 0; d < 4; d++) {
        flight_t f; memset(&f, 0, sizeof f);
        camera_t c = cam(0, 0, 1), to = cam(1000, 0, 1);
        flight_go(&f, &c, &to);
        for (u32 t = 0; t < 192000; t += DT[d]) flight_step(&f, &c, DT[d]);
        at[d] = c.x / Q;
    }
    for (int d = 1; d < 4; d++) assert(fabs(at[d] - at[0]) < 1.0);
    assert(at[0] > 550 && at[0] < 750);                       /* omega 12: 67 % after 192 ms */
}
static void in_and_out_take_equally_long(void) {
    flight_t f; memset(&f, 0, sizeof f);
    camera_t a = cam(0, 0, 1), b = cam(0, 0, 0.25), c = a;
    double in[40], out[40];
    flight_go(&f, &c, &b);
    for (int i = 0; i < 40; i++) { flight_step(&f, &c, 16000); out[i] = log2(c.zoom / Q); }
    c = b; flight_stop(&f); flight_go(&f, &c, &a);
    for (int i = 0; i < 40; i++) { flight_step(&f, &c, 16000); in[i] = log2(c.zoom / Q); }
    for (int i = 0; i < 40; i++) assert(fabs(out[i] + 2 + in[i]) < 0.001);
}
static void the_point_under_the_pointer_stays(void) {
    srand(5);
    for (int n = 0; n < 300; n++) {
        flight_t f; memset(&f, 0, sizeof f);
        camera_t c = cam(rand() % 9000 - 4500, rand() % 9000 - 4500, 0.2 + (rand() % 100) / 60.0), t;
        int sx = rand() % 1920, sy = rand() % 1080, dir = n & 1 ? 1 : -1;
        double wx = wx_at(&c, sx + 0.5), wy = wy_at(&c, sy + 0.5), z0 = c.zoom;
        flight_zoom(&f, &c, dir, sx, sy);
        for (int i = 0; i < 60; i++) {
            if (i == 3 || i == 7) flight_zoom(&f, &c, dir, sx, sy);               /* more notches on the way */
            flight_step(&f, &c, 16000);
            assert(fabs(px(&c, wx) - sx - 0.5) < 0.1 && fabs(py(&c, wy) - sy - 0.5) < 0.1);
        }
        settle(&f, &c, 16000);
        assert(fabs(px(&c, wx) - sx - 0.5) < 0.1 && fabs(py(&c, wy) - sy - 0.5) < 0.1);
        assert(dir > 0 ? c.zoom > z0 : c.zoom < z0);
        flight_target(&f, &c, &t); assert(same(&t, &c));
    }
}
static void zoom_steps_and_limits(void) {
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(960, 540, 1), t;
    flight_zoom(&f, &c, -FLIGHT_NOTCHES, 300, 300);
    flight_target(&f, &c, &t); assert(t.zoom == CAMERA_ONE / 2);
    settle(&f, &c, 16000); assert(c.zoom == CAMERA_ONE / 2);
    flight_zoom(&f, &c, -100, 300, 300); settle(&f, &c, 16000); assert(c.zoom == CAMERA_ZOOM_MIN);
    flight_zoom(&f, &c, -1, 300, 300);   assert(!flight_step(&f, &c, 16000));      /* already there */
    flight_zoom(&f, &c, 100, 300, 300);  settle(&f, &c, 16000); assert(c.zoom == CAMERA_ONE);       /* 100 % is always a stop */
    flight_zoom(&f, &c, 100, 300, 300);  settle(&f, &c, 16000); assert(c.zoom == CAMERA_ZOOM_MAX);
    c = cam(0, 0, 0.8);                                                            /* passing 100 % stops on it */
    flight_zoom(&f, &c, 1, 300, 300); settle(&f, &c, 16000); assert(c.zoom == CAMERA_ONE);
}
static void a_flight_is_straight_on_the_screen(void) {
    /* From the overview to a window near its edge: it comes to the middle and never swings away first. */
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(0, 0, 0.1), to = cam(8000, 3000, 1);
    double last = hypot(px(&c, 8000) - 960, py(&c, 3000) - 540), side0 = atan2(py(&c, 3000) - 540, px(&c, 8000) - 960);
    flight_go(&f, &c, &to);
    while (flight_step(&f, &c, 16000)) {
        double dx = px(&c, 8000) - 960, dy = py(&c, 3000) - 540, d = hypot(dx, dy);
        assert(d <= last + 0.05); last = d;
        if (d > 5) assert(fabs(atan2(dy, dx) - side0) < 0.01);
    }
    assert(same(&c, &to));
}
static void a_new_target_keeps_the_speed(void) {
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(0, 0, 0.3), a = cam(2000, 500, 1), b = cam(-1500, 900, 0.5);
    flight_go(&f, &c, &a);
    for (int i = 0; i < 25; i++) flight_step(&f, &c, 4000);
    camera_t p = c; flight_step(&f, &c, 1000); double vx = (c.x - p.x) / Q, vz = (double)c.zoom - p.zoom;
    p = c; flight_go(&f, &c, &b);
    assert(same(&p, &c));
    flight_step(&f, &c, 1000);
    assert(fabs((c.x - p.x) / Q - vx) < fabs(vx) * 0.1 && fabs((double)c.zoom - p.zoom - vz) < fabs(vz) * 0.1);
    settle(&f, &c, 16000); assert(same(&c, &b));
}
static void panning_follows_the_hand(void) {
    static const double Z[] = { 0.25, 1, 2 };
    for (int k = 0; k < 3; k++) {
        flight_t f; memset(&f, 0, sizeof f);
        camera_t c = cam(400, 300, Z[k]);
        double gx = wx_at(&c, 700), gy = wy_at(&c, 500);       /* the grabbed point ends under the hand */
        for (int i = 0; i < 20; i++) { flight_pan(&f, &c, 13, -7); flight_step(&f, &c, 16000); }
        assert(fabs(px(&c, gx) - 700 - 260) < 60);             /* close behind while it moves */
        settle(&f, &c, 16000);
        assert(fabs(px(&c, gx) - 700 - 260) < 0.1 && fabs(py(&c, gy) - 500 + 140) < 0.1);
    }
    /* Grabbing a flying camera stops the flight. */
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(0, 0, 0.2), to = cam(5000, 0, 1);
    flight_go(&f, &c, &to);
    for (int i = 0; i < 10; i++) flight_step(&f, &c, 16000);
    camera_t was = c; flight_pan(&f, &c, 10, 0); settle(&f, &c, 16000);
    assert(c.zoom == was.zoom && fabs((c.x - was.x) / Q + 10 / (was.zoom / Q)) < 0.1);
}
static void windows_glide(void) {
    glide_t g; memset(&g, 0, sizeof g);
    i32 e[4] = { 100, 100, 900, 700 }, to[4] = { 1100, 100, 1900, 700 }; int n = 0;
    while (glide_step(&g, e, to, GLIDE_DRAG, 16000)) { assert(e[2] - e[0] == 800 && e[1] == 100 && e[0] <= 1100); assert(++n < 200); }
    assert(!memcmp(e, to, sizeof e) && n < 20);
    assert(!glide_step(&g, e, to, GLIDE_DRAG, 16000));
    /* Put somewhere else by hand: it starts again from there. */
    to[0] = 0; to[2] = 800; glide_step(&g, e, to, GLIDE_DRAG, 16000);
    e[0] = 5000; e[2] = 5800; glide_step(&g, e, to, GLIDE_DRAG, 1000); assert(e[0] > 4900);
}
static int flight_frames(u32 omega) {
    flight_t f; memset(&f, 0, sizeof f);
    camera_t c = cam(0, 0, 1), to = cam(3000, 0, 1); int n = 0;
    flight_set_omega(omega); flight_go(&f, &c, &to);
    while (flight_step(&f, &c, 16000)) assert(++n < 5000);
    assert(c.x == to.x && c.zoom == to.zoom);
    return n;
}
static void the_spring_token_sets_the_pace(void) {
    int slow = flight_frames(6000), usual = flight_frames(12000), fast = flight_frames(24000);
    assert(slow > usual * 3 / 2 && usual > fast * 3 / 2);
    flight_set_omega(12000);
}
int main(void) {
    the_spring_token_sets_the_pace();
    at_rest_nothing_moves(); lands_exactly_without_overshoot(); same_speed_at_any_frame_rate();
    in_and_out_take_equally_long(); the_point_under_the_pointer_stays(); zoom_steps_and_limits();
    a_flight_is_straight_on_the_screen(); a_new_target_keeps_the_speed(); panning_follows_the_hand();
    windows_glide();
    return 0;
}
