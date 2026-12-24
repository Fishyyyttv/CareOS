/* tests/host/test_sched_pick.c -- which task runs next (kernel/sched_pick.h). */
#include <assert.h>
#include <stdio.h>
#include "../../kernel/sched_pick.h"

#define R SCHED_RUNNABLE
#define H SCHED_HIGH
static u16 IDS[64];
static u32 few(const u8 *t, u32 n) { u32 m = 0; for (u32 i = 0; i < n; i++) if (t[i] & R) IDS[m++] = (u16)i; return m; }
static u32 slow_pick(const u8 *t, const u64 *used, u64 *low, u32 n, u32 cur, u32 *resume, bool over) {
    if (sched_runs_first(t[cur])) return cur;
    for (u32 i = 0; i < n; i++) if (sched_runs_first(t[i])) { if (!(t[cur] & H)) *resume = (cur + 1) | (over || !(t[cur] & R) ? SCHED_OVER : 0u); return i; }
    u32 back = *resume, from = cur; *resume = 0;
    if (back && (back & ~SCHED_OVER) <= n) { from = (back & ~SCHED_OVER) - 1; if (!(back & SCHED_OVER) && (t[from] & R)) return from; }
    u32 best = n;
    for (u32 i = 1; i <= n; i++) { u32 k = (from + i) % n; if ((t[k] & R) && (best == n || used[k] < used[best])) best = k; }
    if (best == n) return cur;
    if (used[best] > *low) *low = used[best];
    return best;
}
static u32 pick(const u8 *t, const u64 *used, u64 *low, u32 n, u32 cur, u32 *resume, bool over) {
    u32 r2 = *resume; u64 l2 = *low; u32 want = slow_pick(t, used, &l2, n, cur, &r2, over);
    u32 m = few(t, n), got = sched_pick(t, IDS, m, used, low, n, cur, resume, over);
    assert(got == want && *resume == r2 && *low == l2);
    return got;
}
#define sched_preempts(t, n, cur) sched_preempts(t, IDS, few(t, n), cur)
#define sched_lend(t, n) sched_lend(t, IDS, few(t, n))
static u64 V[16], M;                             /* nobody has used anything: a plain circle */
#define sched_pick(t, n, cur, resume, over) pick(t, V, &M, n, cur, resume, over)
int main(void) {
    u32 resume = 0;
    /* Any tasks at all: the same choice as when every one of them is looked at. */
    { u32 s = 7; u64 low = 0, used[64];
      for (int it = 0; it < 200000; it++) {
          u8 a[64]; u32 n = 1 + (s = s * 1103515245u + 12345u, s >> 16) % 64;
          for (u32 i = 0; i < n; i++) { s = s * 1103515245u + 12345u; a[i] = (s >> 16 & 7) < 2 ? R : 0; if ((s >> 20 & 31) == 0) a[i] |= H; used[i] = s >> 24 & 7; }
          s = s * 1103515245u + 12345u; u32 re = (s >> 16 & 3) ? 0 : ((s >> 18) % (n + 2)) | (s >> 30 & 1 ? SCHED_OVER : 0);
          pick(a, used, &low, n, (s >> 17) % n, &re, s >> 29 & 1);
          if (it % 64 == 0) low = 0;
      } }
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
    /* The desktop (0) sleeps to every fourth tick beside nine busy programs: it is there at each beat for a
     * short job; one that never ends takes turns, and the programs get theirs. */
    for (int hog = 0; hog < 2; hog++) {
        u8 t[10]; u32 cur = 1, left[10], got[10] = { 0 }, gap = 0, since = 0; u8 beat = 0; bool sleeps = true; resume = 0;
        for (int i = 0; i < 10; i++) { t[i] = i ? R : 0; left[i] = 2; }
        for (int tick = 1; tick <= 9000; tick++) {
            got[cur]++; if (left[cur]) left[cur]--;
            bool over = !left[cur];
            if (!cur) { beat = sched_beat_tick(beat); gap = since > gap ? since : gap; since = 0; if (!hog) { sleeps = true; over = true; } } else since++;
            if (sleeps && tick % 4 == 0) { sleeps = false; beat = SCHED_BEAT; }
            t[0] = sleeps ? 0 : beat ? R | H : R;
            if (over || sched_preempts(t, 10, cur)) { u32 back = resume, was = cur; cur = sched_pick(t, 10, cur, &resume, over); if (cur != was || over) if (back != cur + 1 || !left[cur]) left[cur] = 2; }
        }
        assert(gap <= (hog ? 18u : 4u)); assert(got[0] >= (hog ? 850u : 2240u));
        for (int i = 1; i < 10; i++) assert(got[i] > 700);
    }
    /* Whoever has had least goes next. Five programs never pause; one (5) wants a tick every ten, one (6) half
     * of all the time in single ticks: 5 never waits longer than one turn, 6 gets no more than its share. */
#undef sched_pick
    { u64 v[7] = { 0 }, low = 0; u8 t[7]; u32 cur = 0, left = 2, got[7] = { 0 }, wait = 0, worst = 0, sleep5 = 0, sleep6 = 0; resume = 0;
      for (int i = 0; i < 7; i++) t[i] = R;
      for (int tick = 1; tick <= 14000; tick++) {
          got[cur]++; v[cur] += 1000; left--; bool over = !left;
          if (cur == 5) { if (wait > worst && tick > 100) worst = wait; wait = 0; t[5] = 0; sleep5 = 9; over = true; } else if (t[5]) wait++;
          if (cur == 6) { t[6] = 0; sleep6 = 1; over = true; }
          else if (sleep6 && !--sleep6) { t[6] = R; v[6] = sched_placed(v[6], low, 1000); }
          if (cur != 5 && sleep5 && !--sleep5) { t[5] = R; v[5] = sched_placed(v[5], low, 1000); }
          if (over) { cur = pick(t, v, &low, 7, cur, &resume, true); left = 2; }
      }
      assert(worst <= 3 && got[5] > 1100);                        /* a turn is two ticks */
      for (int i = 0; i < 5; i++) assert(got[i] > 1800 && got[i] < 2700);
      assert(got[6] > 1500 && got[6] < 3400); }
    /* One that slept for long brings no old rights along, one that ran alone for long no old debts. */
    assert(sched_placed(0, 1000000, 1000) == 1000000 - SCHED_BONUS * 1000 && sched_placed(9000000, 1000000, 1000) == 1000000 + SCHED_DEBT * 1000);
    assert(sched_placed(1000500, 1000000, 1000) == 1000500 && sched_placed(5, 100, 1000) == 5);
#define sched_pick(t, n, cur, resume, over) pick(t, V, &M, n, cur, resume, over)
    /* Nothing runnable: stay. */
    { u8 t[] = { 0, 0 }; assert(sched_pick(t, 2, 1, &resume, false) == 1); }
    { u8 a[] = { R, R | H }, b[] = { R, H }; assert(sched_preempts(a, 2, 0)); assert(!sched_preempts(b, 2, 0)); assert(!sched_preempts(a, 2, 1)); }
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
    /* The desktop in its beat is not interrupted by who takes turns, but lends a moment to who goes first anyway; then it goes on. */
    { u8 b = R | H | SCHED_BEATS, t[] = { b, R, R }; sched_lend(t, 3); assert(t[0] == b && !sched_preempts(t, 3, 0));
      u8 s[] = { b, R, R | H }; assert(!sched_preempts(s, 3, 0)); sched_lend(s, 3); assert(sched_preempts(s, 3, 0));
      u32 back = 0; assert(sched_pick(s, 3, 0, &back, false) == 2);
      u8 a[] = { b, R, H }; sched_lend(a, 3); assert(sched_pick(a, 3, 2, &back, true) == 0); }
    /* A picture that takes ten ticks, with twelve threads in the kernel that never pause: it is done in at most
     * twice the time, and they had a third of it. */
    { u8 t[13]; for (int i = 0; i < 13; i++) t[i] = R; u8 beat = SCHED_BEAT; u32 cur = 0, left = 2, need = 10, ticks = 0, others = 0; u64 waited = 0; resume = 0;
      while (need && ticks < 1000) {
          ticks++; left--; bool over = !left;
          if (cur) { others++; if (!beat) waited += 1000; } else { need--; waited = 0; beat = sched_beat_tick(beat); }
          if (sched_desk_due(waited, 1000)) { beat = SCHED_BACK; waited = 0; }
          t[0] = beat ? R | H : R;
          if (over || sched_preempts(t, 13, cur)) { cur = sched_pick(t, 13, cur, &resume, over); left = 2; }
      }
      assert(ticks <= 20 && others >= 3); }
    puts("sched_pick: ok");
    return 0;
}
