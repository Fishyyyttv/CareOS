/* gui/barpeek.c -- see barpeek.h. */
#include "barpeek.h"

bool barpeek_step(barpeek_t *p, bool full, bool edge, bool over, bool hold, u32 now) {
    if (!full) { *p = (barpeek_t){ .shown = true }; return true; }
    if (!p->full) *p = (barpeek_t){ .full = true };           /* it goes at once, wherever the pointer is */
    if (hold) { p->shown = true; p->timing = false; return true; }
    /* What would change things: resting on the edge while it is away, being gone while it shows. */
    bool want = p->shown ? !edge && !over : edge;
    if (!want) { p->timing = false; return p->shown; }
    if (!p->timing) { p->timing = true; p->since = now; }
    if (now - p->since >= (p->shown ? PEEK_AWAY_MS : PEEK_REST_MS)) { p->shown = !p->shown; p->timing = false; }
    return p->shown;
}
