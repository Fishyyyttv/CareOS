/* gui/mip.h -- smaller copies of a window's picture, for zooming out (SSE2, host-tested).
 *
 * Level 1 is half the size, level 2 a quarter, and so on; each is the 2x2 mean
 * of the one above. They are made when asked for, and after a change only the
 * changed part is made again. */
#ifndef CAREOS_MIP_H
#define CAREOS_MIP_H
#include "pure.h"
#include "blit.h"

#define MIP_LEVELS 4u

typedef struct {
    i32 bw, bh;                              /* size of the picture they were made from */
    u32 *px[MIP_LEVELS];                     /* levels 1..4 */
    blit_box_t dirty[MIP_LEVELS];            /* what is out of date, in that level's pixels */
} mip_chain_t;                               /* all zero is an empty chain */

/* (x, y, w, h) of the picture changed. */
void mip_damage(mip_chain_t *m, i32 x, i32 y, i32 w, i32 h);
/* The picture at a level, up to date; level 0 is base itself. NULL: no memory. */
const u32 *mip_level(mip_chain_t *m, const u32 *base, i32 w, i32 h, u32 stride, u32 level,
                     i32 *lw, i32 *lh, u32 *lstride);
void   mip_free(mip_chain_t *m);
size_t mip_bytes(const mip_chain_t *m);

#endif
