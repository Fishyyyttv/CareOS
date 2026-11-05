/* drivers/svga_fifo.c -- VMSVGA command FIFO ring producer (pure; host-tested).
 * The host consumes from STOP to NEXT_CMD, wrapping at MAX. A command that
 * would cross MAX is staged in a bounce buffer and split across the wrap.
 * The producer owns NEXT (kept in the struct, published to NEXT_CMD) and never
 * trusts STOP: it comes from device memory, so it is range- and alignment-checked
 * on every read and a bad value makes reserve fail (the caller treats that as a
 * wedged device). */
#include "svga_fifo.h"

bool svga_fifo_init(svga_fifo_t *f, volatile u32 *mem, u32 size_bytes, u32 min_bytes) {
    if (min_bytes < SVGA_FIFO_HDR_BYTES) min_bytes = SVGA_FIFO_HDR_BYTES;
    if ((min_bytes & 3) || (size_bytes & 3)) return false;
    if (min_bytes >= size_bytes || size_bytes - min_bytes < SVGA_FIFO_MIN_RING) return false;
    f->mem = mem;
    f->min = min_bytes;
    f->max = size_bytes;
    f->next = min_bytes;
    f->pending = 0;
    f->bounced = false;
    f->failed = false;
    mem[SVGA_FIFO_MIN]      = f->min;
    mem[SVGA_FIFO_MAX]      = f->max;
    mem[SVGA_FIFO_NEXT_CMD] = f->min;
    mem[SVGA_FIFO_STOP]     = f->min;
    return true;
}

static bool stop_valid(const svga_fifo_t *f, u32 stop) {
    return stop >= f->min && stop < f->max && !(stop & 3);
}

/* Free bytes between producer and consumer, keeping one word so a full ring
 * is never confused with an empty one. */
static u32 fifo_free(const svga_fifo_t *f, u32 next, u32 stop) {
    u32 ring = f->max - f->min;
    u32 used = next >= stop ? next - stop : ring - (stop - next);
    return ring - used - 4;
}

u32 *svga_fifo_reserve(svga_fifo_t *f, u32 nbytes, u32 spin_limit) {
    if (nbytes == 0 || nbytes > SVGA_FIFO_MAX_CMD || (nbytes & 3) || f->pending) return NULL;
    if (nbytes + 4 > f->max - f->min) return NULL;       /* can never fit this ring; not a wedged device */
    u32 next = f->next;
    for (;;) {
        u32 stop = f->mem[SVGA_FIFO_STOP];
        if (!stop_valid(f, stop)) { f->failed = true; return NULL; }   /* device state is garbage */
        if (fifo_free(f, next, stop) >= nbytes) break;
        if (spin_limit-- == 0) { f->failed = true; return NULL; }
    }
    f->failed = false;
    f->pending = nbytes;
    f->bounced = next + nbytes > f->max;
    if (f->bounced) return f->bounce;
    return (u32 *)(uintptr_t)&f->mem[next / 4];
}

void svga_fifo_commit(svga_fifo_t *f, u32 nbytes) {
    if (!f->pending) return;
    if (nbytes > f->pending) { f->pending = 0; f->bounced = false; return; }   /* bad commit: drop it */
    u32 next = f->next;
    if (f->bounced) {
        u32 head = f->max - next;                  /* bytes that fit before MAX */
        if (head > nbytes) head = nbytes;
        for (u32 i = 0; i < head / 4; i++) f->mem[next / 4 + i] = f->bounce[i];
        for (u32 i = 0; i < (nbytes - head) / 4; i++) f->mem[f->min / 4 + i] = f->bounce[head / 4 + i];
        next = nbytes > head ? f->min + (nbytes - head) : next + head;
    } else {
        next += nbytes;
    }
    if (next >= f->max) next = f->min;
    f->next = next;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);       /* data before the NEXT_CMD publish */
    f->mem[SVGA_FIFO_NEXT_CMD] = next;
    f->pending = 0;
    f->bounced = false;
}
