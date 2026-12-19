/* tests/host/test_theme_build.c -- one theme out of the designed colours, the
 * accent, a theme package, the wallpaper and the user's tokens. */
#include "theme_build.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static i32 spread(u32 c) { i32 a = c >> 16 & 255, b = c >> 8 & 255, d = c & 255, hi = a > b ? a : b, lo = a < b ? a : b; if (d > hi) hi = d; if (d < lo) lo = d; return hi - lo; }
static u32 s_px[PALETTE_SIDE * PALETTE_SIDE];
static palette_t pal(u32 c) { palette_t p; for (u32 i = 0; i < PALETTE_SIDE * PALETTE_SIDE; i++) s_px[i] = c; assert(palette_extract(s_px, PALETTE_SIDE * PALETTE_SIDE, &p)); return p; }

/* Everything people read, on everything it can stand on. */
static void readable(const theme_t *t, const char *what) {
    const u32 fg[] = { t->text, t->dim, t->muted, t->ink2, t->tx3, t->ac_tx, t->success, t->warning, t->error };
    const u32 bg[] = { t->surface, t->card, t->pane, t->pop, t->shelf, t->field };
    for (u32 f = 0; f < sizeof fg / 4; f++) for (u32 b = 0; b < sizeof bg / 4; b++)
        if (palette_contrast(fg[f], bg[b]) < 450) { printf("%s dark=%d: text %u (%06x) on %u (%06x) is %u\n", what, t->is_dark, f, fg[f], b, bg[b], palette_contrast(fg[f], bg[b])); abort(); }
    assert(palette_contrast(t->ac_ink, t->ac) >= 450 && palette_contrast(t->text, t->ac_soft) >= 450 && palette_contrast(t->text, t->hover2) >= 450);
}
static void without_a_wallpaper_the_designed_colours_are_untouched(void) {
    theme_inputs_t in; memset(&in, 0, sizeof in); theme_t t;
    theme_build(&in, true, &t);
    assert(t.is_dark && t.surface == 0x171B26 && t.ac == 0xFF8562 && t.ac_ink == 0x2E1108 && t.ac_tx == 0xFFA387 && t.primary == t.ac && t.text == 0xE8EAF1);
    in.accent = 1; theme_build(&in, false, &t);
    assert(!t.is_dark && t.surface == 0xFFFFFF && t.ac == 0x4A58D9 && t.ac_ink == 0xFFFFFF && t.ac_tx == 0x3F4CC4 && t.selection == t.ac_soft);
}
static void a_pink_wallpaper_gives_a_pink_desktop(void) {
    palette_t p = pal(0xF29AB8); theme_inputs_t in; memset(&in, 0, sizeof in); in.palette = &p; theme_t t;
    for (int d = 0; d < 2; d++) {
        theme_build(&in, d, &t); readable(&t, "pink");
        const u32 all[] = { t.ac, t.ac_soft, t.surface, t.pane, t.card, t.shelf, t.pop, t.hover2, t.line, t.bg, t.wb, t.term, t.field };
        for (u32 i = 0; i < sizeof all / 4; i++) { if ((all[i] >> 16 & 255) <= (all[i] >> 8 & 255)) { printf("%u %06x\n", i, all[i]); abort(); } }
    }
}
static void a_gray_wallpaper_gives_gray(void) {
    palette_t p = pal(0x808080); theme_inputs_t in; memset(&in, 0, sizeof in); in.palette = &p; theme_t t;
    for (int d = 0; d < 2; d++) {
        theme_build(&in, d, &t); readable(&t, "gray");
        assert(spread(t.ac) <= 2 && spread(t.surface) <= 1 && spread(t.text) <= 1 && spread(t.shelf) <= 1 && spread(t.ac_soft) <= 2);
        assert(spread(t.error) > 40);                      /* an error still looks like one */
    }
}
static void any_wallpaper_is_readable(void) {
    u32 seed = 11; theme_inputs_t in; memset(&in, 0, sizeof in); theme_t t;
    for (u32 i = 0; i < 300; i++) {
        seed = seed * 1664525u + 1013904223u; palette_t p = pal(seed >> 8); in.palette = &p;
        for (int d = 0; d < 2; d++) { theme_build(&in, d, &t); readable(&t, "random"); }
    }
}
static void a_theme_package_wins_over_the_wallpaper(void) {
    palette_t p = pal(0x30A060); theme_pkg_t c; theme_pkg_default(&c, true); c.primary = 0x8844FF; c.surface = 0x202020; c.bg = 0x101010; c.text = 0xF0F0F0;
    theme_inputs_t in; memset(&in, 0, sizeof in); in.palette = &p; in.custom = &c; in.custom_accent = true; theme_t t;
    theme_build(&in, true, &t); assert(t.surface == 0x202020 && t.ac == 0x8844FF && t.text == 0xF0F0F0);
    in.custom_accent = false; in.accent = 2; theme_build(&in, true, &t); assert(t.surface == 0x202020 && t.ac == 0xE9B04F);
    theme_t w; in.custom = NULL; theme_build(&in, false, &w); in.custom = &c; theme_build(&in, false, &t);
    assert(!memcmp(&t, &w, sizeof t));                     /* a dark package says nothing about the light theme */
}
static void the_users_tokens_win_over_everything(void) {
    palette_t p = pal(0x30A060); look_t k; look_init(&k); theme_inputs_t in; memset(&in, 0, sizeof in); in.palette = &p; in.look = &k; theme_t t;
    look_put(&k, LK_ACCENT, "2244ff"); look_put(&k, LK_SURFACE, "fff4e0"); look_put(&k, LK_ERROR, "aa0000"); look_put(&k, LK_BORDER, "112233");
    theme_build(&in, false, &t);
    assert(t.ac == 0x2244FF && t.primary == 0x2244FF && t.surface == 0xFFF4E0 && t.window_body == 0xFFF4E0 && t.error == 0xAA0000 && t.line == 0x112233 && t.border == 0x112233);
    assert(palette_contrast(t.ac_ink, t.ac) >= 450 && palette_contrast(t.text, t.surface) >= 450 && palette_contrast(t.dim, t.surface) >= 450);
    look_put(&k, LK_SURFACE, "101010"); theme_build(&in, false, &t);       /* a dark window in the light theme */
    assert(palette_contrast(t.text, t.surface) >= 450 && palette_contrast(t.text, t.card) >= 450);
    look_put(&k, LK_ON_SURFACE, "00ff00"); look_put(&k, LK_ON_ACCENT, "ffff00"); theme_build(&in, false, &t);
    assert(t.text == 0x00FF00 && t.ac_ink == 0xFFFF00);    /* said outright: taken as said */
}
static void high_contrast_stays_high_contrast(void) {
    palette_t p = pal(0xF29AB8); theme_inputs_t in; memset(&in, 0, sizeof in); in.palette = &p; in.high_contrast = true; theme_t t;
    theme_build(&in, true, &t); assert(t.text == 0xFFFFFF && t.surface == 0x05070B && t.ac_line == t.ac); readable(&t, "contrast");
    theme_build(&in, false, &t); assert(t.text == 0 && t.surface == 0xFFFFFF); readable(&t, "contrast");
}
int main(void) {
    without_a_wallpaper_the_designed_colours_are_untouched(); a_pink_wallpaper_gives_a_pink_desktop(); a_gray_wallpaper_gives_gray();
    any_wallpaper_is_readable(); a_theme_package_wins_over_the_wallpaper(); the_users_tokens_win_over_everything(); high_contrast_stays_high_contrast();
    puts("theme_build: ok"); return 0;
}
