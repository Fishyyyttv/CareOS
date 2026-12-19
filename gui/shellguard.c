/* gui/shellguard.c -- see shellguard.h. */
#include "shellguard.h"

void shellguard_died(shellguard_t *g, u32 now) {
    if (g->deaths && (u32)(now - g->last_ms) > SHELLGUARD_WINDOW_MS + (g->at_ms - g->last_ms)) g->deaths = 0;
    g->deaths++; g->total++;
    u32 wait = 0;
    if (g->deaths > SHELLGUARD_FREE) {
        wait = SHELLGUARD_WAIT_MS;
        for (u32 i = SHELLGUARD_FREE + 1; i < g->deaths && wait < SHELLGUARD_MAX_MS; i++) wait *= 2;
        if (wait > SHELLGUARD_MAX_MS) wait = SHELLGUARD_MAX_MS;
    }
    g->last_ms = now; g->at_ms = now + wait;
}

u32 shellguard_wait(const shellguard_t *g, u32 now) {
    i32 left = (i32)(g->at_ms - now);
    return g->total && left > 0 ? (u32)left : 0;
}
bool shellguard_may_start(const shellguard_t *g, u32 now) { return shellguard_wait(g, now) == 0; }
