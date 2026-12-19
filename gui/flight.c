/* gui/flight.c -- the canvas's camera in motion; see flight.h. Built with SSE2. */
#include "flight.h"

#define Q        65536.0
#define LN2      0.69314718055994530942
static double s_go = 12.0;                  /* 1/s: flights and zooming (the token anim.spring_omega) */
#define OMEGA_PAN 40.0                       /* the world under the hand */
#define SLICE_US 4200u                       /* steps of a quarter frame, so every frame rate moves alike */

static double absd(double v) { return v < 0 ? -v : v; }

/* log2 and 2^n: no maths library in the kernel. Good to about 1e-12. */
static double lb(double v) {
    int e = 0;
    while (v >= 1.5) { v *= 0.5; e++; }
    while (v < 0.75) { v *= 2; e--; }
    double t = (v - 1) / (v + 1), t2 = t * t, p = t, s = 0;
    for (int k = 1; k < 24; k += 2) { s += p / k; p *= t2; }
    return e + 2 * s / LN2;
}
static double ex(double n) {
    double m = 1, s = 1, p = 1;
    while (n > 0.5) { n -= 1; m *= 2; }
    while (n < -0.5) { n += 1; m *= 0.5; }
    for (int k = 1; k < 14; k++) { p *= n * LN2 / k; s += p; }
    return m * s;
}

/* Critically damped, implicit: stable however long the step, and no overshoot. */
static void spring(flight_axis_t *a, double omega, double dt) {
    double f = 1 + 2 * dt * omega, hoo = dt * omega * omega, hhoo = dt * hoo, det = 1 / (f + hhoo);
    double x = (f * a->x + dt * a->v + hhoo * a->to) * det;
    a->v = (a->v + hoo * (a->to - a->x)) * det;
    a->x = x;
}
static u32 slices(u32 *dt_us) {
    if (*dt_us > FLIGHT_DT_MAX_US) *dt_us = FLIGHT_DT_MAX_US;
    return (*dt_us + SLICE_US - 1) / SLICE_US;
}

static i64 q(double v) { v *= Q; return (i64)(v < 0 ? v - 0.5 : v + 0.5); }
static double zoom_of(const camera_t *c) { return c->zoom / Q; }

static void begin(flight_t *f, const camera_t *now) {
    if (f->on) return;
    kmemset(f, 0, sizeof *f);
    f->lz.x = f->lz.to = lb(zoom_of(now));
    f->wx = now->x / Q; f->wy = now->y / Q;
    f->hold = s_go;
    f->on = true;
}
/* Where the path leads once the zoom has arrived. */
static void find_target(flight_t *f, const camera_t *now) {
    double z = ex(f->lz.to);
    u32 zoom = (u32)(z * Q + 0.5);
    f->to = *now;
    camera_set(&f->to, q(f->wx - f->ax / z + f->ox.to), q(f->wy - f->ay / z + f->oy.to), zoom);
}

void flight_set_omega(u32 milli) { s_go = (milli < 1000 ? 1000 : milli > 60000 ? 60000 : milli) / 1000.0; }
void flight_stop(flight_t *f) { f->on = false; }

void flight_go(flight_t *f, const camera_t *now, const camera_t *to) {
    begin(f, now);
    double z = zoom_of(now), zt = zoom_of(to), x = now->x / Q, y = now->y / Q, xt = to->x / Q, yt = to->y / Q;
    double turn = LN2 * f->lz.v / z, vx = f->ax * turn + f->ox.v, vy = f->ay * turn + f->oy.v;
    double ratio = f->lz.x - lb(zt);
    f->lz.to = lb(zt);
    kmemset(&f->ox, 0, sizeof f->ox); kmemset(&f->oy, 0, sizeof f->oy);
    if (absd(ratio) > 0.05) {                /* one screen point stays put between the two views: zoom around it */
        double g = 1 / z - 1 / zt;
        f->ax = (xt - x) / g; f->ay = (yt - y) / g;
    } else {                                 /* (almost) the same zoom: only move */
        f->ax = f->ay = 0;
        f->ox.x = x - xt; f->oy.x = y - yt;
    }
    f->wx = xt + f->ax / zt; f->wy = yt + f->ay / zt;
    f->ox.v = vx - f->ax * turn; f->oy.v = vy - f->ay * turn;      /* the old speed, worked off on the way */
    f->hold = s_go;
    f->going = true;
    f->to = *to;
}

