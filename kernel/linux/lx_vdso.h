/* CareOS kernel/linux/lx_vdso.h -- the page the kernel's clock is read from,
 * by Linux programs themselves (kernel/linux/vdso/) without a call. */
#ifndef CAREOS_LX_VDSO_H
#define CAREOS_LX_VDSO_H
typedef struct {
    volatile unsigned int seq;              /* odd: being written */
    unsigned int per_us;                    /* counter steps a microsecond; 0: ask the kernel */
    unsigned long long tsc, us;             /* the last tick: the counter, and microseconds since boot */
    unsigned long long epoch_us;            /* boot, as wall time; 0: ask the kernel */
    unsigned int tick_us, pad;
} lx_vvar_t;
#endif
