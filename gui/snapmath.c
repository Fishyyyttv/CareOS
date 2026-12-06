/* gui/snapmath.c -- snap zones, drag targets, Super+arrow steps. See snapmath.h. */
#include "snapmath.h"

static snap_rect_t R(i32 x, i32 y, i32 w, i32 h) { snap_rect_t r = { x, y, w, h }; return r; }

snap_rect_t snap_zone(int mode, i32 sw, i32 uh) {
    i32 hw = sw / 2, hh = uh / 2;
    switch (mode) {
    case SNAPM_LEFT:   return R(0, 0, hw, uh);
    case SNAPM_RIGHT:  return R(hw, 0, sw - hw, uh);
    case SNAPM_TOP:    return R(0, 0, sw, hh);
    case SNAPM_BOTTOM: return R(0, hh, sw, uh - hh);
    case SNAPM_TL:     return R(0, 0, hw, hh);
    case SNAPM_TR:     return R(hw, 0, sw - hw, hh);
    case SNAPM_BL:     return R(0, hh, hw, uh - hh);
    case SNAPM_BR:     return R(hw, hh, sw - hw, uh - hh);
    case SNAPM_FULL:   return R(0, 0, sw, uh);
    default:           return R(0, 0, 0, 0);
    }
}

i32 snap_corner_size(i32 sw, i32 uh) {
    i32 c = (sw < uh ? sw : uh) / 8;
    return c < 48 ? 48 : c;
}

int snap_mode_at(i32 px, i32 py, i32 sw, i32 uh, i32 corner) {
    bool left = px < SNAPM_EDGE, right = px >= sw - SNAPM_EDGE;
    bool top = py < SNAPM_EDGE;
    bool upper = py < corner, lower = py >= uh - corner;      /* the pointer may sit on the Shelf: still "lower" */
    if (left)  return upper ? SNAPM_TL : lower ? SNAPM_BL : SNAPM_LEFT;
    if (right) return upper ? SNAPM_TR : lower ? SNAPM_BR : SNAPM_RIGHT;
    if (top) {
        if (px < corner) return SNAPM_TL;
        if (px >= sw - corner) return SNAPM_TR;
        return SNAPM_FULL;
    }
    return SNAPM_NONE;
}

int snap_key(int cur, int dir) {
    switch (dir) {
    case 0:   /* left */
        switch (cur) {
        case SNAPM_RIGHT: return SNAPM_NONE;
        case SNAPM_TR: return SNAPM_TL;
        case SNAPM_BR: return SNAPM_BL;
        case SNAPM_TL: case SNAPM_BL: return cur;
        default: return SNAPM_LEFT;
        }
    case 1:   /* right */
        switch (cur) {
        case SNAPM_LEFT: return SNAPM_NONE;
        case SNAPM_TL: return SNAPM_TR;
        case SNAPM_BL: return SNAPM_BR;
        case SNAPM_TR: case SNAPM_BR: return cur;
        default: return SNAPM_RIGHT;
        }
    case 2:   /* up */
        switch (cur) {
        case SNAPM_LEFT: return SNAPM_TL;
        case SNAPM_RIGHT: return SNAPM_TR;
        case SNAPM_BL: return SNAPM_LEFT;
        case SNAPM_BR: return SNAPM_RIGHT;
        case SNAPM_TL: case SNAPM_TR: return cur;
        case SNAPM_BOTTOM: return SNAPM_NONE;
        default: return SNAPM_FULL;
        }
    case 3:   /* down */
        switch (cur) {
        case SNAPM_FULL: return SNAPM_NONE;
        case SNAPM_LEFT: return SNAPM_BL;
        case SNAPM_RIGHT: return SNAPM_BR;
        case SNAPM_TL: return SNAPM_LEFT;
        case SNAPM_TR: return SNAPM_RIGHT;
        case SNAPM_TOP: return SNAPM_NONE;
        default: return SNAPM_MINIMIZE;
        }
    default: return cur;
    }
}

int snap_partner(int cur) {
    switch (cur) {
    case SNAPM_LEFT:   return SNAPM_RIGHT;
    case SNAPM_RIGHT:  return SNAPM_LEFT;
    case SNAPM_TOP:    return SNAPM_BOTTOM;
    case SNAPM_BOTTOM: return SNAPM_TOP;
    default:           return SNAPM_NONE;
    }
}

u32 snap_assist_grid(snap_rect_t a, u32 n, i32 gap, i32 max_w, i32 max_h, snap_rect_t *out) {
    if (!n || a.w <= 2 * gap || a.h <= 2 * gap) return 0;
    /* Fewest rows such that the cards stay at least 3:2-ish and fit. */
    u32 best_cols = 1;
    i32 best_w = 0;
    for (u32 cols = 1; cols <= n; cols++) {
        u32 rows = (n + cols - 1) / cols;
        i32 cw = (a.w - gap * (i32)(cols + 1)) / (i32)cols;
        i32 ch = (a.h - gap * (i32)(rows + 1)) / (i32)rows;
        if (cw <= 0 || ch <= 0) break;
        if (cw > max_w) cw = max_w;
        if (cw * 2 > ch * 3) cw = ch * 3 / 2;     /* height limits the width */
        if (cw > best_w) { best_w = cw; best_cols = cols; }
    }
    if (best_w < 24) return 0;
    u32 cols = best_cols, rows = (n + cols - 1) / cols;
    i32 cw = best_w, ch = cw * 2 / 3;
    if (ch > max_h) { ch = max_h; }
    i32 gh = (i32)rows * ch + (i32)(rows - 1) * gap;
    i32 y0 = a.y + (a.h - gh) / 2;
    for (u32 i = 0; i < n; i++) {
        u32 row = i / cols, col = i % cols;
        u32 in_row = row == rows - 1 ? n - row * cols : cols;
        i32 gw = (i32)in_row * cw + (i32)(in_row - 1) * gap;
        i32 x0 = a.x + (a.w - gw) / 2;
        out[i] = R(x0 + (i32)col * (cw + gap), y0 + (i32)row * (ch + gap), cw, ch);
    }
    return n;
}
