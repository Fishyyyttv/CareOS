#include "pure.h"
#include "fb_wc.h"
#include <assert.h>

#define MB2 0x200000ull
#define FB 0xE0000000u
#define FULL_HD (1920u * 1080u * 4u)        /* 7.9 MiB: the last 2 MiB page is only partly framebuffer */

static void expect(fb_wc_range_t r, u64 start, u64 end) {
    if (r.start != start || r.end != end) {
        printf("got %llx..%llx want %llx..%llx\n", (unsigned long long)r.start, (unsigned long long)r.end,
               (unsigned long long)start, (unsigned long long)end);
        assert(0);
    }
}
/* The bottom of a 1080p screen (the Shelf) sits in a partly covered page. */
static void test_bottom_of_the_screen_is_included(void) { expect(fb_wc_range(FB, FULL_HD, FB), FB, FB + 4 * MB2); }
/* VirtualBox boots at 640x480, which is less than one page. */
static void test_small_mode_gets_one_page(void) { expect(fb_wc_range(FB, 640 * 480 * 4, FB), FB, FB + MB2); }
/* Unknown region: the rest of a boundary page may belong to another device. */
static void test_unknown_region_keeps_whole_pages_only(void) { expect(fb_wc_range(FB, FULL_HD, 0), FB, FB + 3 * MB2); }
/* 256 KiB proves only a 256 KiB region, so nothing about its page. */
static void test_region_that_may_be_smaller_than_a_page(void) {
    fb_wc_range_t r = fb_wc_range(FB, 320 * 200 * 4, FB);
    assert(r.start >= r.end);
}
/* No region holding this much memory can start here: do not trust it. */
static void test_misaligned_region_is_not_trusted(void) {
    expect(fb_wc_range(0xE0100000u, 0x700000u, 0xE0100000u), 0xE0200000u, FB + 4 * MB2);
}
static void test_framebuffer_offset_into_its_region(void) {
    expect(fb_wc_range(0xE0100000u, 0x600000u, FB), FB, FB + 4 * MB2);
}
static void test_region_above_the_framebuffer_is_ignored(void) {
    expect(fb_wc_range(FB, FULL_HD, 0xF0000000u), FB, FB + 3 * MB2);
}
static void test_ends_at_4gb(void) { expect(fb_wc_range(0xFF800000u, FULL_HD, 0xFF800000u), 0xFF800000u, 0x100000000ull); }
static void test_find_bar(void) {
    const u32 net[6] = { 0xDFFE0000u, 0x0000C001u, 0, 0, 0, 0 };
    const u32 vga[6] = { 0x0000C041u, 0xE0000008u, 0xF0000000u, 0, 0, 0 };   /* ports, VRAM (prefetchable), FIFO */
    u32 best = fb_wc_find_bar(vga, 0xE0000000u, 0);
    assert(best == 0xE0000000u);
    assert(fb_wc_find_bar(net, 0xE0000000u, best) == 0xE0000000u);
    assert(fb_wc_find_bar(net, 0xE0000000u, 0) == 0xDFFE0000u);   /* only the nearest below wins */
}
static void test_find_bar_64bit(void) {
    const u32 low[6]  = { 0xD000000Cu, 0, 0xF0000004u, 0, 0, 0 };
    const u32 high[6] = { 0xD000000Cu, 0x38u, 0, 0, 0, 0 };       /* 0x38_D0000000 is not 0xD0000000 */
    assert(fb_wc_find_bar(low, 0xD0000000u, 0) == 0xD0000000u);
    assert(fb_wc_find_bar(high, 0xD0000000u, 0) == 0);
}
int main(void) {
    test_find_bar(); test_find_bar_64bit();
    test_bottom_of_the_screen_is_included(); test_small_mode_gets_one_page();
    test_unknown_region_keeps_whole_pages_only(); test_region_that_may_be_smaller_than_a_page();
    test_misaligned_region_is_not_trusted(); test_framebuffer_offset_into_its_region();
    test_region_above_the_framebuffer_is_ignored(); test_ends_at_4gb();
    puts("fb_wc OK"); return 0;
}
