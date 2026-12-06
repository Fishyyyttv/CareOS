/* gui/a11y.c -- see a11y.h. */
#include "kernel.h"
#include "gui.h"
#include "font_roles.h"
#include "a11y.h"

static bool s_big_pointer;

static void relayout_all(void) {
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

void a11y_set_text_scale(u32 pct) {
    u32 p = font_scale_snap(pct);
    if (p == font_roles_scale()) return;
    font_roles_set_scale(p);
    relayout_all();
}
u32 a11y_text_scale(void) { return font_roles_scale(); }

void a11y_set_big_pointer(bool on) {
    if (on == s_big_pointer) return;
    s_big_pointer = on;
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}
bool a11y_big_pointer(void) { return s_big_pointer; }
i32  a11y_pointer_extent(void) { return s_big_pointer ? 64 : 40; }

i32 a11y_focus_step(i32 cur, u32 n, bool back) {
    if (!n) return -1;
    if (cur < 0 || (u32)cur >= n) return back ? (i32)n - 1 : 0;
    if (back) return cur == 0 ? (i32)n - 1 : cur - 1;
    return (u32)cur + 1 >= n ? 0 : cur + 1;
}
