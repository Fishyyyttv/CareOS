/* gui/overview_layout.c -- tile geometry for the desktop overview. */
#include "overview_layout.h"

#define OV_PAD   16
#define OV_GAP   16
#define OV_TW_MIN 72
#define OV_TW_MAX 260
#define OV_NAME_H 22

bool ov_hit(const ov_box_t *b, i32 x, i32 y) {
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

void ov_layout(ov_layout_t *L, u32 n, bool can_add, i32 sw, i32 top) {
    kmemset(L, 0, sizeof *L);
    if (n > DESK_MAX) n = DESK_MAX;
    L->n = n;
    L->has_plus = can_add && n < DESK_MAX;
    i32 slots = (i32)n + (L->has_plus ? 1 : 0);
    if (slots < 1) slots = 1;
    i32 tw = (sw - 2 * 40 - (slots - 1) * OV_GAP) / slots;
    if (tw > OV_TW_MAX) tw = OV_TW_MAX;
    if (tw < OV_TW_MIN) tw = OV_TW_MIN;
    i32 th = tw * 10 / 16;
    i32 total = slots * tw + (slots - 1) * OV_GAP;
    i32 x0 = (sw - total) / 2;
    i32 y0 = top + OV_PAD;
    for (u32 i = 0; i < n; i++) {
        i32 x = x0 + (i32)i * (tw + OV_GAP);
        L->tile[i]  = (ov_box_t){ x, y0, tw, th };
        L->name[i]  = (ov_box_t){ x, y0 + th + 6, tw, OV_NAME_H };
        L->close[i] = (ov_box_t){ x + 6, y0 + 6, 22, 22 };
    }
    if (L->has_plus) L->plus = (ov_box_t){ x0 + (i32)n * (tw + OV_GAP), y0, tw, th };
    L->strip = (ov_box_t){ 0, top, sw, OV_PAD + th + 6 + OV_NAME_H + OV_PAD };
}
