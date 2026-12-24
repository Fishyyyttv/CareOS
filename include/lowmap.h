/* CareOS include/lowmap.h -- programs built for one address.
 *
 * node, gcc and Go's tools want to be at 0x400000, where the kernel's own view of memory is.
 * Such a program has two page maps. In the kernel's (the usual one) its low addresses are found
 * LOW_BASE higher, and 0 .. 512 GB is the kernel's. In its twin, which is only in force while
 * the program's own code runs, on another processor, they are where the program expects them.
 * What a processor needs to get from one to the other (kernel/smp.c: entry code, tables,
 * stacks) is seen at HIGH_ALIAS as well, in every map, out of the program's reach.
 * Entry LOW_TWIN of a map, never "present", names the other one; in the twin with bit 1 set. */
#ifndef CAREOS_LOWMAP_H
#define CAREOS_LOWMAP_H
#include "kernel.h"
#define LOW_SLOT   2
#define LOW_BASE   ((u64)LOW_SLOT << 39)
#define LOW_SIZE   0x100000000ULL
#define LOW_FIRST  0x10000ULL            /* below it nothing is ever mapped */
#define ALIAS_SLOT 256
#define HIGH_ALIAS 0xFFFF800000000000ULL
#define LOW_TWIN   257
static inline bool low_has(u64 cr3) { return cr3 && ((const volatile u64 *)(uintptr_t)cr3)[LOW_TWIN]; }
/* An address the program names, as the kernel sees it; and back. Others stay as they are. */
static inline u64 low_in(u64 cr3, u64 a)  { return a < LOW_SIZE && low_has(cr3) ? a + LOW_BASE : a; }
static inline u64 low_out(u64 cr3, u64 a) { return a - LOW_BASE < LOW_SIZE && low_has(cr3) ? a - LOW_BASE : a; }
#endif
