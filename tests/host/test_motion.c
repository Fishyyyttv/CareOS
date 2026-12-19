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
    /* CareOS Next: 90 / 160 / 240 / 320 ms, exits 140 ms, and nothing overshoots
     * (66 = 0.1 % rounding allowance). */
    u32 t = settle(MOTION_QUICK, &pk);    assert(t >= 60 && t <= 120 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_STANDARD, &pk);     assert(t >= 120 && t <= 200 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_EXIT, &pk);         assert(t >= 100 && t <= 180 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_WINDOW, &pk);       assert(t >= 190 && t <= 290 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_SPATIAL, &pk);      assert(t >= 260 && t <= 380 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_OPEN, &pk);         assert(t >= 150 && t <= 210 && pk <= SPRING_ONE + 66);
    t = settle(MOTION_SLIDE, &pk);        assert(t >= 260 && t <= 380 && pk <= SPRING_ONE + 66);
    /* Reduce motion lands within a couple of frames, whatever the preset. */
    motion_set_reduced(true);
    t = settle(MOTION_SPATIAL, &pk);      assert(t <= 70 && pk <= SPRING_ONE + 66);
    motion_set_reduced(false);

    /* Every preset comes to rest exactly on its target: a spring that stalls
     * short of it would leave its animation running forever. */
    for (int p = MOTION_QUICK; p <= MOTION_OPEN; p++) {
        spring_t q; motion_init(&q, 0, (motion_preset_t)p); spring_set_target(&q, SPRING_ONE);
        for (int i = 0; i < 100 && !spring_settled(&q); i++) spring_step(&q, 16);
        assert(spring_settled(&q) && q.pos == SPRING_ONE && q.vel == 0);
        spring_set_target(&q, 0);
        for (int i = 0; i < 100 && !spring_settled(&q); i++) spring_step(&q, 33);
        assert(spring_settled(&q) && q.pos == 0);
    }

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
    /* anim.speed: twice the speed takes half the time; out-of-range values are held to what still works. */
    int took[3]; i32 half = motion_ease(100, 200), quarter = motion_ease(50, 200);
    for (int i = 0; i < 3; i++) {
        motion_set_speed(i == 0 ? 500 : i == 1 ? 1000 : 2000);
        motion_init(&s, 0, MOTION_EXIT); spring_set_target(&s, SPRING_ONE);
        for (took[i] = 0; !spring_settled(&s) && took[i] < 5000; took[i]++) spring_step(&s, 1);
        assert(took[i] < 5000 && s.pos == SPRING_ONE);
    }
    assert(took[0] > took[1] * 3 / 2 && took[1] > took[2] * 3 / 2);
    assert(motion_ease(50, 200) == half);                                        /* at 2000 */
    motion_set_speed(500); assert(motion_ease(100, 200) == quarter);
    motion_set_speed(0);   assert(motion_ease(200, 200) == quarter);             /* held at 250 */
    motion_set_speed(1000); assert(motion_ease(50, 200) == quarter);
    puts("motion: ok");
    return 0;
}
