/* gui/latecursor.c -- the compositor task (see latecursor.h). */
#include "latecursor.h"
#include "hang.h"
#include "a11y.h"
#include "careshell.h"
#include "wl/wl_careos.h"

#define BOX_MAX 80
static u32 s_under[BOX_MAX * BOX_MAX];      /* what is under the arrow, as presented */
static rect_t s_box;
static i32 s_x, s_y;
static u32 s_tint, s_moves;
static volatile bool s_valid;               /* picture, arrow and s_under belong together */

rect_t pointer_box(i32 x, i32 y) {
    rect_t own;
    if (wl_win_cursor_box(x, y, &own)) return own;
    i32 o = a11y_big_pointer() ? 16 : 8;    /* resize arrows and the text pointer reach left of and above the point */
    i32 e = a11y_pointer_extent() + o;
    return rect_make(x - o, y - o, e, e);
}

void latecursor_drop(void) { s_valid = false; }
void latecursor_lift(u32 *px) {
    if (!s_valid) return;
    for (i32 r = 0; r < s_box.h; r++) for (i32 c = 0; c < s_box.w; c++) {
        i32 x = s_box.x + c, y = s_box.y + r;
        if (x >= 0 && y >= 0 && x < (i32)SCREEN_W && y < (i32)SCREEN_H) px[(size_t)y * SCREEN_W + (u32)x] = s_under[r * s_box.w + c];
    }
}
u32  latecursor_moves(void) { return s_moves; }
bool latecursor_pos(i32 *x, i32 *y) { if (!s_valid) return false; *x = s_x; *y = s_y; return true; }

void latecursor_frame_begin(i32 x, i32 y) {
    s_valid = false;
    s_x = x; s_y = y;
    s_box = pointer_box(x, y);
}

/* The frame may be composed in several clipped passes. Each refreshes its part;
 * the rest still holds from the frame before, or is covered by another pass when
 * the pointer moved (both its boxes are damaged then). */
static void pointer_draw(void) {
    mouse_draw_cursor(s_x, s_y);
    if (!s_tint) return;
    for (i32 r = 0; r < s_box.h; r++)       /* night light: what is under the arrow has it already */
        for (i32 c = 0; c < s_box.w; c++) {
            u32 p = gfx_getpixel(s_box.x + c, s_box.y + r);
            if (p == s_under[r * s_box.w + c]) continue;
            gfx_nightlight_px(&p, 1, s_tint);
            gfx_setpixel(s_box.x + c, s_box.y + r, p);
        }
}

void latecursor_draw(u32 tint) {
    s_tint = tint;
    gfx_read_clipped(s_box.x, s_box.y, s_box.w, s_box.h, s_under);
    pointer_draw();
}

void latecursor_frame_end(void) { s_valid = true; }

static void move_to(i32 x, i32 y) {
    rect_t was = s_box, now = pointer_box(x, y);
    gfx_ctx_t saved;
    gfx_present_settle();                   /* the host may still be reading the last frame */
    gfx_target_begin(&g_screen_buf, &saved);
    gfx_blit_argb(was.x, was.y, s_under, was.w, was.h, 0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    gfx_snapshot_rect(now.x, now.y, now.w, now.h, s_under);
    s_box = now; s_x = x; s_y = y;
    pointer_draw();
    gfx_target_end(&saved);
    gfx_present_now(was, now);
    s_moves++;
}

static void compositor_task(void) {
    for (;;) {
        task_sleep_until((timer_ms() / GUI_FRAME_MIN_MS + 1) * GUI_FRAME_MIN_MS);
        if (!s_valid || !(hang_in_app() || careshell_busy()) || mouse_is_relative()) continue;
        i32 x, y;
        mouse_peek(&x, &y);
        if (x != s_x || y != s_y) move_to(x, y);
    }
}

void latecursor_start(void) {
    static bool started;
    if (started) return;
    int t = task_create("compositor", compositor_task);
    if (t < 0) { serial_write("  [gui] no compositor task: the pointer waits for busy apps\n"); return; }
    task_set_high_priority(t);
    started = true;
}
