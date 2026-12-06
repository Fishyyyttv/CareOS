#include "pure.h"
#include "damage.h"
#include <assert.h>
#include <stdio.h>

#define W 1920
#define H 1080

static void test_empty_is_full(void) {
    damage_t d; damage_reset(&d);
    damage_rect_t b;
    assert(!damage_box(&d, W, H, 600, &b));          /* nothing added: no partial frame */
}
static void test_single_rect(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 100, 200, 44, 44);
    damage_rect_t b;
    assert(damage_box(&d, W, H, 600, &b));
    assert(b.x == 100 && b.y == 200 && b.w == 44 && b.h == 44);
}
static void test_union_and_clamp(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, -10, -10, 50, 50);                /* cursor at the corner */
    damage_add(&d, 100, 100, 20, 20);
    damage_rect_t b;
    assert(damage_box(&d, W, H, 600, &b));
    assert(b.x == 0 && b.y == 0 && b.w == 120 && b.h == 120);
}
static void test_full_wins(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 0, 0, 10, 10);
    damage_mark_full(&d);
    damage_add(&d, 20, 20, 10, 10);
    damage_rect_t b;
    assert(!damage_box(&d, W, H, 600, &b));
    damage_reset(&d);
    damage_add(&d, 0, 0, 10, 10);
    assert(damage_box(&d, W, H, 600, &b));            /* reset clears the full mark */
}
static void test_big_box_goes_full(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 0, 0, 10, 10);
    damage_add(&d, W - 10, H - 10, 10, 10);          /* opposite corners: box is the screen */
    damage_rect_t b;
    assert(!damage_box(&d, W, H, 600, &b));
}
static void test_offscreen_only(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, -200, -200, 50, 50);
    damage_rect_t b;
    assert(!damage_box(&d, W, H, 600, &b));
}
static void test_overflow_folds(void) {
    damage_t d; damage_reset(&d);
    for (i32 i = 0; i < 40; i++) damage_add(&d, 10 + i * 5, 10, 4, 4);
    assert(d.n <= DAMAGE_MAX);
    damage_rect_t b;
    assert(damage_box(&d, W, H, 600, &b));
    assert(b.x == 10 && b.y == 10 && b.w == 39 * 5 + 4 && b.h == 4);
}
static void test_ignores_empty_rects(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 5, 5, 0, 10);
    damage_add(&d, 5, 5, 10, -1);
    assert(d.n == 0);
}
static u64 area_sum(const damage_rect_t *b, u32 n) { u64 a = 0; for (u32 i = 0; i < n; i++) a += (u64)b[i].w * (u64)b[i].h; return a; }
static void test_boxes_far_apart_stay_separate(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 400, 200, 900, 600);              /* a window near the middle */
    damage_add(&d, W - 60, H - 52, 44, 44);          /* Pip in the Shelf corner */
    damage_rect_t b[4];
    u32 n = damage_boxes(&d, W, H, 600, b, 4);
    assert(n == 2);
    assert(area_sum(b, n) == 900u * 600u + 44u * 44u);
}
static void test_boxes_overlapping_merge(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 100, 100, 200, 200);              /* old place */
    damage_add(&d, 110, 105, 200, 200);              /* new place, 10 px on */
    damage_rect_t b[4];
    u32 n = damage_boxes(&d, W, H, 600, b, 4);
    assert(n == 1 && b[0].x == 100 && b[0].y == 100 && b[0].w == 210 && b[0].h == 205);
}
static void test_boxes_cap_merges_cheapest(void) {
    damage_t d; damage_reset(&d);
    for (i32 i = 0; i < 6; i++) damage_add(&d, i * 300, i * 150, 20, 20);   /* six specks */
    damage_rect_t b[4];
    u32 n = damage_boxes(&d, W, H, 600, b, 4);
    assert(n >= 1 && n <= 4);
    for (u32 i = 0; i < 6; i++) {                    /* every speck is still covered */
        i32 x = (i32)i * 300, y = (i32)i * 150; bool in = false;
        for (u32 k = 0; k < n; k++) in |= x >= b[k].x && y >= b[k].y && x + 20 <= b[k].x + b[k].w && y + 20 <= b[k].y + b[k].h;
        assert(in);
    }
}
static void test_boxes_too_big_or_full(void) {
    damage_t d; damage_reset(&d);
    damage_add(&d, 0, 0, W, H * 7 / 10);
    damage_rect_t b[4];
    assert(damage_boxes(&d, W, H, 600, b, 4) == 0);
    damage_reset(&d); damage_add(&d, 0, 0, 10, 10); damage_mark_full(&d);
    assert(damage_boxes(&d, W, H, 600, b, 4) == 0);
    damage_reset(&d);
    assert(damage_boxes(&d, W, H, 600, b, 4) == 0);
}
int main(void) {
    test_empty_is_full(); test_single_rect(); test_union_and_clamp(); test_full_wins();
    test_big_box_goes_full(); test_offscreen_only(); test_overflow_folds(); test_ignores_empty_rects();
    test_boxes_far_apart_stay_separate(); test_boxes_overlapping_merge(); test_boxes_cap_merges_cheapest();
    test_boxes_too_big_or_full();
    puts("damage OK");
    return 0;
}
