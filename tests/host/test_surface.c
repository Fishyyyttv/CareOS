/* tests/host/test_surface.c -- window surfaces: two buffers, swapped on commit,
 * with the changed box worked out by comparing them. */
#include "surface.h"
#include <assert.h>

static void fill(u32 *p, u32 stride, i32 w, i32 h, u32 c) {
    for (i32 y = 0; y < h; y++) for (i32 x = 0; x < w; x++) p[(u32)y * stride + (u32)x] = c;
}

int main(void) {
    damage_rect_t d; u32 st, fst; i32 w, h;
    assert(!surface_create(0, 10, SURFACE_XRGB8888));
    assert(!surface_create(10, -1, SURFACE_XRGB8888));
    u32 id = surface_create(100, 60, SURFACE_XRGB8888);
    assert(id);

    /* Nothing to show until the first commit, which is all damage. */
    assert(!surface_front(id, &w, &h, &fst));
    u32 *b = surface_map(id, false, &st);
    assert(b && st >= 100);
    fill(b, st, 100, 60, 7);
    assert(surface_commit(id, NULL, 0, &d));
    assert(d.x == 0 && d.y == 0 && d.w == 100 && d.h == 60);
    const u32 *f = surface_front(id, &w, &h, &fst);
    assert(f == b && w == 100 && h == 60 && fst == st);

    /* Drawing goes to the other buffer: the shown one stays whole meanwhile. */
    u32 *b2 = surface_map(id, false, &st);
    assert(b2 && b2 != b);
    fill(b2, st, 100, 60, 7);
    assert(f[0] == 7 && surface_front(id, 0, 0, 0) == f);
    /* Redrawn with the same pixels: no damage, and no swap is visible. */
    assert(!surface_commit(id, NULL, 0, &d));
    /* Two changed pixels: the box around exactly those. */
    b2 = surface_map(id, false, &st);
    fill(b2, st, 100, 60, 7);
    b2[10 * st + 20] = 1; b2[40 * st + 5] = 2;
    assert(surface_commit(id, NULL, 0, &d));
    assert(d.x == 5 && d.y == 10 && d.w == 16 && d.h == 31);
    f = surface_front(id, 0, 0, &fst);
    assert(f[10 * fst + 20] == 1 && f[40 * fst + 5] == 2);

    /* keep: the buffer to draw in first catches up with what is shown, so an
     * app may redraw and report one rectangle only. */
    b2 = surface_map(id, true, &st);
    assert(b2[10 * st + 20] == 1 && b2[40 * st + 5] == 2 && b2[0] == 7);
    b2[3 * st + 4] = 9;
    damage_rect_t one = { 4, 3, 1, 1 };
    assert(surface_commit(id, &one, 1, &d));
    assert(d.x == 4 && d.y == 3 && d.w == 1 && d.h == 1);
    b2 = surface_map(id, true, &st);
    assert(b2[3 * st + 4] == 9 && b2[10 * st + 20] == 1);
    /* Rectangles are clamped to the surface; two are reported as their box. */
    damage_rect_t two[2] = { { -5, -5, 10, 10 }, { 90, 50, 50, 50 } };
    b2[0] = 3;
    assert(surface_commit(id, two, 2, &d));
    assert(d.x == 0 && d.y == 0 && d.w == 100 && d.h == 60);
    damage_rect_t none = { 500, 500, 4, 4 };
    surface_map(id, true, &st);
    assert(!surface_commit(id, &none, 1, &d));

    /* Resize: the old picture stays up until the new size is committed. */
    assert(surface_resize(id, 300, 200));
    f = surface_front(id, &w, &h, 0);
    assert(f && w == 100 && h == 60);
    b = surface_map(id, true, &st);                 /* nothing to keep at a new size */
    assert(b && st >= 300);
    fill(b, st, 300, 200, 5);
    assert(surface_commit(id, &one, 1, &d));        /* new size: everything changed */
    assert(d.w == 300 && d.h == 200);
    assert(surface_front(id, &w, &h, 0) && w == 300 && h == 200);
    assert(surface_resize(id, 40, 30));
    b = surface_map(id, false, &st); fill(b, st, 40, 30, 5);
    assert(surface_commit(id, NULL, 0, &d) && d.w == 40 && d.h == 30);

    /* A stale id never reaches the surface that took its slot. */
    surface_destroy(id);
    assert(!surface_front(id, 0, 0, 0) && !surface_map(id, false, 0));
    assert(!surface_commit(id, NULL, 0, &d) && !surface_resize(id, 5, 5));
    surface_destroy(id);
    u32 id2 = surface_create(8, 8, SURFACE_ARGB8888);
    assert(id2 && id2 != id && !surface_map(id, false, 0));
    assert(surface_map(id2, true, &st) && surface_bytes() > 0);
    surface_destroy(id2);
    assert(surface_bytes() == 0);

    /* The pool is finite and gives everything back. */
    u32 ids[SURFACE_MAX + 1], n = 0;
    while (n <= SURFACE_MAX && (ids[n] = surface_create(4, 4, SURFACE_XRGB8888))) n++;
    assert(n == SURFACE_MAX);
    for (u32 i = 0; i < n; i++) surface_destroy(ids[i]);
    assert(surface_bytes() == 0);

    /* Random edits: the damage box is always the exact bounding box. */
    u32 s = 1; id = surface_create(67, 41, SURFACE_XRGB8888);
    b = surface_map(id, false, &st); fill(b, st, 67, 41, 0); surface_commit(id, NULL, 0, &d);
    for (int it = 0; it < 500; it++) {
        b = surface_map(id, true, &st);
        i32 x0 = 99, y0 = 99, x1 = -1, y1 = -1; u32 k = (s = s * 1103515245u + 12345u) >> 16 & 3;
        while (k--) {
            i32 x = (i32)((s = s * 1103515245u + 12345u) >> 16) % 67, y = (i32)((s = s * 1103515245u + 12345u) >> 16) % 41;
            b[(u32)y * st + (u32)x] = (u32)it + 1;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
        bool ch = surface_commit(id, NULL, 0, &d);
        assert(ch == (x1 >= 0));
        if (ch) assert(d.x == x0 && d.y == y0 && d.w == x1 - x0 + 1 && d.h == y1 - y0 + 1);
    }
    /* Drawn only inside named boxes: what differs in there, and the next buffer catches up. */
    b = surface_map(id, true, &st); fill(b, st, 67, 41, 1); surface_commit(id, NULL, 0, &d);
    for (int it = 0; it < 500; it++) {
        damage_rect_t in[2]; i32 x0 = 99, y0 = 99, x1 = -1, y1 = -1; static u32 want[41][67];
        b = surface_map(id, true, &st);
        for (i32 y = 0; it && y < 41; y++) for (i32 x = 0; x < 67; x++) assert(b[(u32)y * st + (u32)x] == want[y][x]);
        for (int k = 0; k < 2; k++) {
            in[k].x = (i32)((s = s * 1103515245u + 12345u) >> 16) % 70 - 4; in[k].y = (i32)((s = s * 1103515245u + 12345u) >> 16) % 44 - 3;
            in[k].w = (i32)((s = s * 1103515245u + 12345u) >> 16) % 30; in[k].h = (i32)((s = s * 1103515245u + 12345u) >> 16) % 20;
            i32 x = in[k].x + in[k].w / 2, y = in[k].y + in[k].h / 2;
            if (in[k].w && in[k].h && x >= 0 && y >= 0 && x < 67 && y < 41) {
                b[(u32)y * st + (u32)x] = (u32)it + 1000;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
        for (i32 y = 0; y < 41; y++) for (i32 x = 0; x < 67; x++) want[y][x] = b[(u32)y * st + (u32)x];
        bool ch = surface_commit_in(id, in, 2, &d);
        assert(ch == (x1 >= 0));
        if (ch) assert(d.x == x0 && d.y == y0 && d.w == x1 - x0 + 1 && d.h == y1 - y0 + 1);
    }
    surface_destroy(id);
    puts("surface: ok");
    return 0;
}
