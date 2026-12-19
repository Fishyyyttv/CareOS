#include "pure.h"
#include "perf_stats.h"
#include <assert.h>

static void test_empty(void) {
    perf_ring_t r = {0};
    assert(perf_ring_avg(&r) == 0 && perf_ring_max(&r) == 0 && perf_ring_pct(&r, 95) == 0);
}
static void test_avg_max(void) {
    perf_ring_t r = {0};
    for (u32 i = 1; i <= 10; i++) perf_ring_push(&r, i * 1000);
    assert(perf_ring_avg(&r) == 5500 && perf_ring_max(&r) == 10000);
}
static void test_wraps_keeps_latest(void) {
    perf_ring_t r = {0};
    for (u32 i = 0; i < PERF_WIN; i++) perf_ring_push(&r, 99999);
    for (u32 i = 0; i < PERF_WIN; i++) perf_ring_push(&r, 10);
    assert(r.n == PERF_WIN && perf_ring_max(&r) == 10);
}
static void test_p95(void) {
    perf_ring_t r = {0};
    for (u32 i = 1; i <= 100; i++) perf_ring_push(&r, i);
    assert(perf_ring_pct(&r, 95) == 95 && perf_ring_pct(&r, 100) == 100 && perf_ring_pct(&r, 0) == 1);
}
/* The timer steps 4 ms at a time, so a 50 ms calibration read 11 % fast. */
static void test_clock_rate_is_learnt(void) {
    perf_clock_t c; perf_clock_start(&c, 1000, 500, 4318);
    assert(perf_clock_us(&c, 1000 + 4318) == 1);
    perf_clock_refine(&c, 1000 + 3893ull * 1000 * 4000, 500 + 4000);
    assert(c.mhz == 3893);
}
static void test_clock_never_jumps(void) {
    perf_clock_t c; perf_clock_start(&c, 0, 0, 4318);
    u64 at = 3893ull * 1000 * 4000, before = perf_clock_us(&c, at);
    perf_clock_refine(&c, at, 4000);
    assert(perf_clock_us(&c, at) == before);
    assert(perf_clock_us(&c, at + 3893 * 250) == before + 250);
}
static void test_clock_ignores_a_stopped_timer(void) {
    perf_clock_t c; perf_clock_start(&c, 0, 7, 3000);
    perf_clock_refine(&c, 5000000, 7);
    assert(c.mhz == 3000);
    perf_clock_refine(&c, 100, 9);              /* would round to 0 MHz */
    assert(c.mhz == 3000);
    perf_clock_start(&c, 0, 0, 0);
    assert(perf_clock_us(&c, 5) == 5);          /* never divides by 0 */
}
int main(void) {
    test_clock_rate_is_learnt(); test_clock_never_jumps(); test_clock_ignores_a_stopped_timer();
    test_empty(); test_avg_max(); test_wraps_keeps_latest(); test_p95();
    puts("perf_stats OK");
    return 0;
}
