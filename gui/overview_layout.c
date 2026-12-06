/* gui/overview_layout.c -- geometry for Overview (CareOS Next).
 *
 * ov_layout: the strip of Flow cards across the top (.ovstrip, 22 px down,
 * 12 px gaps, centred). Each card is 150 px wide: 8 px padding, a 62 px
 * miniature, 7 px, then the dot / name / count row. `tile` is the card's upper
 * part (padding + miniature), `name` the label row under it; together they are
 * the card.
 *
 * ov_grid: the canvas's ovGrid() -- every window of the Flow scaled into a
 * centred grid (1, 2 or 3 columns), never above 0.62 of its size. */
#include "overview_layout.h"

#define OV_TOP    22
#define OV_GAP    12
#define OV_TW     150
#define OV_TW_MIN 72
#define OV_PAD    8
#define OV_MINI_H 62
#define OV_ROW_H  (7 + 18 + OV_PAD)                 /* gap, label row, bottom padding */
#define OV_BELOW  16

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
    if (tw > OV_TW) tw = OV_TW;
    if (tw < OV_TW_MIN) tw = OV_TW_MIN;
    i32 th = OV_PAD + OV_MINI_H;
    i32 total = slots * tw + (slots - 1) * OV_GAP;
    i32 x0 = (sw - total) / 2;
    i32 y0 = top + OV_TOP;
    for (u32 i = 0; i < n; i++) {
        i32 x = x0 + (i32)i * (tw + OV_GAP);
        L->tile[i]  = (ov_box_t){ x, y0, tw, th };
        L->name[i]  = (ov_box_t){ x, y0 + th, tw, OV_ROW_H };
        L->close[i] = (ov_box_t){ x + tw - 6 - 22, y0 + 6, 22, 22 };
    }
    if (L->has_plus) L->plus = (ov_box_t){ x0 + (i32)n * (tw + OV_GAP), y0, tw, th + OV_ROW_H };
    L->strip = (ov_box_t){ 0, top, sw, OV_TOP + th + OV_ROW_H + OV_BELOW };
}

/* wins[n]: window rectangles, already in the canvas's order (by x, then y).
 * Area: x0..x0+w, y0..y0+h. out[n]: where each window's thumbnail goes. */
void ov_grid(const ov_box_t *wins, u32 n, i32 x0, i32 y0, i32 w, i32 h, ov_box_t *out) {
    if (!n) return;
    i32 cols = n <= 1 ? 1 : n <= 4 ? 2 : 3;
    i32 rows = ((i32)n + cols - 1) / cols;
    i32 cw = w / cols, ch = h / rows;
    for (u32 i = 0; i < n; i++) {
        i32 c = (i32)i % cols, r = (i32)i / cols;
        i32 in_row = r == rows - 1 ? (i32)n - cols * (rows - 1) : cols;
        i32 offx = (cols - in_row) * cw / 2;
        i32 ww = wins[i].w > 0 ? wins[i].w : 1, wh = wins[i].h > 0 ? wins[i].h : 1;
        /* k = min((cw - 36) / w, (ch - 54) / h, 0.62), Q16 */
        i64 k = ((i64)(cw - 36) << 16) / ww, k2 = ((i64)(ch - 54) << 16) / wh, k3 = 40632;
        if (k2 < k) k = k2;
        if (k3 < k) k = k3;
        if (k < 1024) k = 1024;
        i32 tw = (i32)(((i64)ww * k) >> 16), th = (i32)(((i64)wh * k) >> 16);
        i32 cx = x0 + offx + c * cw + cw / 2, cy = y0 + r * ch + (ch - 24) / 2;
        out[i] = (ov_box_t){ cx - tw / 2, cy - th / 2, tw, th };
    }
}
