/* tests/host/test_sched_pick.c -- which task runs next (kernel/sched_pick.h). */
#include <assert.h>
#include <stdio.h>
#include "../../kernel/sched_pick.h"

#define R SCHED_RUNNABLE
#define H SCHED_HIGH
int main(void) {
    u32 resume = 0;
    /* Round robin: the next runnable one after the current, wrapping, itself last. */
    { u8 t[] = { R, R, 0, R }; assert(sched_pick(t, 4, 1, &resume, false) == 3); assert(sched_pick(t, 4, 3, &resume, false) == 0); }
    { u8 t[] = { 0, R, 0 };    assert(sched_pick(t, 3, 1, &resume, false) == 1 && resume == 0); }
    /* A high one goes first, and the task it interrupted continues afterwards,
     * not the next in the circle. */
    { u8 t[] = { R, R, R, R | H };
      assert(sched_pick(t, 4, 1, &resume, false) == 3 && resume == 2);
      t[3] = H;                                   /* it went back to sleep */
      assert(sched_pick(t, 4, 3, &resume, false) == 1 && resume == 0);
      assert(sched_pick(t, 4, 1, &resume, false) == 2); }
    /* While it runs nobody takes over. */
    { u8 t[] = { R, R, R, R | H }; resume = 2; assert(sched_pick(t, 4, 3, &resume, false) == 3 && resume == 2); }
    /* The interrupted task is gone or blocked: carry on behind it. */
    { u8 t[] = { R, 0, R, H }; resume = 2; assert(sched_pick(t, 4, 3, &resume, false) == 2 && resume == 0); }
    /* One that had just blocked, or used up its slice, does not continue: the one behind it is next. */
    { u8 t[] = { R, 0, R, R | H }; resume = 0; assert(sched_pick(t, 4, 1, &resume, false) == 3 && resume == (2 | SCHED_OVER)); t[1] = R; t[3] = H; assert(sched_pick(t, 4, 3, &resume, false) == 2 && resume == 0); }
    { u8 t[] = { R, R, R, R | H }; resume = 0; assert(sched_pick(t, 4, 1, &resume, true) == 3); t[3] = H; assert(sched_pick(t, 4, 3, &resume, true) == 2); }
    /* As the machine runs it: a high one wakes at every tick, five programs never pause. All get their share. */
    { u8 t[] = { R, H, R, R, H, R, R }; u32 cur = 0; u32 left[7] = { 0 }, got[7] = { 0 }; resume = 0; left[0] = 5;
      for (int tick = 0; tick < 5000; tick++) {
          got[cur]++; left[cur]--;
          bool over = !left[cur]; u32 was;
          t[1] = R | H; was = sched_pick(t, 7, cur, &resume, over); assert(was == 1);
          t[1] = H; u32 back = resume; cur = sched_pick(t, 7, 1, &resume, true);
          if (back != cur + 1 || !left[cur]) left[cur] = 5;
      }
      for (int i = 0; i < 7; i++) assert(got[i] == (t[i] & H ? 0u : 1000u)); }
    /* Nothing runnable: stay. */
    { u8 t[] = { 0, 0 }; assert(sched_pick(t, 2, 1, &resume, false) == 1); }
    assert(sched_preempts((u8[]){ R, R | H }, 2, 0));
    assert(!sched_preempts((u8[]){ R, H }, 2, 0));
    assert(!sched_preempts((u8[]){ R, R | H }, 2, 1));
    /* Light sleepers go first when woken; who keeps the machine busy does not, however often it is woken. */
    { sched_use_t u = { 0 }; u32 ms = 1000; sched_use_woke(&u, ms); assert(u.first == SCHED_FIRST);
      sched_use_tick(&u, ms); assert(u.first); sched_use_tick(&u, ms); assert(!u.first);
      u32 first = 0; for (u32 i = 0; i < 1000; i++) { ms += 4; sched_use_woke(&u, ms); if (u.first) first++; sched_use_tick(&u, ms); }
      assert(first < 60);                         /* of 1000 ticks */
      ms += 600; sched_use_woke(&u, ms); assert(u.first);                                              /* rested */
      first = 0; for (u32 i = 0; i < 1000; i++) { ms += 4; if (i % 25) continue; sched_use_woke(&u, ms); first += u.first != 0; sched_use_tick(&u, ms); }
      assert(first == 40); }                      /* a tick every 100 ms: always */
    /* All light ones together: a few ticks in a row, then somebody else has a turn. */
    { sched_row_t r = { 0 }; for (u32 i = 0; i < SCHED_FIRST_ROW; i++) { assert(sched_row_ok(&r)); sched_row_tick(&r, true); sched_row_next(&r, true); }
      assert(!sched_row_ok(&r)); sched_row_next(&r, true); assert(!sched_row_ok(&r)); sched_row_next(&r, false); assert(sched_row_ok(&r)); }
    puts("sched_pick: ok");
    return 0;
}
