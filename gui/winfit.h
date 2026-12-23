/* gui/winfit.h -- keeping windows a sensible size and within reach. Pure, host-tested. */
#ifndef CAREOS_WINFIT_H
#define CAREOS_WINFIT_H
#include "pure.h"

typedef struct { i32 x, y, w, h; } fit_t;

/* r no larger than the room and all of it inside. */
fit_t fit_inside(fit_t r, fit_t room);
/* r let go of at that place: its size stays, but `bar` px of its title bar stay
 * below the room's top and above its end, and `keep` px of it between the sides. */
fit_t fit_reachable(fit_t r, fit_t room, i32 bar, i32 keep);
/* r after the room has changed from was to now: the same distance from the corner,
 * as far as it still fits. */
fit_t fit_moved(fit_t r, fit_t was, fit_t now);

/* A step of `left` pixels still to go: share / 256 of them, the last few at once, and never none
 * (with fast frames the share of a small rest is less than a pixel, and it would never arrive). */
static inline i32 fit_glide(i32 left, i32 share) {
    if (left > -6 && left < 6) return left;
    i32 step = left * share / 256;
    return step ? step : left > 0 ? 1 : -1;
}

#endif
