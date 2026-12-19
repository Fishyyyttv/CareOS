#ifndef CAREOS_PERF_STATS_H
#define CAREOS_PERF_STATS_H
#include "pure.h"

#define PERF_WIN 128
typedef struct { u32 v[PERF_WIN]; u32 n; u32 head; } perf_ring_t;
void perf_ring_push(perf_ring_t *r, u32 v);
u32 perf_ring_avg(const perf_ring_t *r);
u32 perf_ring_max(const perf_ring_t *r);
u32 perf_ring_pct(const perf_ring_t *r, u32 pct);

/* Microseconds from a cycle counter whose rate is learnt while it runs. */
typedef struct { u64 base_tsc, base_us, cal_tsc; u32 cal_ms, mhz; } perf_clock_t;
/* Start counting at tsc / ms with a first guess of the rate. */
void perf_clock_start(perf_clock_t *c, u64 tsc, u32 ms, u32 mhz);
/* Set the rate from everything since the start: the longer ago that was, the
 * less the millisecond timer's coarse steps matter. The time never jumps. */
void perf_clock_refine(perf_clock_t *c, u64 tsc, u32 ms);
u64 perf_clock_us(const perf_clock_t *c, u64 tsc);

#endif
