/* gui/motion.c -- motion presets, interpolation and the frame-pressure governor. */
#include "motion.h"

/* Reduce motion: every transition becomes a change that lands within a frame or two. */
static bool s_reduced = false;
void motion_set_reduced(bool on) { s_reduced = on; }
bool motion_reduced(void) { return s_reduced; }

void motion_params(motion_preset_t p, i32 *k, i32 *c) {
    if (s_reduced) { *k = 10000; *c = 200; return; }
    switch (p) {
    /* CareOS Next motion: four durations, nothing overshoots. Every preset is
     * critically damped (c = 2 sqrt(k)); k is chosen so the spring is within
     * 2 % of its target after the named duration (t = 5.8 / sqrt(k)). */
    case MOTION_QUICK:    *k = 4150; *c = 129; break;  /*  90 ms: hover, press, selection   */
    case MOTION_STANDARD: *k = 1310; *c =  73; break;  /* 160 ms: menus, popovers, switches */
    case MOTION_WINDOW:   *k =  584; *c =  49; break;  /* 240 ms: windows open, snap        */
    case MOTION_SPATIAL:                               /* 320 ms: Flow switch, Home         */
    case MOTION_SLIDE:    *k =  328; *c =  37; break;
    case MOTION_EXIT:
    default:              *k = 1716; *c =  83; break;  /* 140 ms: leaving is always faster  */
    }
}

void motion_init(spring_t *s, i32 pos, motion_preset_t p) {
    i32 k, c; motion_params(p, &k, &c);
    spring_init(s, pos, k, c);
}

void motion_go(spring_t *s, i32 target, motion_preset_t p) {
    motion_params(p, &s->k, &s->c);
    spring_set_target(s, target);
}

i32 motion_lerp(i32 a, i32 b, i32 p) {
    return a + (i32)(((i64)(b - a) * p) / SPRING_ONE);
}

u8 motion_alpha(i32 p) {
    i64 a = (i64)p * 426 / SPRING_ONE;                    /* full at p = 0.6 */
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return (u8)a;
}

/* Smoothed render time, in 1/16 ms. Under ~24 ms a frame is "on time"; the scale then
 * grows with how late frames are, so one hiccup does not change anything but a run of
 * slow frames does. */
static u32 s_avg16 = 0;

void motion_pressure_reset(void) { s_avg16 = 0; }

void motion_pressure_note(u32 frame_ms) {
    if (frame_ms > 200) frame_ms = 200;
    s_avg16 = (s_avg16 * 7 + frame_ms * 16) / 8;        /* ~8 frame average */
}

u32 motion_scale(u32 dt_ms) {
    u32 avg = s_avg16 / 16;
    if (avg <= 24) return dt_ms;
    u32 num = avg < 72 ? avg : 72;                      /* 24 ms -> 1x, 72 ms -> 3x */
    return dt_ms * num / 24;
}
