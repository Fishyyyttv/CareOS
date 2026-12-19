#include "pure.h"
#include "flowmap.h"
#include <assert.h>

int main(void) {
    const i32 SW = 1920, SH = 1080;
    i32 x, y;
    flowmap_origin(0, &x, &y); assert(x == 0 && y == 0);            /* the classic desktop's place */
    flowmap_origin(2, &x, &y); assert(x == 2 * FLOWMAP_W && y == 0);
    flowmap_origin(4, &x, &y); assert(x == FLOWMAP_W && y == FLOWMAP_H);
    for (u32 i = 0; i < 6; i++) {
        flowmap_origin(i, &x, &y);
        i32 cx = x + SW / 2, cy = y + SH / 2;
        assert(flowmap_at(cx, cy, 6, SW, SH) == (int)i);
        /* Half a region to every side still belongs to it, one step more does not. */
        assert(flowmap_at(cx - FLOWMAP_W / 2, cy - FLOWMAP_H / 2, 6, SW, SH) == (int)i);
        assert(flowmap_at(cx + FLOWMAP_W / 2 - 1, cy + FLOWMAP_H / 2 - 1, 6, SW, SH) == (int)i);
        assert(flowmap_at(cx + FLOWMAP_W / 2, cy, 6, SW, SH) == (i % 3 == 2 ? -1 : (int)i + 1));
    }
    assert(flowmap_at(-FLOWMAP_W, 0, 6, SW, SH) == -1 && flowmap_at(0, -FLOWMAP_H, 6, SW, SH) == -1);
    assert(flowmap_at(0, FLOWMAP_H * 2, 6, SW, SH) == -1);
    flowmap_origin(3, &x, &y); assert(flowmap_at(x, y, 3, SW, SH) == -1);       /* no fourth Flow yet */
    assert(flowmap_inside(65536, SW, SH) && flowmap_inside(32768, SW, SH) && !flowmap_inside(65536 / 8, SW, SH));
    /* All six fit on the screen before the camera's furthest zoom (1/16). */
    assert((i64)3 * FLOWMAP_W * 4096 < (i64)SW * 65536 && (i64)2 * FLOWMAP_H * 4096 < (i64)SH * 65536);

    flowmap_box_t b[7] = { {0,0,800,600}, {0,0,400,300}, {0,0,900,500}, {0,0,640,640}, {0,0,500,200}, {0,0,1200,700}, {0,0,300,900} };
    i32 w, h;
    flowmap_tidy(b, 7, 40, 16, 9, &w, &h);
    i32 mx = 0, my = 0;
    for (int i = 0; i < 7; i++) {
        assert(b[i].x >= 0 && b[i].y >= 0);
        if (b[i].x + b[i].w > mx) mx = b[i].x + b[i].w;
        if (b[i].y + b[i].h > my) my = b[i].y + b[i].h;
        for (int k = 0; k < i; k++) {                               /* the gap is kept between any two */
            bool apart = b[k].x + b[k].w + 40 <= b[i].x || b[i].x + b[i].w + 40 <= b[k].x ||
                         b[k].y + b[k].h + 40 <= b[i].y || b[i].y + b[i].h + 40 <= b[k].y;
            assert(apart);
        }
        if (i) assert(b[i].y > b[i - 1].y || b[i].x > b[i - 1].x);  /* reading order */
    }
    assert(mx == w && my == h);
    assert(w > h && w < 4 * h);                                     /* neither one long row nor a column */
    assert(b[0].w == 800 && b[0].h == 600);                         /* sizes are left alone */
    flowmap_tidy(b, 1, 40, 16, 9, &w, &h); assert(b[0].x == 0 && b[0].y == 0 && w == 800 && h == 600);
    flowmap_tidy(b, 0, 40, 16, 9, &w, &h); assert(w == 0 && h == 0);
    puts("flowmap OK");
    return 0;
}
