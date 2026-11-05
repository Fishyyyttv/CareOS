/* tests/host/test_svga_cmd.c -- VMSVGA UPDATE / RECT_COPY encoding, clamping, cap gating. */
#include "pure.h"
#include "svga_cmd.h"
#include <assert.h>

static u32 mem[64];
static svga_fifo_t f;
static void fresh(void) { memset(mem, 0, sizeof mem); svga_fifo_init(&f, mem, sizeof mem, SVGA_FIFO_HDR_BYTES); }
#define W(i) mem[SVGA_FIFO_HDR_BYTES / 4 + (i)]
#define EMITTED() (mem[SVGA_FIFO_NEXT_CMD] - SVGA_FIFO_HDR_BYTES)

static void test_update_clamps_to_screen(void) {
    fresh();
    assert(svga_cmd_update(&f, -5, -5, 20, 20, 100, 100));
    assert(EMITTED() == 20);
    assert(W(0) == SVGA_CMD_UPDATE && W(1) == 0 && W(2) == 0 && W(3) == 15 && W(4) == 15);
}
static void test_update_zero_size_emits_nothing(void) {
    fresh();
    assert(!svga_cmd_update(&f, 10, 10, 0, 5, 100, 100));
    assert(!svga_cmd_update(&f, 10, 10, 5, -1, 100, 100));
    assert(EMITTED() == 0);
}
static void test_update_offscreen_emits_nothing(void) {
    fresh();
    assert(!svga_cmd_update(&f, 100, 0, 10, 10, 100, 100));
    assert(!svga_cmd_update(&f, -30, 0, 10, 10, 100, 100));
    assert(EMITTED() == 0);
}
static void test_rect_copy_requires_cap(void) {
    fresh();
    assert(!svga_cmd_rect_copy(&f, 0, 0, 0, 10, 10, 20, 20, 100, 100));
    assert(EMITTED() == 0);
    assert(svga_cmd_rect_copy(&f, SVGA_CAP_RECT_COPY, 0, 0, 10, 10, 20, 20, 100, 100));
    assert(EMITTED() == 28 && W(0) == SVGA_CMD_RECT_COPY);
    assert(W(1) == 0 && W(2) == 0 && W(3) == 10 && W(4) == 10 && W(5) == 20 && W(6) == 20);
}
static void test_rect_copy_clamps_both_rects(void) {
    fresh();   /* src starts 5 px off the left edge: src clips, dst shifts with it */
    assert(svga_cmd_rect_copy(&f, SVGA_CAP_RECT_COPY, -5, 0, 10, 0, 20, 10, 100, 100));
    assert(W(1) == 0 && W(3) == 15 && W(5) == 15 && W(6) == 10);
    fresh();   /* dst runs off the right edge */
    assert(svga_cmd_rect_copy(&f, SVGA_CAP_RECT_COPY, 0, 0, 90, 0, 20, 10, 100, 100));
    assert(W(5) == 10);
}

