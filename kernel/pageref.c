/* CareOS kernel/pageref.c -- reference counts for physical frames that more
 * than one Linux address space may map (copy-on-write after fork).
 * Every frame a Linux address space maps is registered (count 1); a put on
 * count 0 is a bug and is ignored, never a double free. Updates run with
 * interrupts off (user tasks and their faults run on the BSP only). */
#include "pageref.h"

#ifdef HOST_TEST
#include <string.h>
void pmm_free_frame(uint32_t frame);
void *kmalloc(uint64_t n);
void serial_write(const char *s);
#define IRQ_SAVE(f)    ((void)(f))
#define IRQ_RESTORE(f) ((void)(f))
#define pr_memset memset
#else
#include "kernel.h"
#define IRQ_SAVE(f)    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_RESTORE(f) do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)
#define pr_memset kmemset
#endif

static uint16_t *s_ref;
#ifdef HOST_TEST
#define FRAMES PAGEREF_FRAMES
#else
#define FRAMES s_frames
static uint32_t s_frames;
#endif

bool page_ref_init(void) {
    if (s_ref) return true;
#ifndef HOST_TEST
    s_frames = pmm_frame_limit();
#endif
    s_ref = (uint16_t *)kmalloc((uint64_t)FRAMES * sizeof(uint16_t));
    if (!s_ref) return false;
    pr_memset(s_ref, 0, (uint64_t)FRAMES * sizeof(uint16_t));
    return true;
}

void page_ref_get(uint32_t frame) {
    if (!s_ref || frame >= FRAMES) return;
    uint64_t f; IRQ_SAVE(f);
    if (s_ref[frame] < 0xFFFF) s_ref[frame]++;
    IRQ_RESTORE(f);
}

uint32_t page_ref_put(uint32_t frame) {
    if (!s_ref || frame >= FRAMES) { pmm_free_frame(frame); return 0; }
    uint64_t f; IRQ_SAVE(f);
    uint32_t left;
    if (s_ref[frame] == 0) {                 /* already gone: a bug somewhere, never double-free */
        IRQ_RESTORE(f);
        serial_write("[pageref] put on a frame with no owners (ignored)\n");
        return 0;
    }
    left = --s_ref[frame];
    IRQ_RESTORE(f);
    if (left == 0) pmm_free_frame(frame);
    return left;
}

uint32_t page_ref_count(uint32_t frame) {
    return (s_ref && frame < FRAMES) ? s_ref[frame] : 0;
}
