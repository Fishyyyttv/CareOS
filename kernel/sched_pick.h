/* kernel/sched_pick.h -- which task runs next (pure; host-tested).
 * Round robin, except that a runnable high-priority task goes first, and the
 * task it interrupted then continues instead of losing its turn. */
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

/* *resume: index + 1 of the task a high-priority one interrupted, 0 = none. */
static inline u32 sched_pick(const u8 *t, u32 n, u32 cur, u32 *resume) {
    if (sched_runs_first(t[cur])) return cur;
    for (u32 i = 0; i < n; i++)
        if (sched_runs_first(t[i])) {
            if ((t[cur] & SCHED_RUNNABLE) && !(t[cur] & SCHED_HIGH)) *resume = cur + 1;
            return i;
        }
    u32 back = *resume;
    *resume = 0;
    if (back && back <= n && (t[cur] & SCHED_HIGH) && (t[back - 1] & SCHED_RUNNABLE)) return back - 1;
    for (u32 i = 1; i <= n; i++) {
        u32 k = (cur + i) % n;
        if (t[k] & SCHED_RUNNABLE) return k;
    }
    return cur;
}
#endif
