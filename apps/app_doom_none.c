/* Built instead of app_doom.c when the DOOM sources (the doomgeneric
 * submodule) or DOOM1.WAD are missing: the DOOM entry still opens, and
 * says how to add the game. */
#include "kernel.h"
#include "../gui/gui.h"

void app_doom_init(window_t *w) {
    kstrncpy(w->title, "DOOM (not included)", 31);
    serial_write("[doom] not in this build\n");
}

void app_doom_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->surface);
    static const char *l1 = "DOOM is not included in this build";
    static const char *l2 = "Add the doomgeneric submodule and your own DOOM1.WAD,";
    static const char *l3 = "then build CareOS again.";
    i32 y = cr.y + cr.h / 2 - 34;
    gfx_str_role(cr.x + (cr.w - gfx_str_role_width(l1, FONT_ROLE_UI, 1, FONT_W_BOLD)) / 2, y, l1,
                 g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(cr.x + (cr.w - gfx_str_role_width(l2, FONT_ROLE_UI, 1, FONT_W_REGULAR)) / 2, y + 30, l2,
                 g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    gfx_str_role(cr.x + (cr.w - gfx_str_role_width(l3, FONT_ROLE_UI, 1, FONT_W_REGULAR)) / 2, y + 52, l3,
                 g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
}

void app_doom_key(window_t *w, char c) { (void)w; (void)c; }
bool app_doom_wants_mouse(void) { return false; }
bool app_doom_new_frame(void) { return false; }
bool app_doom_on_exit(int status) { (void)status; return false; }
