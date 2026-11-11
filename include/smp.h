/* CareOS - include/smp.h : symmetric multiprocessing bring-up + job dispatch */
#ifndef CAREOS_SMP_H
#define CAREOS_SMP_H
#include "kernel.h"

#define SMP_MAX_CPUS 8

typedef void (*smp_job_fn)(void *arg);

void smp_init(void);                 /* parse MADT, start application processors */
u32  smp_cpu_count(void);            /* online CPUs including the BSP (1 if SMP off) */
u32  smp_cpu_id(void);               /* index of the calling CPU (0 = BSP) */
/* Queue a job for any AP. Returns 0 on success, -1 if no AP or queue full.
 * Jobs run with interrupts off on an AP and must be self-contained: no heap,
 * no serial, no scheduler calls. */
int  smp_submit(smp_job_fn fn, void *arg);
void smp_wait_all(void);             /* spin until every submitted job finished */
/* Run fn(arg, i) for i in [0,n) split across all CPUs (BSP participates). */
void smp_parallel_for(u32 n, void (*fn)(void *arg, u32 i), void *arg);
u32  smp_jobs_run_on(u32 cpu);       /* statistics: jobs executed by cpu */
void smp_selftest(void);             /* CAREOS_BLK_SELFTEST */
#endif
