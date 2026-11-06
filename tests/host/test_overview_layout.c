#include "pure.h"
#include "overview_layout.h"
#include <assert.h>

static bool inside(const ov_box_t *b, const ov_box_t *o) {
    return b->x >= o->x && b->y >= o->y && b->x + b->w <= o->x + o->w && b->y + b->h <= o->y + o->h;
}
static bool overlap(const ov_box_t *a, const ov_box_t *b) {
    return a->x < b->x + b->w && b->x < a->x + a->w && a->y < b->y + b->h && b->y < a->y + a->h;
}

int main(void) {
    i32 widths[] = { 800, 1024, 1280, 1920 };
    for (int wi = 0; wi < 4; wi++)
        for (u32 n = 1; n <= DESK_MAX; n++)
            for (int add = 0; add < 2; add++) {
                ov_layout_t L; ov_layout(&L, n, add, widths[wi], 40);
                assert(L.n == n && L.has_plus == (add && n < DESK_MAX));
                for (u32 i = 0; i < n; i++) {
                    assert(inside(&L.tile[i], &L.strip) && inside(&L.name[i], &L.strip));
                    assert(L.tile[i].x >= 0 && L.tile[i].x + L.tile[i].w <= widths[wi]);
                    assert(inside(&L.close[i], &L.tile[i]));
                    assert(!overlap(&L.tile[i], &L.name[i]));
                    for (u32 j = i + 1; j < n; j++) assert(!overlap(&L.tile[i], &L.tile[j]));
                    if (L.has_plus) assert(!overlap(&L.tile[i], &L.plus));
                }
                if (L.has_plus) assert(inside(&L.plus, &L.strip) && L.plus.x + L.plus.w <= widths[wi]);
                /* centred, within a pixel or two */
                i32 left = L.tile[0].x;
                const ov_box_t *last = L.has_plus ? &L.plus : &L.tile[n - 1];
                i32 right = widths[wi] - (last->x + last->w);
                assert(left - right <= 1 && right - left <= 1);
                assert(L.strip.y == 40 && L.strip.w == widths[wi]);
            }
    ov_layout_t L; ov_layout(&L, 3, true, 1920, 40);
    assert(ov_hit(&L.tile[1], L.tile[1].x + 1, L.tile[1].y + 1) && !ov_hit(&L.tile[1], L.tile[1].x - 1, L.tile[1].y));
    ov_layout(&L, DESK_MAX, true, 1920, 40); assert(!L.has_plus);                  /* full: no "+" tile */
    puts("overview_layout: ok");
    return 0;
}
