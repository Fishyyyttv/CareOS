/* tests/host/test_svga_fifo.c -- VMSVGA FIFO ring: advance, wrap, full, order. */
#include "pure.h"
#include "svga_fifo.h"
#include <assert.h>

static u32 mem[64];                     /* 256-byte fake FIFO: header + ring */

static void fresh(svga_fifo_t *f) { memset(mem, 0, sizeof mem); svga_fifo_init(f, mem, sizeof mem, SVGA_FIFO_HDR_BYTES); }

static void test_fifo_reserve_commit_advances_next_cmd(void) {
    svga_fifo_t f; fresh(&f);
    assert(mem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES);
    u32 *p = svga_fifo_reserve(&f, 20, 10);
    assert(p == &mem[SVGA_FIFO_HDR_BYTES / 4]);
    for (int i = 0; i < 5; i++) p[i] = 100 + i;
    svga_fifo_commit(&f, 20);
    assert(mem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES + 20);
    assert(mem[SVGA_FIFO_HDR_BYTES / 4 + 4] == 104);
}

static void test_fifo_wraps_at_max(void) {
    svga_fifo_t f; fresh(&f);
    u32 ring = sizeof mem - SVGA_FIFO_HDR_BYTES;     /* 240 */
    for (u32 sent = 0; sent < ring; sent += 24) {    /* 10 x 24 = 240: exactly fills to max */
        u32 *p = svga_fifo_reserve(&f, 24, 10); assert(p);
        svga_fifo_commit(&f, 24);
        mem[SVGA_FIFO_STOP] = mem[SVGA_FIFO_NEXT_CMD];   /* host drains */
    }
    assert(mem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES);   /* wrapped to min */
}

static void test_fifo_full_returns_null_after_spin_limit(void) {
    svga_fifo_t f; fresh(&f);
    int n = 0;
    while (svga_fifo_reserve(&f, 24, 3)) { svga_fifo_commit(&f, 24); n++; assert(n < 20); }
    assert(n > 0 && n < 10);            /* host never advances STOP: ring fills, then NULL */
    assert(f.failed);                    /* gave up waiting on the host */
}

static void test_fifo_wrapped_command_bytes_in_order(void) {
    svga_fifo_t f; fresh(&f);
    f.next = sizeof mem - 8;                         /* producer 8 bytes before max */
    mem[SVGA_FIFO_NEXT_CMD] = sizeof mem - 8;
    mem[SVGA_FIFO_STOP]     = sizeof mem - 8;        /* empty ring */
    u32 *p = svga_fifo_reserve(&f, 24, 10); assert(p);
    for (int i = 0; i < 6; i++) p[i] = 0xA0 + i;
    svga_fifo_commit(&f, 24);
    assert(mem[(sizeof mem - 8) / 4 + 0] == 0xA0);   /* first 8 bytes at the tail */
    assert(mem[(sizeof mem - 8) / 4 + 1] == 0xA1);
    assert(mem[SVGA_FIFO_HDR_BYTES / 4 + 0] == 0xA2);/* rest continues at min */
    assert(mem[SVGA_FIFO_HDR_BYTES / 4 + 3] == 0xA5);
    assert(mem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES + 16);
}

static void test_fifo_min_leaves_device_registers_alone(void) {
    /* EXTENDED_FIFO: the device owns words [0, min/4); commands must never land there. */
    svga_fifo_t f; memset(mem, 0, sizeof mem); svga_fifo_init(&f, mem, sizeof mem, 64);
    assert(mem[SVGA_FIFO_MIN] == 64 && mem[SVGA_FIFO_NEXT_CMD] == 64 && mem[SVGA_FIFO_STOP] == 64);
    u32 *p = svga_fifo_reserve(&f, 24, 10);
    assert(p == &mem[64 / 4]);
    svga_fifo_commit(&f, 24);
    for (int i = 0; i < 40; i++) {               /* wrap repeatedly, host draining */
        p = svga_fifo_reserve(&f, 24, 10); assert(p && ((u32)(p - (u32 *)mem) >= 64 / 4 || p == f.bounce));
        svga_fifo_commit(&f, 24);
        mem[SVGA_FIFO_STOP] = mem[SVGA_FIFO_NEXT_CMD];
        assert(mem[SVGA_FIFO_NEXT_CMD] >= 64);
    }
}

static void test_fifo_bad_stop_is_wedged_not_trusted(void) {
    svga_fifo_t f; fresh(&f);
    mem[SVGA_FIFO_STOP] = 0xFFFFFFFFu;  assert(svga_fifo_reserve(&f, 24, 10) == NULL);
    assert(f.failed);                                  /* garbage STOP is reported, not just NULL */
    mem[SVGA_FIFO_STOP] = 18;           assert(svga_fifo_reserve(&f, 24, 10) == NULL);   /* unaligned */
    mem[SVGA_FIFO_STOP] = 4;            assert(svga_fifo_reserve(&f, 24, 10) == NULL);   /* below min */
    mem[SVGA_FIFO_STOP] = sizeof mem;   assert(svga_fifo_reserve(&f, 24, 10) == NULL);   /* at max */
    mem[SVGA_FIFO_STOP] = SVGA_FIFO_HDR_BYTES;      assert(svga_fifo_reserve(&f, 24, 10) != NULL);
    assert(!f.failed);                                 /* a good reserve clears it */
}

static void test_fifo_keeps_its_own_next_cmd(void) {
    svga_fifo_t f; fresh(&f);
    u32 *p = svga_fifo_reserve(&f, 24, 10); assert(p);
    mem[SVGA_FIFO_NEXT_CMD] = 0xFFFFFFFFu;           /* device scribbles on the header */
    svga_fifo_commit(&f, 24);
    assert(mem[SVGA_FIFO_NEXT_CMD] == SVGA_FIFO_HDR_BYTES + 24);
    p = svga_fifo_reserve(&f, 24, 10);
    assert(p == &mem[(SVGA_FIFO_HDR_BYTES + 24) / 4]);
}

static void test_fifo_init_rejects_bad_geometry(void) {
    svga_fifo_t f;
    assert(!svga_fifo_init(&f, mem, sizeof mem, sizeof mem));          /* min == size */
    assert(!svga_fifo_init(&f, mem, sizeof mem, sizeof mem + 64));     /* min > size  */
    assert(!svga_fifo_init(&f, mem, sizeof mem, 250));                 /* ring too small for a command */
    assert(!svga_fifo_init(&f, mem, sizeof mem, 18));                  /* unaligned min */
    assert(svga_fifo_init(&f, mem, sizeof mem, SVGA_FIFO_HDR_BYTES));
}

int main(void) {
    test_fifo_reserve_commit_advances_next_cmd();
    test_fifo_wraps_at_max();
    test_fifo_full_returns_null_after_spin_limit();
    test_fifo_wrapped_command_bytes_in_order();
    test_fifo_min_leaves_device_registers_alone();
    test_fifo_bad_stop_is_wedged_not_trusted();
    test_fifo_keeps_its_own_next_cmd();
    test_fifo_init_rejects_bad_geometry();
    puts("svga_fifo: ok");
    return 0;
}
