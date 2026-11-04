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

int main(void) {
    test_update_clamps_to_screen();
    test_update_zero_size_emits_nothing();
    test_update_offscreen_emits_nothing();
    test_rect_copy_requires_cap();
    test_rect_copy_clamps_both_rects();
    puts("svga_cmd: ok");
    return 0;
}
