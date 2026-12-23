/* CareOS - include/fpu.h : a program's floating point and vector registers.
 *
 * Where the processor has AVX its wide registers are switched on and kept with
 * the rest (XSAVE, the plain layout: 832 bytes). Programs do not always ask the
 * system whether it keeps them: some only look at the processor. Elsewhere it
 * is FXSAVE's 512 bytes, as ever. AVX-512 stays off. */
#ifndef CAREOS_FPU_H
#define CAREOS_FPU_H
#include "kernel.h"

#define FPU_AREA 1024u                /* room for one, aligned to 64 */
#define FPU_WIDE 832u                 /* what XSAVE fills of it: 512, a header of 64, the upper halves */
extern u32 g_fpu_mask;                /* what XSAVE keeps (x87, SSE, AVX = 7); 0: FXSAVE */
void fpu_init(void);                  /* the first processor, before anybody has registers to lose */
void fpu_init_other(void);            /* every other one; its CR4 is the first one's already */
void fpu_fresh(void *area);           /* what a new program begins with */

static inline void fpu_save(void *a) {
    if (g_fpu_mask) __asm__ volatile ("xsave64 (%0)" : : "r"(a), "a"(g_fpu_mask), "d"(0) : "memory");
    else __asm__ volatile ("fxsave64 (%0)" : : "r"(a) : "memory");
}
static inline void fpu_load(const void *a) {
    if (g_fpu_mask) __asm__ volatile ("xrstor64 (%0)" : : "r"(a), "a"(g_fpu_mask), "d"(0) : "memory");
    else __asm__ volatile ("fxrstor64 (%0)" : : "r"(a) : "memory");
}
#endif
