#include "pure.h"
#include "layers.h"
#include <assert.h>

static void is(layer_rect_t r, i32 x, i32 y, i32 w, i32 h) {
    if (r.x != x || r.y != y || r.w != w || r.h != h) { printf("got %d %d %d %d, want %d %d %d %d\n", r.x, r.y, r.w, r.h, x, y, w, h); assert(0); }
}

int main(void) {
    const i32 SW = 1920, SH = 1080;
    layer_t shelf = { .on = true, .input = true, .role = LAYER_TOP, .anchor = LAYER_AT_BOTTOM | LAYER_AT_LEFT | LAYER_AT_RIGHT, .h = 52, .exclusive = 52 };
    is(layer_place(&shelf, SW, SH), 0, 1028, 1920, 52);
    layer_t top = { .on = true, .input = true, .role = LAYER_TOP, .anchor = LAYER_AT_TOP | LAYER_AT_LEFT | LAYER_AT_RIGHT, .h = 44, .mt = 10, .ml = 12, .mr = 12, .mb = 99, .exclusive = 54 };
    is(layer_place(&top, SW, SH), 12, 10, 1896, 44);
    /* One side: pinned there and centred along it. */
    layer_t rail = { .on = true, .input = true, .role = LAYER_TOP, .anchor = LAYER_AT_LEFT, .w = 52, .h = 200, .ml = 12, .mt = 500, .exclusive = 64 };
    is(layer_place(&rail, SW, SH), 12, 440, 52, 200);
    layer_t cmd = { .on = true, .input = true, .role = LAYER_TOP, .anchor = LAYER_AT_BOTTOM, .w = 701, .h = 56, .mb = 12, .exclusive = 68 };
    is(layer_place(&cmd, SW, SH), 609, 1012, 701, 56);
    layer_t corner = { .on = true, .role = LAYER_OVERLAY, .anchor = LAYER_AT_BOTTOM | LAYER_AT_RIGHT, .w = 340, .h = 80, .mb = 64, .mr = 12 };
    is(layer_place(&corner, SW, SH), 1568, 936, 340, 80);
    layer_t free_ = { .on = true, .role = LAYER_OVERLAY, .w = 400, .h = 300 };
    is(layer_place(&free_, SW, SH), 760, 390, 400, 300);
    /* Never wider than the room it has. */
    cmd.w = 3000; is(layer_place(&cmd, 800, 600), 0, 532, 800, 56); cmd.w = 701;

    layer_t classic[1] = { shelf };
    is(layers_free(classic, 1, SW, SH), 0, 0, 1920, 1028);          /* what the classic desktop always had */
    layer_t spatial[4] = { corner, top, rail, cmd };
    is(layers_free(spatial, 4, SW, SH), 64, 54, 1856, 958);
    spatial[1].on = false;
    is(layers_free(spatial, 4, SW, SH), 64, 0, 1856, 1012);
    spatial[1].on = true;

    u8 o[4];
    assert(layers_stack(spatial, 4, o) == 4 && o[0] == 1 && o[1] == 2 && o[2] == 3 && o[3] == 0);
    spatial[3].role = LAYER_BACKGROUND; spatial[2].on = false;
    assert(layers_stack(spatial, 4, o) == 3 && o[0] == 3 && o[1] == 1 && o[2] == 0);

    layer_t over[2] = { shelf, shelf };
    over[1].role = LAYER_OVERLAY;
    assert(layer_at(over, 2, SW, SH, 5, 1030) == 1);
    over[1].input = false; assert(layer_at(over, 2, SW, SH, 5, 1030) == 0);   /* clicks go through */
    over[0].on = false;    assert(layer_at(over, 2, SW, SH, 5, 1030) == -1);
    over[0].on = true;     assert(layer_at(over, 2, SW, SH, 5, 1027) == -1);
    assert(layer_at(over, 2, SW, SH, 1919, 1079) == 0 && layer_at(over, 2, SW, SH, 1920, 1079) == -1);
    puts("layers OK");
    return 0;
}
