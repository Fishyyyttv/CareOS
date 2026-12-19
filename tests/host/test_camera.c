/* tests/host/test_camera.c -- world <-> screen for the spatial canvas. */
#include "camera.h"
#include <assert.h>
#include <stdlib.h>

#define Q 65536

int main(void) {
    camera_t c;
    /* Home: the screen shows world 0..1920 x 0..1080 one to one. Classic depends on this. */
    camera_home(&c, 1920, 1080);
    assert(camera_is_home(&c));
    camera_box_t b = camera_box(&c, 100, 50, 640, 480);
    assert(b.x0 == 100 && b.y0 == 50 && b.x1 == 740 && b.y1 == 530);
    i32 x, y;
    for (i32 s = 0; s < 1920; s += 7) { camera_to_world(&c, s, s / 2, &x, &y); assert(x == s && y == s / 2); }
    camera_home(&c, 1365, 767);                       /* odd sizes have a half-pixel centre */
    b = camera_box(&c, -3, 7, 10, 10);
    assert(b.x0 == -3 && b.y0 == 7 && b.x1 == 7 && b.y1 == 17);
    camera_to_world(&c, 1364, 766, &x, &y); assert(x == 1364 && y == 766);

    /* Half size, looking at world (1000, 500): that point is the middle of the screen. */
    camera_home(&c, 1920, 1080);
    camera_set(&c, 1000 * (i64)Q, 500 * (i64)Q, Q / 2);
    assert(!camera_is_home(&c));
    b = camera_box(&c, 1000, 500, 200, 100);
    assert(b.x0 == 960 && b.y0 == 540 && b.x1 == 1060 && b.y1 == 590);
    camera_to_world(&c, 960, 540, &x, &y);
    assert(x == 1001 && y == 501);                    /* the middle of a pixel that covers 1000..1002 */

    /* Round trips: a screen pixel's world point lies in a one-unit box that lands on (or next to) it. */
    srand(3);
    for (int n = 0; n < 200000; n++) {
        u32 z = CAMERA_ZOOM_MIN + (u32)rand() % (CAMERA_ZOOM_MAX - CAMERA_ZOOM_MIN);
        camera_set(&c, (i64)(rand() % 40000 - 20000) * Q + rand() % Q, (i64)(rand() % 40000 - 20000) * Q, z);
        i32 sx = rand() % 1920, sy = rand() % 1080;
        camera_to_world(&c, sx, sy, &x, &y);
        b = camera_box(&c, x, y, 1, 1);
        assert(b.x0 <= sx + 1 && b.x1 >= sx && b.y0 <= sy + 1 && b.y1 >= sy);
        /* world -> screen -> world, where a world unit is at least a pixel */
        if (z >= Q) {
            i32 wx = x - 5, wx2, wy2;
            b = camera_box(&c, wx, y, 1, 1);
            camera_to_world(&c, b.x0, b.y0, &wx2, &wy2);
            assert(abs(wx2 - wx) <= 1 && abs(wy2 - y) <= 1);
        }
    }
    /* Neighbours share an edge: no gap and no overlap between touching windows at any zoom. */
    for (int n = 0; n < 50000; n++) {
        camera_set(&c, (i64)rand() * 7, (i64)rand() * 5, CAMERA_ZOOM_MIN + (u32)rand() % Q);
        i32 wx = rand() % 4000 - 2000;
        assert(camera_box(&c, wx, 0, 300, 10).x1 == camera_box(&c, wx + 300, 0, 50, 10).x0);
    }

    /* Limits. */
    camera_set(&c, 0, 0, 1);      assert(c.zoom == CAMERA_ZOOM_MIN);
    camera_set(&c, 0, 0, 90 * Q); assert(c.zoom == CAMERA_ZOOM_MAX);
    camera_set(&c, (i64)1 << 60, -((i64)1 << 60), Q);
    assert(c.x == CAMERA_LIMIT && c.y == -CAMERA_LIMIT);

    /* Settling: 1 +- 0.02 becomes exactly 1, and the focused window lands on whole pixels. */
    camera_set(&c, 700 * (i64)Q + 12345, 300 * (i64)Q + 54321, Q + Q / 60);
    camera_snap(&c, 40, 60);
    assert(c.zoom == Q && (camera_sx(&c, 40) & (Q - 1)) == 0 && (camera_sy(&c, 60) & (Q - 1)) == 0);
    assert(llabs(c.x - (700 * (i64)Q + 12345)) <= Q / 2);
    camera_set(&c, 0, 0, Q - Q / 60); camera_snap(&c, 0, 0); assert(c.zoom == Q);
    camera_set(&c, 0, 0, Q + Q / 40); camera_snap(&c, 0, 0); assert(c.zoom == Q + Q / 40);   /* 1.025 stays */
    camera_set(&c, 711 * (i64)Q + 999, 33 * (i64)Q + 777, Q / 3);
    camera_snap(&c, 41, 61);
    i64 f = camera_sx(&c, 41) & (Q - 1);
    assert(c.zoom == Q / 3 && (f < 4 || f > Q - 4));

    /* Mip level: the coarsest that is still at least as large as what is drawn. */
    assert(camera_mip_level(Q) == 0 && camera_mip_level(2 * Q) == 0);
    assert(camera_mip_level(Q / 2 + 1) == 0 && camera_mip_level(Q / 2) == 1);
    assert(camera_mip_level(Q / 4) == 2 && camera_mip_level(Q / 5) == 2 && camera_mip_level(Q / 16) == 4);

    /* Through: a window opening at 0.92 is that much smaller around its own middle. */
    camera_set(&c, 1000 * (i64)Q, 500 * (i64)Q, Q / 2);
    i64 hx = 700 * (i64)Q, hy = 400 * (i64)Q;
    camera_t t = camera_through(&c, hx, hy, hx, hy, Q * 92 / 100);
    b = camera_box(&t, 600, 300, 200, 200);
    assert(abs(b.x1 - b.x0 - 92) <= 1 && abs((b.x0 + b.x1) / 2 - 810) <= 1 && abs((b.y0 + b.y1) / 2 - 490) <= 1);
    t = camera_through(&c, hx, hy, hx, hy, Q);
    assert(t.x == c.x && t.y == c.y && t.zoom == c.zoom);
    t = camera_through(&c, hx, hy, 1200 * (i64)Q, 900 * (i64)Q, Q / 10);      /* shrinking into the Shelf */
    b = camera_box(&t, 600, 300, 200, 200);
    assert(abs((b.x0 + b.x1) / 2 - 1060) <= 1 && abs((b.y0 + b.y1) / 2 - 740) <= 1 && abs(b.x1 - b.x0 - 10) <= 1);
    t = camera_through(&c, hx, hy, hx, hy, 0); assert(t.zoom > 0);

    /* Nearest: a 3 x 2 grid, and a window that is mostly below is not "to the right". */
    camera_box_t g[6] = { {0,0,100,100}, {200,0,300,100}, {400,0,500,100}, {0,200,100,300}, {200,200,300,300}, {400,200,500,300} };
    assert(camera_nearest(g, 6, 0, 50, 50, 1) == 1 && camera_nearest(g, 6, 0, 50, 50, 3) == 3);
    assert(camera_nearest(g, 6, 4, 250, 250, 0) == 3 && camera_nearest(g, 6, 4, 250, 250, 2) == 1);
    assert(camera_nearest(g, 6, 0, 50, 50, 0) == -1 && camera_nearest(g, 6, 2, 450, 50, 1) == -1);
    assert(camera_nearest(g, 6, -1, -500, 60, 1) == 0);                  /* from a view with nothing in it */
    g[1] = (camera_box_t){ 20, 900, 120, 1000 };
    assert(camera_nearest(g, 2, 0, 50, 50, 1) == -1 && camera_nearest(g, 2, 0, 50, 50, 3) == 1);
    return 0;
}
