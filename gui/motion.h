/* gui/motion.h -- shared motion presets and helpers on top of spring_t. Pure, host-tested.
 *
 * Every animated thing in the shell (windows, menus, dock, desktops) picks one of these
 * presets so timing stays consistent. Numbers are k (1/s^2) and c (1/s) for a unit mass;
 * "settle" is the time to get within 2 % of the target. Springs are interruptible: a new
 * target keeps the current position and velocity, so reversing mid-flight is smooth. */
#ifndef CAREOS_MOTION_H
#define CAREOS_MOTION_H
#include "pure.h"
#include "spring.h"

typedef enum {
    MOTION_QUICK,      /* ~150 ms, critically damped: hover, press, small controls */
    MOTION_STANDARD,   /* ~250 ms, critically damped: menus, popovers, fades       */
    MOTION_WINDOW,     /* ~300 ms, ~2 % overshoot: windows opening / restoring      */
    MOTION_SPATIAL,    /* ~450 ms, ~3 % overshoot: desktop slides, overview         */
    MOTION_EXIT,       /* ~200 ms, critically damped: closing, minimising           */
    MOTION_SLIDE       /* ~350 ms, critically damped, no overshoot: whole-screen slides */
} motion_preset_t;

void motion_params(motion_preset_t p, i32 *k, i32 *c);
void motion_init(spring_t *s, i32 pos, motion_preset_t p);
/* New target with this preset's feel; position and velocity carry over. */
void motion_go(spring_t *s, i32 target, motion_preset_t p);

/* Linear interpolation with the spring's progress p (Q16, may overshoot 0..1). */
i32  motion_lerp(i32 a, i32 b, i32 p);
/* Opacity for a fade that finishes by p = 0.6 (so a window is solid before it lands). */
u8   motion_alpha(i32 p);

/* Frame-pressure governor. note() the render time of each frame; scale() converts a real
 * dt into the dt to feed springs: normal frames pass through, slow frames play faster (up
 * to 3x) so animations take fewer, choppier frames instead of dragging on. */
void motion_pressure_reset(void);
void motion_pressure_note(u32 frame_ms);
u32  motion_scale(u32 dt_ms);

#endif
