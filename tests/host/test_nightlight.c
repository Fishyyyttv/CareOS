#include "pure.h"
#include "nightlight.h"
#include <assert.h>
#include <stdio.h>

#define R(c) (((c) >> 16) & 0xFF)
#define G(c) (((c) >> 8) & 0xFF)
#define B(c) ((c) & 0xFF)

static void test_zero_strength_is_identity(void) {
    u32 px[3] = { 0xFFFFFF, 0x123456, 0x000000 };
    nl_tint(px, 3, 0);
    assert(px[0] == 0xFFFFFF && px[1] == 0x123456 && px[2] == 0);
}
static void test_warms_white(void) {
    u32 px[1] = { 0xFFFFFF };
    nl_tint(px, 1, 50);
    assert(R(px[0]) == 255);                          /* red is kept */
    assert(G(px[0]) < 255 && B(px[0]) < G(px[0]));    /* blue drops most */
}
static void test_stronger_is_warmer(void) {
    u32 a[1] = { 0xFFFFFF }, b[1] = { 0xFFFFFF };
    nl_tint(a, 1, 30); nl_tint(b, 1, 90);
    assert(B(b[0]) < B(a[0]) && G(b[0]) < G(a[0]));
}
static void test_black_stays_black(void) {
    u32 px[1] = { 0 };
    nl_tint(px, 1, 100);
    assert(px[0] == 0);
}
static void test_clamps_strength(void) {
    u32 a[1] = { 0xFFFFFF }, b[1] = { 0xFFFFFF };
    nl_tint(a, 1, 100); nl_tint(b, 1, 250);
    assert(a[0] == b[0]);
}
static void test_schedule(void) {
    assert(nl_scheduled_on(20) && nl_scheduled_on(23) && nl_scheduled_on(0) && nl_scheduled_on(6));
    assert(!nl_scheduled_on(7) && !nl_scheduled_on(12) && !nl_scheduled_on(18));
    assert(nl_scheduled_on(19));
}
int main(void) {
    test_zero_strength_is_identity(); test_warms_white(); test_stronger_is_warmer();
    test_black_stays_black(); test_clamps_strength(); test_schedule();
    puts("nightlight OK");
    return 0;
}
