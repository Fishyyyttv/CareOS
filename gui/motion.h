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
    MOTION_QUICK,      /*  90 ms (TK_T1): hover, press, selection                  */
    MOTION_STANDARD,   /* 160 ms (TK_T2): menus, popovers, switches                */
    MOTION_WINDOW,     /* 240 ms (TK_T3): windows opening / restoring, snap, pages */
    MOTION_SPATIAL,    /* 320 ms (TK_T4): Flow switch, Home, notifications in      */
    MOTION_EXIT,       /* 140 ms: closing, minimising -- exits are always shorter  */
    MOTION_SLIDE,      /* 320 ms: whole-screen slides                              */
    MOTION_OPEN        /* 180 ms: a window on the canvas, opening and closing      */
} motion_preset_t;

/* CareOS Next: all presets are critically damped -- nothing bounces. */
void motion_params(motion_preset_t p, i32 *k, i32 *c);
/* Reduce motion (Settings > Accessibility): transitions land almost at once. */
void motion_set_reduced(bool on);
bool motion_reduced(void);
/* Everything moves this much faster, in 1/1000 (the token anim.speed). */
void motion_set_speed(u32 milli);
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

/* Timed transitions (Flow slide, Overview crossfade). Progress is advanced by the frame's
 * real dt but at most MOTION_STEP_MAX_MS per frame, so a slow frame (a snapshot, a
 * thumbnail capture) delays the motion instead of making it jump. ease() maps elapsed /
 * duration to cubic-bezier(0.4, 0, 0.2, 1) in Q16 (0..SPRING_ONE). */
#define MOTION_STEP_MAX_MS 34u
u32  motion_step_dt(u32 dt_ms);
i32  motion_ease(u32 elapsed_ms, u32 duration_ms);

#endif
