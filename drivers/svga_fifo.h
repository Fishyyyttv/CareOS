/* drivers/svga_fifo.h -- VMSVGA command FIFO ring producer (pure; host-tested). */
#ifndef SVGA_FIFO_H
#define SVGA_FIFO_H
#include "pure.h"

#define SVGA_FIFO_MIN      0   /* header word indexes */
#define SVGA_FIFO_MAX      1
#define SVGA_FIFO_NEXT_CMD 2
#define SVGA_FIFO_STOP     3
#define SVGA_FIFO_HDR_BYTES 16
#define SVGA_FIFO_MAX_CMD  16384 /* largest command this producer accepts (a GMR page list) */
#define SVGA_FIFO_MIN_RING 128   /* smallest ring init accepts */

typedef struct {
    volatile u32 *mem;
    u32 min, max;                       /* byte offsets of the ring [min,max) */
    u32 next;                           /* producer position, owned here */
    u32 bounce[SVGA_FIFO_MAX_CMD / 4];
    u32 pending;                        /* bytes handed out by reserve */
    bool bounced;
    bool failed;                        /* last reserve gave up: host wedged or STOP garbage */
} svga_fifo_t;

/* min_bytes: first command byte. >= SVGA_FIFO_HDR_BYTES; with CAP_EXTENDED_FIFO it
 * must be SVGA_REG_MEM_REGS * 4 so the device keeps its registers intact. */
bool  svga_fifo_init(svga_fifo_t *f, volatile u32 *mem, u32 size_bytes, u32 min_bytes);   /* false: bad geometry */
u32  *svga_fifo_reserve(svga_fifo_t *f, u32 nbytes, u32 spin_limit);
void  svga_fifo_commit(svga_fifo_t *f, u32 nbytes);
#endif
