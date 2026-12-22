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
#endif
