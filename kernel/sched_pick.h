/* kernel/sched_pick.h -- which task runs next (pure; host-tested).
 * Round robin, except that a runnable high-priority task goes first, and the
 * task it interrupted then continues with what is left of its turn. */
#ifndef CAREOS_SCHED_PICK_H
#define CAREOS_SCHED_PICK_H
#include "pure.h"

#define SCHED_RUNNABLE 1u
#define SCHED_HIGH     2u

static inline bool sched_runs_first(u8 t) { return (t & (SCHED_RUNNABLE | SCHED_HIGH)) == (SCHED_RUNNABLE | SCHED_HIGH); }

/* Must cur stop at once, whatever is left of its time slice? */
static inline bool sched_preempts(const u8 *t, u32 n, u32 cur) {
    if (t[cur] & SCHED_HIGH) return false;
    for (u32 i = 0; i < n; i++) if (sched_runs_first(t[i])) return true;
    return false;
}

/* over: cur's turn is over (its time slice is used up, it blocked or it yields).
 * *resume remembers across high-priority tasks whose turn it was: index + 1, 0 =
 * nobody's. If that turn is over, the circle goes on behind that task: not from
 * it again, and not from wherever the high-priority one happens to be. */
#define SCHED_OVER 0x80000000u
static inline u32 sched_pick(const u8 *t, u32 n, u32 cur, u32 *resume, bool over) {
    if (sched_runs_first(t[cur])) return cur;
    for (u32 i = 0; i < n; i++)
        if (sched_runs_first(t[i])) {
            if (!(t[cur] & SCHED_HIGH)) *resume = (cur + 1) | (over || !(t[cur] & SCHED_RUNNABLE) ? SCHED_OVER : 0u);
            return i;
        }
    u32 back = *resume, from = cur;
    *resume = 0;
    if (back && (back & ~SCHED_OVER) <= n && (t[cur] & SCHED_HIGH)) {
        from = (back & ~SCHED_OVER) - 1;
        if (!(back & SCHED_OVER) && (t[from] & SCHED_RUNNABLE)) return from;
    }
    for (u32 i = 1; i <= n; i++) {
        u32 k = (from + i) % n;
        if (t[k] & SCHED_RUNNABLE) return k;
    }
    return cur;
}

/* Who sleeps most of the time and is needed at once when woken (a sound or an
 * input thread) goes first for a moment. A task that used more than a twelfth
 * of the last quarter to half second takes its turn like the rest. */
#define SCHED_WIN_MS 256u
#define SCHED_LIGHT  8u              /* ticks of 4 ms, in this window and the last */
#define SCHED_FIRST  2u              /* so many ticks it may stay first */
typedef struct { u32 win; u8 now, was, first; } sched_use_t;
static inline void sched_use_roll(sched_use_t *u, u32 ms) {
    u32 w = ms / SCHED_WIN_MS;
    if (w == u->win) return;
    u->was = w == u->win + 1 ? u->now : 0; u->now = 0; u->win = w;
}
static inline void sched_use_tick(sched_use_t *u, u32 ms) { sched_use_roll(u, ms); if (u->now < 255) u->now++; if (u->first) u->first--; }
/* All of them together stay first for so many ticks in a row at most; then those
 * who take turns get one. (Threads that end and start all the time each look light.) */
#define SCHED_FIRST_ROW 4u
typedef struct { u8 row; } sched_row_t;
static inline bool sched_row_ok(const sched_row_t *r) { return r->row < SCHED_FIRST_ROW; }
static inline void sched_row_tick(sched_row_t *r, bool light) { if (light && r->row < 255) r->row++; }
static inline void sched_row_next(sched_row_t *r, bool light) { if (!light) r->row = 0; }
static inline void sched_use_woke(sched_use_t *u, u32 ms) { sched_use_roll(u, ms); u->first = u->now + u->was <= SCHED_LIGHT ? SCHED_FIRST : 0; }
#endif
