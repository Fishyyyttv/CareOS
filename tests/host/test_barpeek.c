#include "pure.h"
#include "barpeek.h"
#include <assert.h>

/* Runs for ms, a step every 16; returns what it said last. */
static u32 t;
static bool run(barpeek_t *p, u32 ms, bool edge, bool over, bool hold) {
    bool s = p->shown;
    for (u32 e = t + ms; (i32)(e - t) > 0; t += 16) s = barpeek_step(p, true, edge, over, hold, t);
    return s;
}

int main(void) {
    static const u32 START[] = { 1000, 0xFFFFF000u };           /* the clock may wrap round while it waits */
    for (int i = 0; i < 2; i++) {
        t = START[i];
        barpeek_t p = { 0 };
        assert(barpeek_step(&p, false, false, false, false, t));            /* no full screen: always there */
        assert(!barpeek_step(&p, true, true, true, false, t));              /* full screen: away at once, even from under the pointer */
        assert(!run(&p, 1000, false, false, false));
        assert(!run(&p, 1000, true, false, false));                         /* half way */
        assert(!run(&p, 32, false, false, false));                          /* left: starts again */
        assert(!run(&p, 1500, true, false, false));
        assert(run(&p, 500, true, false, false));                           /* two seconds in one go */
        assert(run(&p, 5000, false, true, false));                          /* stays while the pointer is on it */
        assert(run(&p, 200, false, false, false));                          /* a short slip off it does not matter */
        assert(run(&p, 200, false, true, false));
        assert(run(&p, 200, false, false, false));
        assert(!run(&p, 300, false, false, false));                         /* gone for good */
        for (int k = 0; k < 40; k++) { assert(!run(&p, 100, true, false, false)); assert(!run(&p, 100, false, false, false)); }   /* passing over */
        assert(run(&p, 16, false, false, true));                            /* its menu opens (by key): at once */
        assert(run(&p, 60000, false, false, true));                         /* and it stays as long as that is open */
        assert(run(&p, 200, false, false, false) && !run(&p, 300, false, false, false));
        assert(run(&p, 2000, true, false, false));
        assert(barpeek_step(&p, false, false, false, false, t));            /* out of full screen */
        assert(!barpeek_step(&p, true, false, false, false, t));            /* and in again */
    }
    return 0;
}
