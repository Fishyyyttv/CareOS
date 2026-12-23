/* tests/host/test_cscale.c -- window content scale (gui/cscale.h). */
#include "cscale.h"
#include <assert.h>
#include <stdio.h>
#define CHECK(c) assert(c)
#define RUN(f) (f(), printf("ok %s\n", #f))

static void test_unset_scale_is_one(void) {
    CHECK(cscale_get(0) == CSCALE_ONE);
    CHECK(cscale_get(CSCALE_ONE * 2) == CSCALE_ONE * 2);
}
static void test_logical_size_shrinks_by_the_scale(void) {
    CHECK(cscale_logical(800, CSCALE_ONE * 2) == 400);
    CHECK(cscale_logical(800, 0) == 800);
    CHECK(cscale_logical(0, CSCALE_ONE) == 1);          /* never empty */
}
static void test_points_map_into_content_space(void) {
    CHECK(cscale_to_content(100, 300, CSCALE_ONE * 2) == 200);  /* 200 px in, at 2x = 100 */
    CHECK(cscale_to_content(100, 100, CSCALE_ONE * 2) == 100);
    CHECK(cscale_to_content(100, 90, CSCALE_ONE * 2) == 95);    /* left of the origin too */
    CHECK(cscale_to_content(100, 250, 0) == 250);
}
static void test_stretch_resize_scales_with_width(void) {
    CHECK(cscale_after_resize(CSCALE_ONE, 400, 800, true) == CSCALE_ONE * 2);
    CHECK(cscale_after_resize(CSCALE_ONE * 2, 800, 400, true) == CSCALE_ONE);
}
static void test_reflow_resize_keeps_scale(void) {
    CHECK(cscale_after_resize(CSCALE_ONE * 2, 400, 800, false) == CSCALE_ONE * 2);
    CHECK(cscale_after_resize(0, 400, 800, false) == CSCALE_ONE);
}
static void test_stretch_is_clamped(void) {
    CHECK(cscale_after_resize(CSCALE_ONE, 400, 4000, true) == CSCALE_MAX);
    CHECK(cscale_after_resize(CSCALE_ONE, 400, 10, true) == CSCALE_MIN);
    CHECK(cscale_after_resize(CSCALE_ONE, 0, 500, true) == CSCALE_ONE);  /* no start width */
}
static void test_near_one_snaps_to_one(void) {
    CHECK(cscale_after_resize(CSCALE_ONE, 400, 402, true) == CSCALE_ONE);  /* crisp when back home */
}

static void test_steps_are_120ths(void) {
    CHECK(cscale_step(0) == CSCALE_ONE && cscale_step(CSCALE_ONE) == CSCALE_ONE && cscale_step(81920u) == 81920u && cscale_step(98304u) == 98304u);
    for (u32 s = CSCALE_MIN; s < CSCALE_MAX; s += 997) {
        u32 t = cscale_step(s), n = (u32)(((u64)t * 120 + 32768) >> 16);
        CHECK(cscale_step(t) == t);                         /* a step stays where it is */
        CHECK((t > s ? t - s : s - t) <= 65536u / 240 + 1); /* and is close by */
        CHECK(((u64)n * 65536 + 60) / 120 == t);            /* a program told n / 120 draws for exactly this size */
    }
}

int main(void) {
    RUN(test_steps_are_120ths);
    RUN(test_unset_scale_is_one);
    RUN(test_logical_size_shrinks_by_the_scale);
    RUN(test_points_map_into_content_space);
    RUN(test_stretch_resize_scales_with_width);
    RUN(test_reflow_resize_keeps_scale);
    RUN(test_stretch_is_clamped);
    RUN(test_near_one_snaps_to_one);
    printf("cscale: all passed\n");
    return 0;
}
