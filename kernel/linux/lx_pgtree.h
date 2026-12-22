/* CareOS kernel/linux/lx_pgtree.h -- the pages of a file that is written: a
 * radix tree of 512-way nodes. Leaves hold frame numbers (0 = nothing there)
 * with a mark for "newer than the disk"; interior nodes hold pointers. The tree
 * grows a level only when a page lands past what it covers, so a sparse file
 * costs nodes for the pages it has. Depth 3 covers 2^36 pages. Interrupts off
 * is the lock, here and for the slots it hands out. */
#ifndef CAREOS_LX_PGTREE_H
#define CAREOS_LX_PGTREE_H
#include "kernel.h"

#define LX_PG_DIRTY 0x80000000u
#define LX_PG_FRAME(s) ((s) & 0x7FFFFFFFu)
typedef struct { void *top; u32 depth, pages, dirty; } lx_pgtree_t;

u32 *lx_pg_slot(lx_pgtree_t *t, u64 i, bool make);      /* made with its path if make is set; NULL when none */
void lx_pg_drop(lx_pgtree_t *t, u64 keep);              /* pages from `keep` on go */
u32  lx_pg_next(lx_pgtree_t *t, u64 *i, u32 want);      /* the first page from *i on with the bits `want`: its slot's value, 0 = none */
u32  lx_pg_shrink(lx_pgtree_t *t);                      /* pages the disk has and nobody else uses go; how many */
#endif
