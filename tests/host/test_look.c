/* tests/host/test_look.c -- the named theme tokens and their file. */
#include "look.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *shown(const look_t *k, const char *name) {
    static char b[80]; int id = look_find(name); assert(id >= 0);
    look_show(id, look_num(k, id), look_text(k, id), b, sizeof b); return b;
}
static void every_token_has_a_name_a_type_and_a_default(void) {
    static const char *const NAMES[] = { "color.accent", "color.on_accent", "color.surface", "color.surface_variant", "color.on_surface",
        "color.glass_tint", "color.glass_opacity", "color.border", "color.shadow", "color.success", "color.warning", "color.error",
        "radius.window", "radius.panel", "radius.control", "blur.strength", "shadow.size", "shadow.opacity", "font.ui", "font.mono",
        "font.size.base", "font.size.title", "space.unit", "anim.speed", "anim.spring_omega", "wallpaper.path", "wallpaper.mode" };
    assert(LK_COUNT == sizeof NAMES / sizeof *NAMES);
    for (int i = 0; i < LK_COUNT; i++) { assert(look_find(NAMES[i]) == i && !strcmp(look_def(i)->name, NAMES[i])); }
    assert(look_find("color.acc") < 0 && look_find("") < 0 && look_find("color.accents") < 0);
    look_t k; look_init(&k);
    assert(!k.n_set && look_num(&k, LK_R_WINDOW) == 12 && look_num(&k, LK_R_PANEL) == 14 && look_num(&k, LK_R_CONTROL) == 8);
    assert(!strcmp(shown(&k, "anim.speed"), "1") && !strcmp(shown(&k, "anim.spring_omega"), "12") && !strcmp(shown(&k, "wallpaper.mode"), "fill"));
    assert(!strcmp(shown(&k, "color.glass_opacity"), "0.84"));
}
static void values_are_checked(void) {
    look_t k; look_init(&k);
    assert(look_put(&k, LK_ACCENT, "#Ff7a59") && look_num(&k, LK_ACCENT) == 0xFF7A59 && !strcmp(shown(&k, "color.accent"), "ff7a59"));
    assert(!look_put(&k, LK_ACCENT, "pink") && !look_put(&k, LK_ACCENT, "ff7a5") && !look_put(&k, LK_ACCENT, "") && look_num(&k, LK_ACCENT) == 0xFF7A59);
    assert(look_put(&k, LK_R_WINDOW, "20") && !look_put(&k, LK_R_WINDOW, "200") && !look_put(&k, LK_R_WINDOW, "-3") && !look_put(&k, LK_R_WINDOW, "1.5") && look_num(&k, LK_R_WINDOW) == 20);
    assert(look_put(&k, LK_BLUR, "0.25") && look_num(&k, LK_BLUR) == 250 && !strcmp(shown(&k, "blur.strength"), "0.25"));
    assert(look_put(&k, LK_BLUR, "1") && look_num(&k, LK_BLUR) == 1000 && !look_put(&k, LK_BLUR, "1.01") && !look_put(&k, LK_BLUR, "0.2.1") && !look_put(&k, LK_BLUR, "."));
    assert(look_put(&k, LK_SPEED, "0.005") == false && look_put(&k, LK_SPEED, "1.125") && !strcmp(shown(&k, "anim.speed"), "1.125"));
    assert(look_put(&k, LK_WALL_MODE, "tile") && look_num(&k, LK_WALL_MODE) == 2 && !look_put(&k, LK_WALL_MODE, "til") && !look_put(&k, LK_WALL_MODE, "stretch"));
    assert(look_put(&k, LK_WALL_PATH, "/home/ada/pink.png") && !strcmp(look_text(&k, LK_WALL_PATH), "/home/ada/pink.png"));
    char big[200]; memset(big, 'x', sizeof big); big[199] = 0;
    assert(!look_put(&k, LK_WALL_PATH, big) && !look_put(&k, LK_WALL_PATH, "a\nb") && !strcmp(look_text(&k, LK_WALL_PATH), "/home/ada/pink.png"));
    assert(!look_put(&k, LK_SPACE, "8") && !look_put(&k, LK_FONT_MONO, "Comic"));          /* a fixed one, and no such typeface */
    assert(!strcmp(shown(&k, "font.mono"), "jetbrains") && look_put(&k, LK_FONT_MONO, "plex") && look_num(&k, LK_FONT_MONO) == 1);
    assert(look_num(&k, LK_FONT_TITLE) == 24 && look_put(&k, LK_FONT_TITLE, "33") && !look_put(&k, LK_FONT_TITLE, "90") && look_num(&k, LK_FONT_TITLE) == 33);
    assert(!look_put(&k, -1, "1") && !look_put(&k, LK_COUNT, "1"));
    look_clear(&k, LK_R_WINDOW); assert(look_num(&k, LK_R_WINDOW) == 12 && !look_is_set(&k, LK_R_WINDOW));
}
static void a_pack_survives_the_round_trip(void) {
    look_t a, b; look_init(&a);
    char buf[LOOK_FILE_MAX]; u32 n = look_serialize(&a, buf, sizeof buf);
    assert(n && look_parse(buf, n, &b) && !b.n_set);
    look_put(&a, LK_ACCENT, "00ff88"); look_put(&a, LK_R_CONTROL, "12"); look_put(&a, LK_SHADOW_OP, "0.5"); look_put(&a, LK_WALL_MODE, "fit"); look_put(&a, LK_WALL_PATH, "/a b/c=d.png");
    n = look_serialize(&a, buf, sizeof buf);
    assert(n == strlen(buf) && look_parse(buf, n, &b) && b.n_set == 5 && !memcmp(&a, &b, sizeof a));
    for (u32 cap = 0; cap < n + 1; cap++) { char s[LOOK_FILE_MAX]; memset(s, 7, sizeof s); u32 m = look_serialize(&a, s, cap); assert(m == 0 && s[cap] == 7); }
}
static void a_bad_pack_changes_nothing(void) {
    look_t k, was; look_init(&k); look_put(&k, LK_R_PANEL, "20"); was = k;
    static const char *const BAD[] = { "", "CARELOOK", "CARELOOK 2\n", "hello", "CARELOOK 1\nradius.window=999\n", "CARELOOK 1\nradius.window\n", "CARELOOK 1\ncolor.accent=zz\n" };
    for (u32 i = 0; i < sizeof BAD / sizeof *BAD; i++) assert(!look_parse(BAD[i], (u32)strlen(BAD[i]), &k) && !memcmp(&k, &was, sizeof k));
    static const char OK[] = "CARELOOK 1\r\n# a note\r\n\r\nfuture.token=3\r\nradius.window=16";     /* newer names are skipped */
    assert(look_parse(OK, sizeof OK - 1, &k) && k.n_set == 1 && look_num(&k, LK_R_WINDOW) == 16);
    char c[64] = "CARELOOK 1\n"; u32 seed = 3;                                        /* rubbish never crashes */
    for (u32 i = 0; i < 20000; i++) { for (u32 j = 11; j < 64; j++) { seed = seed * 1664525u + 1013904223u; c[j] = (char)(seed >> 25); } look_parse(c, 64, &k); }
}
int main(void) {
    every_token_has_a_name_a_type_and_a_default(); values_are_checked(); a_pack_survives_the_round_trip(); a_bad_pack_changes_nothing();
    puts("look: ok"); return 0;
}
