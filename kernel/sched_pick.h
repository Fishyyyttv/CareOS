/* kernel/sched_pick.h -- which task runs next (pure; host-tested).
 * Whoever has had the least time goes next, in a circle among equals; but a
 * runnable high-priority task goes first, and the task it interrupted then
 * continues with what is left of its turn. */
#ifndef CAREOS_SCHED_PICK_H
#define CAREOS_SCHED_PICK_H
#include "pure.h"

#define SCHED_RUNNABLE 1u
#define SCHED_HIGH     2u

static inline bool sched_runs_first(u8 t) { return (t & (SCHED_RUNNABLE | SCHED_HIGH)) == (SCHED_RUNNABLE | SCHED_HIGH); }

/* t[] has every task, but most of hundreds sleep: ids names the runnable ones, n of
 * them, in rising order, and only those are looked at. */

/* Must cur stop at once, whatever is left of its time slice? */
static inline bool sched_preempts(const u8 *t, const u16 *ids, u32 n, u32 cur) {
    if (t[cur] & SCHED_HIGH) return false;
    for (u32 i = 0; i < n; i++) if (sched_runs_first(t[ids[i]])) return true;
    return false;
}

/* over: cur's turn is over (its time slice is used up, it blocked or it yields).
 * *resume remembers across high-priority tasks whose turn it was: index + 1, 0 =
 * nobody's. If that turn is over, the circle goes on behind that task: not from
 * it again, and not from wherever the high-priority one happens to be. */
#define SCHED_OVER 0x80000000u
/* used[i]: the time i has had. *low: about what everybody has had by now. A task
 * that wakes is placed near that: a little ahead, so that who sleeps a lot does
 * not wait behind the busy ones, without rights or debts from long ago. */
#define SCHED_BONUS 3u                  /* ticks */
#define SCHED_DEBT  12u
static inline u64 sched_placed(u64 used, u64 low, u64 tick) {
    u64 from = low > SCHED_BONUS * tick ? low - SCHED_BONUS * tick : 0, to = low + SCHED_DEBT * tick;
    return used < from ? from : used > to ? to : used;
}
static inline u32 sched_pick(const u8 *t, const u16 *ids, u32 n, const u64 *used, u64 *low, u32 all, u32 cur, u32 *resume, bool over) {
    if (sched_runs_first(t[cur])) return cur;
    for (u32 i = 0; i < n; i++)
        if (sched_runs_first(t[ids[i]])) {
            if (!(t[cur] & SCHED_HIGH)) *resume = (cur + 1) | (over || !(t[cur] & SCHED_RUNNABLE) ? SCHED_OVER : 0u);
            return ids[i];
        }
    u32 back = *resume, from = cur;
    *resume = 0;
    if (back && (back & ~SCHED_OVER) <= all) {                /* cur went first, and may no longer */
        from = (back & ~SCHED_OVER) - 1;
        if (!(back & SCHED_OVER) && (t[from] & SCHED_RUNNABLE)) return from;
    }
    u32 best = all, first = 0;
    while (first < n && ids[first] <= from) first++;        /* the circle goes on behind from */
    for (u32 i = 0; i < n; i++) {
        u32 k = ids[first + i < n ? first + i : first + i - n];
        if ((t[k] & SCHED_RUNNABLE) && (best == all || used[k] < used[best])) best = k;
    }
    if (best == all) return cur;
    if (used[best] > *low) *low = used[best];
    return best;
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
/* The desktop: after its sleep to the next beat of the screen it goes first, but
 * only for so many ticks; a longer job then takes turns like the rest. */
#define SCHED_BEAT 3u
static inline u8 sched_beat_tick(u8 left) { return left ? (u8)(left - 1) : 0; }
/* A picture that takes longer goes on soon: once the others have had a tick since
 * it last ran, it goes first again for a moment. (In the circle it would wait for
 * every thread of a busy program between two pieces of the same picture.) */
#define SCHED_BACK 2u
static inline bool sched_desk_due(u64 waited, u64 tick) { return waited >= tick; }
/* While it does, short jobs may still cut in (who asks the sound server waits for
 * several of them, one after the other): for so much of a tick altogether. */
#define SCHED_BEATS 4u               /* with SCHED_HIGH: first only because of its beat */
#define SCHED_LEND(tick) ((tick) * 3 / 4)
static inline void sched_lend(u8 *t, const u16 *ids, u32 n) {
    bool other = false;
    for (u32 i = 0; i < n; i++) other |= sched_runs_first(t[ids[i]]) && !(t[ids[i]] & SCHED_BEATS);
    if (other) for (u32 i = 0; i < n; i++) if (t[ids[i]] & SCHED_BEATS) t[ids[i]] &= (u8)~SCHED_HIGH;
}
/* A Linux thread's turn: many of them take turns, so it is short (the desktop's
 * own tasks keep 50 ms). */
#define SCHED_LINUX_MS 8u

/* All of them together stay first for so many ticks in a row at most; then those
 * who take turns get one. (Threads that end and start all the time each look light.) */
#define SCHED_FIRST_ROW 4u
typedef struct { u8 row; } sched_row_t;
static inline bool sched_row_ok(const sched_row_t *r) { return r->row < SCHED_FIRST_ROW; }
static inline void sched_row_tick(sched_row_t *r, bool light) { if (light && r->row < 255) r->row++; }
static inline void sched_row_next(sched_row_t *r, bool light) { if (!light) r->row = 0; }
static inline void sched_use_woke(sched_use_t *u, u32 ms) { sched_use_roll(u, ms); u->first = u->now + u->was <= SCHED_LIGHT ? SCHED_FIRST : 0; }
#endif
