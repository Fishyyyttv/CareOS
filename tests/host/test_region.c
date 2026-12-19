/* tests/host/test_region.c -- which parts of the screen still have to be painted. */
#include "region.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define N 64
static unsigned char want[N][N], got[N][N];
static void paint(unsigned char m[N][N], blit_box_t b, int v) {
    for (int y = b.y0; y < b.y1; y++) for (int x = b.x0; x < b.x1; x++)
        if (x >= 0 && y >= 0 && x < N && y < N) m[y][x] = (unsigned char)(v < 0 ? m[y][x] + 1 : v);
}
static void check(const blit_region_t *r) {
    memset(got, 0, sizeof got);
    for (u32 i = 0; i < r->n; i++) { assert(r->box[i].x0 < r->box[i].x1 && r->box[i].y0 < r->box[i].y1); paint(got, r->box[i], -1); }
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) assert(got[y][x] == want[y][x]);   /* exact, and nothing twice */
}
static blit_box_t rbox(void) {
    blit_box_t b; b.x0 = rand() % N - 8; b.y0 = rand() % N - 8;
    b.x1 = b.x0 + rand() % 30; b.y1 = b.y0 + rand() % 30; return b;
}

int main(void) {
    blit_region_t r, v;
    blit_box_t all = { 0, 0, N, N };
    region_set(&r, all);
    memset(want, 1, sizeof want); check(&r);
    region_subtract(&r, (blit_box_t){ 10, 10, 20, 20 });          /* a hole in the middle */
    paint(want, (blit_box_t){ 10, 10, 20, 20 }, 0); check(&r);
    assert(r.n == 4);
    region_subtract(&r, (blit_box_t){ 12, 12, 15, 15 }); assert(r.n == 4);   /* already gone */
    region_subtract(&r, (blit_box_t){ 5, 5, 5, 40 });    assert(r.n == 4);   /* empty */
    region_subtract(&r, all); assert(r.n == 0);
    region_set(&r, (blit_box_t){ 3, 3, 3, 9 }); assert(r.n == 0);

    srand(5);
    for (int t = 0; t < 3000; t++) {
        region_set(&r, all); memset(want, 1, sizeof want);
        for (int k = 0; k < 5; k++) { blit_box_t b = rbox(); region_subtract(&r, b); paint(want, b, 0); }
        check(&r);
        blit_box_t c = rbox();                                    /* one window's share of it */
        region_clip(&v, &r, c);
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++)
            if (x < c.x0 || x >= c.x1 || y < c.y0 || y >= c.y1) want[y][x] = 0;
        check(&v);
    }
    /* Out of room: it may keep too much, never too little. */
    region_set(&r, (blit_box_t){ 0, 0, 4000, 4000 });
    for (int k = 0; k < 400; k++) region_subtract(&r, (blit_box_t){ k * 10, k * 10, k * 10 + 4, k * 10 + 4 });
    assert(r.n <= REGION_MAX);
    for (int y = 0; y < 4000; y += 13) for (int x = 0; x < 4000; x += 13) {
        int k = x / 10, hole = k < 400 && x < k * 10 + 4 && y >= k * 10 && y < k * 10 + 4, in = 0;
        for (u32 i = 0; i < r.n; i++) in += x >= r.box[i].x0 && x < r.box[i].x1 && y >= r.box[i].y0 && y < r.box[i].y1;
        assert(in <= 1 && (hole || in == 1));
    }
    return 0;
}
