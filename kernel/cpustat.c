/* kernel/cpustat.c -- per-CPU and per-task busy time (see include/cpustat.h). */
#include "cpustat.h"
#include "smp.h"

static volatile u64 s_ticks, s_idle;
static volatile u32 s_task_idle[MAX_TASKS];
static volatile u64 s_ap_start[SMP_MAX_CPUS], s_ap_busy[SMP_MAX_CPUS];

static inline u64 rdtsc64(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

#ifdef CAREOS_QA_WL
u64 cpustat_prof[1000]; u32 cpustat_prof_n = 1000;   /* where the ticks found CPU 0, while n < 1000 */
#endif
#ifdef CAREOS_QA_WL
u64 cpustat_frame[48]; u32 cpustat_frame_n;            /* where the ticks found the desktop in this frame */
#endif
void cpustat_tick(const registers_t *r, u32 task_idx) {
    s_ticks++;
#ifdef CAREOS_QA_WL
    if (r && !task_idx && cpustat_frame_n < 48) cpustat_frame[cpustat_frame_n++] = r->rip;
    if (r && cpustat_prof_n < 1000) cpustat_prof[cpustat_prof_n++] = (r->cs & 3u) ? 1 : *(const volatile u8 *)(uintptr_t)(r->rip - 1) == 0xF4 ? 0 : r->rip;
#endif
    if (!r || (r->cs & 3u) != 0 || r->rip < 0x1000) return;      /* user code: busy */
    if (*(const volatile u8 *)(uintptr_t)(r->rip - 1) == 0xF4) {
        s_idle++;
        if (task_idx < MAX_TASKS) s_task_idle[task_idx]++;
    }
}

void cpustat_tick_idle(u32 task_idx) {
    s_ticks++; s_idle++;
    if (task_idx < MAX_TASKS) s_task_idle[task_idx]++;
#ifdef CAREOS_QA_WL
    if (cpustat_prof_n < 1000) cpustat_prof[cpustat_prof_n++] = 0;
#endif
}

u32 cpustat_cpus(void) { u32 n = smp_cpu_count(); return n ? (n > SMP_MAX_CPUS ? SMP_MAX_CPUS : n) : 1; }

bool cpustat_sample(u32 cpu, u64 *busy, u64 *total) {
    if (cpu == 0) { u64 t = s_ticks, i = s_idle; *total = t; *busy = t - (i < t ? i : t); return true; }
    if (cpu >= cpustat_cpus() || !s_ap_start[cpu]) return false;
    *total = rdtsc64() - s_ap_start[cpu];
    *busy = s_ap_busy[cpu];
    return true;
}

u32 cpustat_task_idle(u32 idx) { return idx < MAX_TASKS ? s_task_idle[idx] : 0; }

void cpustat_ap_start(u32 cpu, u64 tsc) { if (cpu < SMP_MAX_CPUS) s_ap_start[cpu] = tsc ? tsc : 1; }
void cpustat_ap_busy(u32 cpu, u64 cycles) { if (cpu < SMP_MAX_CPUS) s_ap_busy[cpu] += cycles; }
