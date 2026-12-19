/* tests/host/test_sched_pick.c -- which task runs next (kernel/sched_pick.h). */
#include <assert.h>
#include <stdio.h>
#include "../../kernel/sched_pick.h"

#define R SCHED_RUNNABLE
#define H SCHED_HIGH
int main(void) {
    u32 resume = 0;
    /* Round robin: the next runnable one after the current, wrapping, itself last. */
    { u8 t[] = { R, R, 0, R }; assert(sched_pick(t, 4, 1, &resume) == 3); assert(sched_pick(t, 4, 3, &resume) == 0); }
    { u8 t[] = { 0, R, 0 };    assert(sched_pick(t, 3, 1, &resume) == 1 && resume == 0); }
    /* A high one goes first, and the task it interrupted continues afterwards,
     * not the next in the circle. */
    { u8 t[] = { R, R, R, R | H };
      assert(sched_pick(t, 4, 1, &resume) == 3 && resume == 2);
      t[3] = H;                                   /* it went back to sleep */
      assert(sched_pick(t, 4, 3, &resume) == 1 && resume == 0);
      assert(sched_pick(t, 4, 1, &resume) == 2); }
    /* While it runs nobody takes over. */
    { u8 t[] = { R, R, R, R | H }; resume = 2; assert(sched_pick(t, 4, 3, &resume) == 3 && resume == 2); }
    /* The interrupted task is gone or blocked: carry on round robin. */
    { u8 t[] = { R, 0, R, H }; resume = 2; assert(sched_pick(t, 4, 3, &resume) == 0 && resume == 0); }
    /* Interrupting a task that had just blocked leaves nothing to resume. */
    { u8 t[] = { R, 0, R, R | H }; resume = 0; assert(sched_pick(t, 4, 1, &resume) == 3 && resume == 0); }
    /* Nothing runnable: stay. */
    { u8 t[] = { 0, 0 }; assert(sched_pick(t, 2, 1, &resume) == 1); }
    assert(sched_preempts((u8[]){ R, R | H }, 2, 0));
    assert(!sched_preempts((u8[]){ R, H }, 2, 0));
    assert(!sched_preempts((u8[]){ R, R | H }, 2, 1));
    puts("sched_pick: ok");
    return 0;
}
