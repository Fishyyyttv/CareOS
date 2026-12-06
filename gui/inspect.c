/* gui/inspect.c -- the pixel inspector (v0.10 exact drawing).
 *
 * Care+Shift+G (Ctrl+Alt+I in a VM) overlays the 4 px layout grid, outlines
 * every box the drawing library filled or outlined this frame, and labels the
 * smallest box under the pointer with its position and size. A box that is off
 * the 4 px grid is outlined in red, the rest in the inspector's cyan. While it
 * is on, every frame is composed whole, so the box list is complete. */
#include "gui.h"
#include "inspect.h"

#define INSPECT_MAX 768

bool g_inspect_on = false;
static rect_t s_box[INSPECT_MAX];
static bool   s_cont[INSPECT_MAX];       /* a window or its client area: any size */
static u32 s_n;
static bool s_drawing;                   /* the overlay's own boxes are not recorded */

void inspect_toggle(void) { g_inspect_on = !g_inspect_on; s_n = 0; }
void inspect_frame_begin(void) { s_n = 0; }

void inspect_note_slow(i32 x, i32 y, i32 w, i32 h) {
    if (s_drawing || w <= 0 || h <= 0 || s_n >= INSPECT_MAX) return;
    if (w >= (i32)SCREEN_W && h >= (i32)SCREEN_H) return;   /* backdrops tell nothing */
    s_cont[s_n] = false;
    s_box[s_n++] = rect_make(x, y, w, h);
}
void inspect_container_slow(i32 x, i32 y, i32 w, i32 h) {
    if (s_drawing || w <= 0 || h <= 0 || s_n >= INSPECT_MAX) return;
    s_cont[s_n] = true;
    s_box[s_n++] = rect_make(x, y, w, h);
}

/* Sizes must be whole multiples of 4; a position is judged against the
 * smallest box that encloses it (a button inside its window), because windows
 * themselves sit wherever they are dragged. */
static i32 parent_of(u32 k) {
    i32 best = -1; i64 ba = 0; rect_t r = s_box[k];
    for (u32 i = 0; i < s_n; i++) {
        if (i == k) continue;
        rect_t p = s_box[i];
        if (p.x > r.x || p.y > r.y || p.x + p.w < r.x + r.w || p.y + p.h < r.y + r.h) continue;
        if (p.w == r.w && p.h == r.h) continue;          /* same box drawn twice (fill + outline) */
        i64 a = (i64)p.w * p.h;
        if (best < 0 || a < ba) { best = (i32)i; ba = a; }
    }
    return best;
}
static bool on_grid_k(u32 k) {
    rect_t r = s_box[k];
    if (s_cont[k]) return true;
    for (u32 i = 0; i < s_n; i++)                       /* the window body drawn over its container */
        if (s_cont[i] && s_box[i].x == r.x && s_box[i].y == r.y && s_box[i].w == r.w && s_box[i].h == r.h) return true;
    if ((r.w & 3) || (r.h & 3)) return false;
    i32 p = parent_of(k);
    if (p < 0) return true;
    return ((r.x - s_box[p].x) & 3) == 0 && ((r.y - s_box[p].y) & 3) == 0;
}

void inspect_draw(const mouse_t *m) {
    if (!g_inspect_on) return;
    s_drawing = true;
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    /* The grid: 16 px lines everywhere, the 4 px grid around the pointer
     * (all of it every frame cost ~1 M blends). */
    for (i32 x = 0; x < sw; x += 16) gfx_rect_blend(x, 0, 1, sh, 0x00E5FFu, 40);
    for (i32 y = 0; y < sh; y += 16) gfx_rect_blend(0, y, sw, 1, 0x00E5FFu, 40);
    if (m) {
        i32 gx0 = (m->x - 96) & ~3, gy0 = (m->y - 96) & ~3;
        for (i32 x = gx0; x < gx0 + 192; x += 4) if (x & 15) gfx_rect_blend(x, gy0, 1, 192, 0x00E5FFu, 26);
        for (i32 y = gy0; y < gy0 + 192; y += 4) if (y & 15) gfx_rect_blend(gx0, y, 192, 1, 0x00E5FFu, 26);
    }
    /* Every box, and the smallest one under the pointer. */
    i32 hit = -1; i64 best = 0;
    for (u32 i = 0; i < s_n; i++) {
        rect_t r = s_box[i];
        gfx_rect_outline(r.x, r.y, r.w, r.h, on_grid_k(i) ? 0x00C8E0u : 0xFF3B5Cu);
        if (m && rect_contains(r, m->x, m->y)) {
            i64 a = (i64)r.w * r.h;
            if (hit < 0 || a < best) { hit = (i32)i; best = a; }
        }
    }
    if (hit >= 0) {
        rect_t r = s_box[hit]; u32 i = (u32)hit;
        gfx_rect_blend(r.x, r.y, r.w, r.h, 0xFFD400u, 60);
        gfx_rect_outline(r.x - 1, r.y - 1, r.w + 2, r.h + 2, 0xFFD400u);
        char t[80];
        i32 p = parent_of(i);
        i32 rx = p >= 0 ? r.x - s_box[p].x : r.x, ry = p >= 0 ? r.y - s_box[p].y : r.y;
        ksprintf(t, "%s x %d  y %d  w %d  h %d%s", p >= 0 ? "in parent:" : "screen:", (int)rx, (int)ry, (int)r.w, (int)r.h, on_grid_k(i) ? "" : "  off grid");
        i32 tw = gfx_str_width(t) + 16, tx = m->x + 16, ty = m->y + 20;
        if (tx + tw > sw) tx = sw - tw - 4;
        if (ty + 24 > sh) ty = m->y - 28;
        gfx_rect(tx, ty, tw, 22, 0x101418u);
        gfx_rect_outline(tx, ty, tw, 22, on_grid_k(i) ? 0x00C8E0u : 0xFF3B5Cu);
        gfx_str(tx + 8, ty + 4, t, 0xFFFFFFu, COL_TRANSPARENT);
    }
    {   /* legend */
        char t[64]; ksprintf(t, "Pixel inspector  %d boxes  (Care+Shift+G)", (int)s_n);
        i32 tw = gfx_str_width(t) + 16;
        gfx_rect(12, 12, tw, 22, 0x101418u);
        gfx_str(20, 16, t, 0xFFFFFFu, COL_TRANSPARENT);
    }
    s_drawing = false;
}
