#include "pure.h"
#include "snapmath.h"
#include <assert.h>

static bool inside(snap_rect_t b, snap_rect_t o) {
    return b.x >= o.x && b.y >= o.y && b.x + b.w <= o.x + o.w && b.y + b.h <= o.y + o.h;
}
static bool overlap(snap_rect_t a, snap_rect_t b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
static i64 area(snap_rect_t r) { return (i64)r.w * r.h; }

int main(void) {
    const i32 sizes[][2] = { { 1920, 1028 }, { 1024, 716 }, { 1366, 716 }, { 801, 547 }, { 3840, 2108 } };
    for (int s = 0; s < 5; s++) {
        i32 sw = sizes[s][0], uh = sizes[s][1];
        snap_rect_t all = { 0, 0, sw, uh };
        /* Every zone lies in the usable area; halves and quarters tile it exactly. */
        for (int m = SNAPM_LEFT; m < SNAPM_COUNT; m++) assert(inside(snap_zone(m, sw, uh), all) && area(snap_zone(m, sw, uh)) > 0);
        assert(area(snap_zone(SNAPM_LEFT, sw, uh)) + area(snap_zone(SNAPM_RIGHT, sw, uh)) == area(all));
        assert(area(snap_zone(SNAPM_TOP, sw, uh)) + area(snap_zone(SNAPM_BOTTOM, sw, uh)) == area(all));
        assert(!overlap(snap_zone(SNAPM_LEFT, sw, uh), snap_zone(SNAPM_RIGHT, sw, uh)));
        i64 q = 0;
        int quads[4] = { SNAPM_TL, SNAPM_TR, SNAPM_BL, SNAPM_BR };
        for (int i = 0; i < 4; i++) {
            q += area(snap_zone(quads[i], sw, uh));
            for (int j = i + 1; j < 4; j++) assert(!overlap(snap_zone(quads[i], sw, uh), snap_zone(quads[j], sw, uh)));
        }
        assert(q == area(all));
        assert(area(snap_zone(SNAPM_FULL, sw, uh)) == area(all));
        assert(snap_zone(SNAPM_NONE, sw, uh).w == 0);
        /* A quarter is inside its half. */
        assert(inside(snap_zone(SNAPM_TL, sw, uh), snap_zone(SNAPM_LEFT, sw, uh)));
        assert(inside(snap_zone(SNAPM_BR, sw, uh), snap_zone(SNAPM_RIGHT, sw, uh)));

        /* Drag targets: edges halves, corners quarters, top fills, the middle nothing. */
        i32 c = snap_corner_size(sw, uh);
        assert(c >= 48 && c < uh / 2);
        assert(snap_mode_at(0, uh / 2, sw, uh, c) == SNAPM_LEFT);
        assert(snap_mode_at(sw - 1, uh / 2, sw, uh, c) == SNAPM_RIGHT);
        assert(snap_mode_at(sw / 2, 0, sw, uh, c) == SNAPM_FULL);
        assert(snap_mode_at(0, 0, sw, uh, c) == SNAPM_TL);
        assert(snap_mode_at(0, 10, sw, uh, c) == SNAPM_TL);
        assert(snap_mode_at(10, 0, sw, uh, c) == SNAPM_TL);
        assert(snap_mode_at(sw - 1, 0, sw, uh, c) == SNAPM_TR);
        assert(snap_mode_at(sw - 20, 1, sw, uh, c) == SNAPM_TR);
        assert(snap_mode_at(0, uh - 1, sw, uh, c) == SNAPM_BL);
        assert(snap_mode_at(0, uh + 40, sw, uh, c) == SNAPM_BL);       /* down on the Shelf */
        assert(snap_mode_at(sw - 1, uh - 5, sw, uh, c) == SNAPM_BR);
        assert(snap_mode_at(sw / 2, uh / 2, sw, uh, c) == SNAPM_NONE);
        assert(snap_mode_at(SNAPM_EDGE, uh / 2, sw, uh, c) == SNAPM_NONE);
        assert(snap_mode_at(sw / 2, uh - 1, sw, uh, c) == SNAPM_NONE);  /* the bottom edge is the Shelf, not a zone */

        /* Snap Assist cards: inside the area, no overlaps, each at most the max. */
        for (u32 n = 1; n <= 12; n++) {
            snap_rect_t half = snap_zone(SNAPM_RIGHT, sw, uh), out[12];
            u32 k = snap_assist_grid(half, n, 16, 320, 220, out);
            assert(k == n);
            for (u32 i = 0; i < n; i++) {
                assert(inside(out[i], half) && out[i].w <= 320 && out[i].h <= 220 && out[i].w > 0 && out[i].h > 0);
                for (u32 j = i + 1; j < n; j++) assert(!overlap(out[i], out[j]));
            }
        }
    }
    snap_rect_t tiny = { 0, 0, 20, 20 }, o[2];
    assert(snap_assist_grid(tiny, 2, 16, 300, 200, o) == 0);

    /* Super+arrows, the Windows way. */
    assert(snap_key(SNAPM_NONE, 0) == SNAPM_LEFT && snap_key(SNAPM_NONE, 1) == SNAPM_RIGHT);
    assert(snap_key(SNAPM_NONE, 2) == SNAPM_FULL && snap_key(SNAPM_NONE, 3) == SNAPM_MINIMIZE);
    assert(snap_key(SNAPM_FULL, 3) == SNAPM_NONE && snap_key(SNAPM_FULL, 0) == SNAPM_LEFT);
    assert(snap_key(SNAPM_RIGHT, 0) == SNAPM_NONE && snap_key(SNAPM_LEFT, 1) == SNAPM_NONE);
    assert(snap_key(SNAPM_LEFT, 0) == SNAPM_LEFT);
    assert(snap_key(SNAPM_LEFT, 2) == SNAPM_TL && snap_key(SNAPM_LEFT, 3) == SNAPM_BL);
    assert(snap_key(SNAPM_RIGHT, 2) == SNAPM_TR && snap_key(SNAPM_RIGHT, 3) == SNAPM_BR);
    assert(snap_key(SNAPM_TL, 3) == SNAPM_LEFT && snap_key(SNAPM_BL, 2) == SNAPM_LEFT);
    assert(snap_key(SNAPM_TR, 0) == SNAPM_TL && snap_key(SNAPM_BL, 1) == SNAPM_BR);
    assert(snap_key(SNAPM_BL, 3) == SNAPM_MINIMIZE);
    /* Up then down from a half comes back to the half. */
    for (int m = SNAPM_LEFT; m <= SNAPM_RIGHT; m++) assert(snap_key(snap_key(m, 2), 3) == m);

    assert(snap_partner(SNAPM_LEFT) == SNAPM_RIGHT && snap_partner(SNAPM_RIGHT) == SNAPM_LEFT);
    assert(snap_partner(SNAPM_TOP) == SNAPM_BOTTOM && snap_partner(SNAPM_TL) == SNAPM_NONE);
    assert(snap_partner(SNAPM_FULL) == SNAPM_NONE && snap_partner(SNAPM_NONE) == SNAPM_NONE);
    printf("snapmath ok\n");
    return 0;
}