static void test_define_gmr2(void) {
    fresh();
    assert(svga_cmd_define_gmr2(&f, 0, 2025));
    assert(EMITTED() == 12 && W(0) == SVGA_CMD_DEFINE_GMR2 && W(1) == 0 && W(2) == 2025);
}
static u32 bigmem[16384];                  /* 64 KiB fake FIFO for large commands */
static void test_remap_gmr2_contiguous_single_command(void) {
    memset(bigmem, 0, sizeof bigmem);
    svga_fifo_t b; assert(svga_fifo_init(&b, bigmem, sizeof bigmem, SVGA_FIFO_HDR_BYTES));
    assert(svga_cmd_remap_gmr2_contig(&b, 0, 0x400, 2026));            /* 1080p backbuffer */
    u32 *c = &bigmem[SVGA_FIFO_HDR_BYTES / 4];
    assert(bigmem[SVGA_FIFO_NEXT_CMD] - SVGA_FIFO_HDR_BYTES == 20 + 4 * 2026);
    assert(c[0] == SVGA_CMD_REMAP_GMR2 && c[1] == 0 && c[2] == 0 /* PPN32 */ && c[3] == 0 && c[4] == 2026);
    assert(c[5] == 0x400 && c[5 + 1000] == 0x400 + 1000 && c[5 + 2025] == 0x400 + 2025);
}
static void test_remap_gmr2_wraps_ring(void) {
    memset(bigmem, 0, sizeof bigmem);
    svga_fifo_t b; assert(svga_fifo_init(&b, bigmem, sizeof bigmem, SVGA_FIFO_HDR_BYTES));
    b.next = sizeof bigmem - 100; bigmem[SVGA_FIFO_NEXT_CMD] = b.next; bigmem[SVGA_FIFO_STOP] = b.next;
    assert(svga_cmd_remap_gmr2_contig(&b, 0, 7, 100));                  /* straddles MAX */
    assert(bigmem[(sizeof bigmem - 100) / 4] == SVGA_CMD_REMAP_GMR2);
    u32 total = 20 + 4 * 100, head = 100;
    assert(bigmem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES + (total - head));
    assert(bigmem[SVGA_FIFO_HDR_BYTES / 4 + (total - head) / 4 - 1] == 7 + 99);   /* last ppn after the wrap */
}
static void test_remap_gmr2_rejects_bad_counts(void) {
    fresh();
    assert(!svga_cmd_remap_gmr2_contig(&f, 0, 1, 0));
    assert(!svga_cmd_remap_gmr2_contig(&f, 0, 1, SVGA_GMR_MAX_PAGES + 1));
    assert(!svga_cmd_remap_gmr2_contig(&f, 0, 1, 100));                 /* 64-word test ring is too small */
    assert(EMITTED() == 0 && !f.failed);                                /* too big is not a wedged device */
}
static void test_define_gmrfb(void) {
    fresh();
    assert(svga_cmd_define_gmrfb(&f, 0, 0x30, 7680));
    assert(EMITTED() == 20 && W(0) == SVGA_CMD_DEFINE_GMRFB);
    assert(W(1) == 0 && W(2) == 0x30 && W(3) == 7680 && W(4) == (32u | (24u << 8)));
}
static void test_blit_gmrfb_clamps(void) {
    fresh();
    assert(svga_cmd_blit_gmrfb(&f, -5, 10, 30, 20, 0, 100, 100));
    assert(EMITTED() == 32 && W(0) == SVGA_CMD_BLIT_GMRFB_TO_SCREEN);
    assert(W(1) == 0 && W(2) == 10);                     /* srcOrigin follows the clip */
    assert(W(3) == 0 && W(4) == 10 && W(5) == 25 && W(6) == 30 && W(7) == 0);
    fresh();
    assert(svga_cmd_blit_gmrfb(&f, 90, 90, 50, 50, 0xFFFFFFFFu, 100, 100));
    assert(W(1) == 90 && W(2) == 90 && W(5) == 100 && W(6) == 100 && W(7) == 0xFFFFFFFFu);
}
static void test_blit_gmrfb_offscreen_emits_nothing(void) {
    fresh();
    assert(!svga_cmd_blit_gmrfb(&f, 100, 0, 10, 10, 0, 100, 100));
    assert(!svga_cmd_blit_gmrfb(&f, 0, 0, 0, 10, 0, 100, 100));
    assert(EMITTED() == 0);
}

int main(void) {
    test_update_clamps_to_screen();
    test_update_zero_size_emits_nothing();
    test_update_offscreen_emits_nothing();
    test_rect_copy_requires_cap();
    test_rect_copy_clamps_both_rects();
    test_define_gmr2();
    test_remap_gmr2_contiguous_single_command();
    test_remap_gmr2_wraps_ring();
    test_remap_gmr2_rejects_bad_counts();
    test_define_gmrfb();
    test_blit_gmrfb_clamps();
    test_blit_gmrfb_offscreen_emits_nothing();
    puts("svga_cmd: ok");
    return 0;
}
