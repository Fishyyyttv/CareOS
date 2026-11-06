#include "pure.h"
#include "motion.h"
#include <assert.h>

/* Time (ms) to enter and stay within 2 % of the target, and the peak. */
static u32 settle(motion_preset_t p, i32 *peak) {
    spring_t s; motion_init(&s, 0, p); spring_set_target(&s, SPRING_ONE);
    *peak = 0; u32 last_out = 0;
    for (u32 t = 1; t <= 3000; t++) {
        spring_step(&s, 1);
        if (s.pos > *peak) *peak = s.pos;
        i32 d = s.pos - SPRING_ONE; if (d < 0) d = -d;
        if (d > SPRING_ONE / 50) last_out = t;
    }
    return last_out;
}

int main(void) {
    i32 pk;
    u32 t = settle(MOTION_QUICK, &pk);    assert(t >= 80 && t <= 220 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_STANDARD, &pk);     assert(t >= 150 && t <= 330 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_EXIT, &pk);         assert(t >= 100 && t <= 260 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_WINDOW, &pk);       assert(t >= 220 && t <= 450);
    assert(pk > SPRING_ONE && pk < SPRING_ONE + SPRING_ONE * 4 / 100);          /* 0..4 % overshoot */
    t = settle(MOTION_SPATIAL, &pk);      assert(t >= 300 && t <= 650);
    assert(pk > SPRING_ONE && pk < SPRING_ONE + SPRING_ONE * 5 / 100);

    /* Reversal keeps velocity: no jump in position when the target flips. */
    spring_t s; motion_init(&s, 0, MOTION_WINDOW); spring_set_target(&s, SPRING_ONE);
    for (int i = 0; i < 120; i++) spring_step(&s, 1);
    i32 before = s.pos, v = s.vel; assert(v > 0);
    motion_go(&s, 0, MOTION_EXIT);
    assert(s.pos == before && s.vel == v);
    for (int i = 0; i < 2000; i++) spring_step(&s, 1);
    assert(s.pos == 0 && spring_settled(&s));

    /* Exit never dips below zero (a closing size must not go negative). */
    motion_init(&s, SPRING_ONE, MOTION_EXIT); spring_set_target(&s, 0);
    for (int i = 0; i < 2000; i++) { spring_step(&s, 1); assert(s.pos >= -66); }

    assert(motion_lerp(100, 300, SPRING_ONE / 2) == 200 && motion_lerp(10, 20, 0) == 10 && motion_lerp(10, 20, SPRING_ONE) == 20);
    assert(motion_alpha(0) == 0 && motion_alpha(SPRING_ONE) == 255 && motion_alpha(-5000) == 0 && motion_alpha(SPRING_ONE * 2) == 255);
    assert(motion_alpha(SPRING_ONE * 6 / 10) == 255 && motion_alpha(SPRING_ONE * 3 / 10) > 100);

    /* Governor: on-time frames pass through; a run of slow frames speeds motion up, capped at 3x. */
    motion_pressure_reset(); assert(motion_scale(16) == 16);
    for (int i = 0; i < 30; i++) motion_pressure_note(16);
    assert(motion_scale(16) == 16);
    motion_pressure_note(150); assert(motion_scale(16) <= 16 * 2);               /* one hiccup is damped */
    for (int i = 0; i < 40; i++) motion_pressure_note(150);
    assert(motion_scale(16) == 48);
    for (int i = 0; i < 60; i++) motion_pressure_note(10);
    assert(motion_scale(16) == 16);                                              /* and it recovers */
    puts("motion: ok");
    return 0;
}
