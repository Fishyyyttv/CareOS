/* gui/spring.c -- damped spring, integrated in 1 ms steps. */
#include "spring.h"

void spring_init(spring_t *s, i32 pos, i32 k, i32 c) {
    s->pos = pos;
    s->target = pos;
    s->vel = 0;
    s->k = k;
    s->c = c;
    s->pos_rem = s->vel_rem = 0;
}

void spring_set_target(spring_t *s, i32 target) { s->target = target; }

void spring_step(spring_t *s, u32 dt_ms) {
    if (dt_ms > 64) dt_ms = 64;            /* a stalled frame must not explode */
    /* a = k (target - x) - c v, all Q16; one millisecond per step. Position is
     * kept in millionths and velocity in thousandths of a unit, and the
     * remainders survive between calls. Dropping them (vel += acc / 1000,
     * pos += vel / 1000) let a critically damped spring stall a little short
     * of its target with a velocity too small to move it, and never settle. */
    i64 pos_u = (i64)s->pos * 1000000 + s->pos_rem;
    i64 vel_u = (i64)s->vel * 1000 + s->vel_rem;
    i64 target_u = (i64)s->target * 1000000;
    for (u32 i = 0; i < dt_ms; i++) {
        i64 acc = ((i64)s->k * (target_u - pos_u)) / 1000000 - ((i64)s->c * vel_u) / 1000;
        vel_u += acc;
        pos_u += vel_u;
    }
    s->pos = (i32)(pos_u / 1000000); s->pos_rem = (i32)(pos_u % 1000000);
    s->vel = (i32)(vel_u / 1000);    s->vel_rem = (i32)(vel_u % 1000);
    if (spring_settled(s)) { s->pos = s->target; s->vel = 0; s->pos_rem = s->vel_rem = 0; }
}

bool spring_settled(const spring_t *s) {
    i32 d = s->target - s->pos;
    if (d < 0) d = -d;
    i32 v = s->vel < 0 ? -s->vel : s->vel;
    return d < 66 && v < 1300;             /* within 0.1 % and nearly still */
}
