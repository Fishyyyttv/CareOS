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

/* Threads of Linux programs on the other processors (only their own code: see
 * kernel/smp.c). For the scheduler, on the BSP, interrupts off. */
#define SMP_VEC_BSP 0xF1
#define SMP_VEC_FINE 0xF2            /* the BSP's own timer: someone is due between two ticks */
#define SMP_PULLED  0xF0             /* int_no of a frame that was only brought back */
u32  smp_user_cpus(void);            /* how many of them; they are 1 .. n. 0: programs run on the BSP */
#ifdef CAREOS_SMP
enum { SMP_BSP_LOOKS, SMP_BSP_ASLEEP, SMP_BSP_BUSY };   /* LOOKS: it notices by itself, or soon */
extern volatile u32 smp_bsp_mode;
extern u64 smp_spin;
void smp_user_run(u32 cpu, registers_t *frame, void *sse, u64 cr3, u64 fs, u64 gs);
bool smp_user_back(u32 cpu);         /* what it was given has come back (or it has nothing) */
bool smp_user_awake(u32 cpu);
u64  smp_user_cr2(u32 cpu);
void smp_user_pull(u32 cpu);         /* bring it back soon */
void smp_self_kick(void);
u32  sched_last_cpu(void);           /* scheduler.c: counted as programs see them, from 0 */
void smp_bsp_eoi(void);
void smp_bsp_heard(void);            /* first thing when rung: who comes back from now on rings again */
bool smp_peek(u64 at, u32 *v);       /* on another processor: a word of the program that runs there */
void smp_fine_tick(void);            /* every tick: measures that timer at first */
bool smp_fine_arm(u32 us);           /* once, in so many microseconds; false: cannot */
u32  smp_vm_stop(u64 cr3);           /* around every change that takes something away from a program's pages */
void smp_vm_go(u32 who);
#else
static inline u32  smp_vm_stop(u64 cr3) { (void)cr3; return 0; }
static inline void smp_vm_go(u32 who) { (void)who; }
#endif
#endif