/* Let go of a given view: from here on the path is wherever the hand leads. */
static void take_over(flight_t *f, const camera_t *now, double ax, double ay) {
    double z = zoom_of(now);
    if (f->going) { kmemset(&f->ox, 0, sizeof f->ox); kmemset(&f->oy, 0, sizeof f->oy); }
    f->ox.to -= f->ox.x; f->oy.to -= f->oy.x; f->ox.x = f->oy.x = 0;   /* a pan still catching up goes on */
    f->ax = ax; f->ay = ay;
    f->wx = now->x / Q + ax / z; f->wy = now->y / Q + ay / z;
    f->going = false;
}

void flight_zoom(flight_t *f, const camera_t *now, i32 notches, i32 sx, i32 sy) {
    const double lo = lb(CAMERA_ZOOM_MIN / Q), hi = lb(CAMERA_ZOOM_MAX / Q), step = 1.0 / FLIGHT_NOTCHES;
    if (!notches) return;
    begin(f, now);
    double from = f->lz.to, to = from + notches * step;
    if (from * to < 0 || absd(to) < step / 2) to = 0;         /* 100 % is always a stop */
    if (absd(from) < 1e-6) to = notches * step;
    f->lz.to = to < lo ? lo : to > hi ? hi : to;
    take_over(f, now, sx + 0.5 - now->sw / 2.0, sy + 0.5 - now->sh / 2.0);
    find_target(f, now);
}

void flight_pan(flight_t *f, const camera_t *now, i32 dx, i32 dy) {
    begin(f, now);
    if (f->going) { f->lz.to = f->lz.x; f->lz.v = 0; take_over(f, now, 0, 0); }   /* caught in flight */
    double z = zoom_of(now);
    f->ox.to -= dx / z; f->oy.to -= dy / z;
    f->hold = OMEGA_PAN;
    find_target(f, now);
}

void flight_target(const flight_t *f, const camera_t *now, camera_t *out) { *out = f->on ? f->to : *now; }

static bool still(const flight_axis_t *a, double near, double slow) { return absd(a->x - a->to) < near && absd(a->v) < slow; }

bool flight_step(flight_t *f, camera_t *cam, u32 dt_us) {
    if (!f->on) return false;
    u32 n = slices(&dt_us);
    double dt = n ? dt_us / 1e6 / n : 0;
    for (u32 i = 0; i < n; i++) {
        spring(&f->lz, s_go, dt);
        spring(&f->ox, f->hold, dt); spring(&f->oy, f->hold, dt);
    }
    double z = ex(f->lz.x);
    if (still(&f->lz, 0.0001, 0.003) && still(&f->ox, 0.08 / z, 3 / z) && still(&f->oy, 0.08 / z, 3 / z)) {
        cam->x = f->to.x; cam->y = f->to.y; cam->zoom = f->to.zoom;
        f->on = false;
        return false;
    }
    camera_set(cam, q(f->wx - f->ax / z + f->ox.x), q(f->wy - f->ay / z + f->oy.x), (u32)(z * Q + 0.5));
    return true;
}

bool glide_step(glide_t *g, i32 edge[4], const i32 to[4], i32 omega, u32 dt_us) {
    bool moved = !g->on, rest = true;
    for (int i = 0; i < 4; i++) moved |= g->at[i] != edge[i];
    if (moved)                               /* new, or someone else put the window here */
        for (int i = 0; i < 4; i++) { g->e[i].x = edge[i]; g->e[i].v = 0; }
    g->on = true;
    u32 n = slices(&dt_us);
    double dt = n ? dt_us / 1e6 / n : 0;
    for (int i = 0; i < 4; i++) {
        g->e[i].to = to[i];
        for (u32 k = 0; k < n; k++) spring(&g->e[i], omega, dt);
        rest &= still(&g->e[i], 0.3, 12);
    }
    for (int i = 0; i < 4; i++) {
        double v = rest ? to[i] : g->e[i].x;
        g->at[i] = edge[i] = (i32)(v < 0 ? v - 0.5 : v + 0.5);
    }
    if (rest) g->on = false;
    return !rest;
}
