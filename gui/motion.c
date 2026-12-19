/* gui/motion.c -- motion presets, interpolation and the frame-pressure governor. */
#include "motion.h"

/* Reduce motion: every transition becomes a change that lands within a frame or two. */
static bool s_reduced = false;
void motion_set_reduced(bool on) { s_reduced = on; }
bool motion_reduced(void) { return s_reduced; }
static u32 s_speed = 1000;
void motion_set_speed(u32 milli) { s_speed = milli < 250 ? 250 : milli > 4000 ? 4000 : milli; }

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
    case MOTION_OPEN:     *k = 1038; *c =  64; break;  /* 180 ms: windows on the canvas    */
    case MOTION_EXIT:
    default:              *k = 1716; *c =  83; break;  /* 140 ms: leaving is always faster  */
    }
    if (s_speed != 1000) {                                  /* twice the speed: k x 4, c x 2 */
        i64 nk = (i64)*k * s_speed / 1000 * s_speed / 1000, nc = (i64)*c * s_speed / 1000;
        if (nk > 10000) { nk = 10000; nc = 200; }           /* as fast as a step of 16 ms can follow */
        *k = (i32)nk; *c = (i32)nc;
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

u32 motion_step_dt(u32 dt_ms) { return dt_ms > MOTION_STEP_MAX_MS ? MOTION_STEP_MAX_MS : dt_ms; }

/* cubic-bezier(0.4, 0, 0.2, 1) sampled at 33 points (Q16), linearly interpolated. */
static const i32 EASE_LUT[33] = {
    0, 142, 607, 1468, 2816, 4769, 7463, 11027, 15505, 20736, 26308, 31734, 36682, 41035, 44800, 48040,
    50827, 53227, 55296, 57081, 58620, 59945, 61082, 62052, 62873, 63561, 64128, 64587, 64945, 65213,
    65396, 65502, 65536
};

i32 motion_ease(u32 elapsed_ms, u32 duration_ms) {
    if (s_speed != 1000) elapsed_ms = (u32)((u64)elapsed_ms * s_speed / 1000u);
    if (s_reduced || duration_ms == 0 || elapsed_ms >= duration_ms) return SPRING_ONE;
    u32 x = (u32)(((u64)elapsed_ms << 16) / duration_ms);      /* Q16, < 1 */
    u32 i = x >> 11, f = x & 2047u;                             /* 32 segments of 2048 */
    return EASE_LUT[i] + (i32)(((i64)(EASE_LUT[i + 1] - EASE_LUT[i]) * (i32)f) >> 11);
}
