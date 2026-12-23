/* gui/winfit.c -- see winfit.h. */
#include "winfit.h"

static i32 within(i32 v, i32 lo, i32 hi) { return v > hi ? (hi < lo ? lo : hi) : v < lo ? lo : v; }

fit_t fit_inside(fit_t r, fit_t room) {
    if (r.w > room.w) r.w = room.w;
    if (r.h > room.h) r.h = room.h;
    r.x = within(r.x, room.x, room.x + room.w - r.w);
    r.y = within(r.y, room.y, room.y + room.h - r.h);
    return r;
}

fit_t fit_reachable(fit_t r, fit_t room, i32 bar, i32 keep) {
    if (keep > r.w) keep = r.w;
    r.x = within(r.x, room.x + keep - r.w, room.x + room.w - keep);
    r.y = within(r.y, room.y, room.y + room.h - bar);
    return r;
}

fit_t fit_moved(fit_t r, fit_t was, fit_t now) {
    r.x += now.x - was.x; r.y += now.y - was.y;
    return fit_inside(r, now);
}
