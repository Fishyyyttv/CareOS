#include "pure.h"
#include "flowmap.h"
#include <assert.h>

int main(void) {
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
