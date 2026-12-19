/* kernel/fb_wc.c -- which 2 MiB pages of the framebuffer may be write-combined (pure). */
#include "fb_wc.h"

#define PAGE_2M 0x200000ull

u32 fb_wc_find_bar(const u32 bars[6], u32 fb, u32 best) {
    for (int i = 0; i < 6; i++) {
        u32 b = bars[i];
        if (b & 1u) continue;                         /* I/O ports */
        bool is64 = ((b >> 1) & 3u) == 2u;
        bool high = is64 && i < 5 && bars[i + 1];     /* above 4 GiB */
        u32 base = b & ~0xFu;
        if (!high && base && base <= fb && base > best) best = base;
        if (is64) i++;                                /* its upper half is not a BAR */
    }
    return best;
}

fb_wc_range_t fb_wc_range(u32 fb, u32 size, u32 bar) {
    u64 a = fb, b = (u64)fb + size;
    fb_wc_range_t r = { (a + PAGE_2M - 1) & ~(PAGE_2M - 1), b & ~(PAGE_2M - 1) };
    if (bar && bar <= fb) {
        u64 region = 1;
        while (region < b - bar) region <<= 1;        /* the smallest BAR that holds it */
        if (region >= PAGE_2M && !(bar & (region - 1))) {
            r.start = a & ~(PAGE_2M - 1);
            r.end = (b + PAGE_2M - 1) & ~(PAGE_2M - 1);
        }
    }
    if (r.end > 0x100000000ull) r.end = 0x100000000ull;
    return r;
}
