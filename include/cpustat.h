/* include/cpustat.h -- how busy each processor is, and each task.
 *
 * CPU 0 (the one that takes the timer): every tick asks what the interrupted
 * code was doing. If it was sitting in `hlt` (the byte before the saved RIP is
 * 0xF4, kernel mode) the tick counts as idle, else busy, and the idle tick is
 * also charged against the task that was halted (the GUI loop halts when it
 * has nothing to draw), so a task's busy share is its ticks minus its idle
 * ticks. Other CPUs (make SMP=1) only run jobs; they count the TSC cycles
 * spent in jobs against the cycles since they started. One add per tick. */
#ifndef CAREOS_CPUSTAT_H
#define CAREOS_CPUSTAT_H
#include "kernel.h"

void cpustat_tick(const registers_t *r, u32 task_idx);   /* scheduler, every timer tick */
void cpustat_tick_idle(u32 task_idx);                    /* the same, where it is known to idle */
u32  cpustat_cpus(void);
/* Monotonic busy and total counters for a CPU (ticks for CPU 0, TSC cycles
 * for the others); compare two samples. False if the CPU is not there. */
bool cpustat_sample(u32 cpu, u64 *busy, u64 *total);
u32  cpustat_task_idle(u32 task_idx);   /* idle ticks charged to a task slot */

/* SMP: the AP loop reports its job cycles (kernel/smp.c). */
void cpustat_ap_start(u32 cpu, u64 tsc);
void cpustat_ap_busy(u32 cpu, u64 cycles);
#endif
