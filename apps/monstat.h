/* apps/monstat.h -- the arithmetic behind Monitor (pure; tests/host/test_monstat.c). */
#ifndef CAREOS_MONSTAT_H
#define CAREOS_MONSTAT_H
#include "pure.h"

/* part of whole as a rounded percentage, 0..100 (whole 0 gives 0). */
u32 ms_pct(u64 part, u64 whole);
/* Bytes per second between two samples of a wrapping u32 counter. */
u32 ms_rate(u32 prev, u32 cur, u32 dt_ms);
/* "0 B/s", "512 B/s", "12.3 KB/s", "1.2 MB/s". */
void ms_rate_str(u32 bytes_per_s, char *out);
/* "45 s", "5 min 12 s", "2 h 05 min", "3 d 4 h". */
void ms_uptime_str(u32 seconds, char *out);

/* Sixty samples (one a second), oldest first through ms_hist_at. */
#define MS_HIST 60
typedef struct { u32 v[MS_HIST]; u32 pos, n; } ms_hist_t;
void ms_hist_push(ms_hist_t *h, u32 v);
u32  ms_hist_at(const ms_hist_t *h, u32 i);   /* 0 = oldest of the n kept */
u32  ms_hist_last(const ms_hist_t *h);
u32  ms_hist_max(const ms_hist_t *h);

/* Processes table: sort rows by a column, keeping ties in id order. */
typedef struct { u32 id; char name[32]; u32 cpu_x10; u32 mem_kb; u8 state; bool is_window; u32 ref; } ms_proc_t;
enum { MS_SORT_NAME = 0, MS_SORT_CPU, MS_SORT_MEM, MS_SORT_STATE, MS_SORT_ID };
void ms_sort(ms_proc_t *rows, u32 n, u32 key, bool desc);

/* Per-task CPU share from tick counters sampled twice: ticks used by the
 * task over all ticks that passed, in tenths of a percent (0..1000). */
u32 ms_share_x10(u32 prev_ticks, u32 cur_ticks, u32 elapsed_ticks);

#endif
