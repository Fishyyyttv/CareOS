/* gui/motion.c -- motion presets, interpolation and the frame-pressure governor. */
#include "motion.h"

void motion_params(motion_preset_t p, i32 *k, i32 *c) {
    switch (p) {
    case MOTION_QUICK:    *k = 1100; *c = 66; break;   /* critical: c = 2 sqrt(k) */
    case MOTION_STANDARD: *k =  620; *c = 50; break;
    case MOTION_WINDOW:   *k =  260; *c = 26; break;   /* zeta ~0.8 */
    case MOTION_SPATIAL:  *k =  180; *c = 20; break;   /* zeta ~0.75 */
    case MOTION_SLIDE:    *k =  300; *c = 35; break;
    case MOTION_EXIT:
    default:              *k =  800; *c = 57; break;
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
