#include "pure.h"
#include "aa.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void test_corner_extremes(void) {
    u8 m[16 * 16];
    aa_corner_fill(16, m);
    assert(m[0] == 0);                               /* the outer corner pixel is outside */
    assert(m[15 * 16 + 15] == 255);                  /* the innermost pixel is inside */
    assert(m[15 * 16 + 0] == 255 || m[15 * 16 + 0] > 200);   /* along the straight edge: inside */
}
static void test_corner_symmetric(void) {
    u8 m[12 * 12];
    aa_corner_fill(12, m);
    for (i32 j = 0; j < 12; j++)
        for (i32 i = 0; i < 12; i++) assert(m[j * 12 + i] == m[i * 12 + j]);
}
static void test_corner_monotonic(void) {
    u8 m[20 * 20];
    aa_corner_fill(20, m);
    for (i32 j = 0; j < 20; j++)
        for (i32 i = 1; i < 20; i++) assert(m[j * 20 + i] >= m[j * 20 + i - 1]);   /* inward never loses coverage */
}
static void test_corner_area(void) {
    const i32 r = 48;
    u8 *m = malloc((size_t)r * r);
    aa_corner_fill(r, m);
    double sum = 0; for (i32 k = 0; k < r * r; k++) sum += m[k] / 255.0;
    double want = 3.14159265 * r * r / 4.0;          /* a quarter disc */
    assert(sum > want * 0.98 && sum < want * 1.02);
    free(m);
}
static void test_has_partial_pixels(void) {
    u8 m[10 * 10]; aa_corner_fill(10, m);
    int partial = 0; for (int k = 0; k < 100; k++) if (m[k] > 0 && m[k] < 255) partial++;
    assert(partial >= 8);                            /* the edge is anti-aliased, not stepped */
}
static void test_ring(void) {
    const i32 r = 16;
    u8 ring[16 * 16], fill[16 * 16];
    aa_ring_fill(r, ring);
    aa_corner_fill(r, fill);
    assert(ring[15 * 16 + 15] == 0);                 /* deep inside: not part of a 1 px outline */
    for (i32 k = 0; k < r * r; k++) assert(ring[k] <= fill[k]);
    double sum = 0; for (i32 k = 0; k < r * r; k++) sum += ring[k] / 255.0;
    double want = 3.14159265 * (2 * r - 1) / 4.0;    /* quarter of a 1 px annulus' area */
    assert(sum > want * 0.9 && sum < want * 1.1);
}
static void test_r1(void) {
    u8 m[1]; aa_corner_fill(1, m);
    assert(m[0] > 0 && m[0] < 255);                  /* a 1 px radius only softens the corner */
}
int main(void) {
    test_corner_extremes(); test_corner_symmetric(); test_corner_monotonic(); test_corner_area();
    test_has_partial_pixels(); test_ring(); test_r1();
    puts("aa OK");
    return 0;
}
