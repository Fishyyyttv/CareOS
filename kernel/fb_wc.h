/* kernel/fb_wc.h -- which 2 MiB pages of the framebuffer may be write-combined (pure). */
#ifndef CAREOS_FB_WC_H
#define CAREOS_FB_WC_H
#include "pure.h"

typedef struct { u64 start, end; } fb_wc_range_t;   /* 2 MiB aligned, half-open; empty when start >= end */

/* The framebuffer is [fb, fb+size); bar is the start of the PCI memory region
 * (BAR) that holds it, 0 when unknown. The kernel maps memory in 2 MiB pages,
 * so a page the framebuffer only partly covers could also hold another device.
 * A BAR's size is a power of two and it is aligned to that size, so bar alone
 * shows which of those pages are video memory throughout; those are included. */
/* The BAR of one PCI device that starts closest below fb, if it is closer than
 * best; best otherwise. Call it over every device, starting from 0. */
u32 fb_wc_find_bar(const u32 bars[6], u32 fb, u32 best);

fb_wc_range_t fb_wc_range(u32 fb, u32 size, u32 bar);

#endif
