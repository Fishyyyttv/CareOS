/* tests/host/test_theme_pkg.c -- shareable theme packages. */
#include "pure.h"
#include "theme_pkg.h"
#include "store_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    u32 c;
    assert(theme_color_parse("ff7a59", &c) && c == 0xFF7A59);
    assert(theme_color_parse("#0B1020", &c) && c == 0x0B1020);
    assert(!theme_color_parse("ff7a5", &c) && !theme_color_parse("ff7a590", &c) && !theme_color_parse("gg0000", &c));
    char h[7]; theme_color_hex(0x0A1B2C, h); assert(!strcmp(h, "0a1b2c"));
    assert(theme_color_mix(0x000000, 0xFFFFFF, 0) == 0 && theme_color_mix(0x000000, 0xFFFFFF, 255) == 0xFFFFFF);
    assert(theme_color_luma(0xFFFFFF) >= 253 && theme_color_luma(0) == 0);
    assert(theme_contrast_x10(0x000000, 0xFFFFFF) >= 200);
    assert(theme_contrast_x10(0x777777, 0x777777) <= 11);
    assert(theme_contrast_x10(0xEEF1FA, 0x0B1020) > 45);              /* the built-in dark theme reads well */

    theme_pkg_t t, u;
    theme_pkg_default(&t, true);
    strcpy(t.name, "Sunset Glow"); strcpy(t.author, "Ada");
    t.primary = 0xFF5E3A; t.bg = 0x201018; t.dark = true; t.dock_pos = 1; t.dock_autohide = true;
    t.glass_pct = 70; t.widgets = THEME_WIDGET_CLOCK | THEME_WIDGET_SYSTEM;
    char buf[1024];
    u32 n = theme_pkg_serialize(&t, buf, sizeof buf);
    assert(n == strlen(buf));
    assert(theme_pkg_parse(buf, n, &u));
    assert(!strcmp(u.name, "Sunset Glow") && !strcmp(u.author, "Ada") && u.dark);
    assert(u.primary == 0xFF5E3A && u.bg == 0x201018 && u.surface == t.surface && u.text == t.text);
    assert(u.dock_pos == 1 && u.dock_autohide && u.glass_pct == 70 && u.widgets == 5);
    assert(!theme_pkg_parse("nope", 4, &u));

    /* out-of-range input is clamped, not trusted */
    const char *bad = "CARETHEME 1\nglass=5\nwidgets=255\nprimary=zzz\nmode=light\n";
    assert(theme_pkg_parse(bad, (u32)strlen(bad), &u));
    assert(u.glass_pct == 40 && u.widgets == THEME_WIDGET_ALL && !u.dark && u.primary == 0xFF7A59);

    char id[32];
    theme_pkg_id("Sunset Glow!", id, sizeof id); assert(!strcmp(id, "sunset-glow"));
    theme_pkg_id("  ", id, sizeof id); assert(!strcmp(id, "theme"));

    /* export -> a real .care package CareHub can read, and back */
    static char care[2048];
    u32 cn = theme_pkg_make_care(&t, "1.0.0", care, sizeof care);
    assert(cn == strlen(care));
    care_manifest_t m;
    assert(care_manifest_parse(care, cn, &m));
    assert(!strcmp(m.name, "sunset-glow") && !strcmp(m.kind, "theme") && !strcmp(m.category, "Themes"));
    assert(strstr(m.tags, "dark") && !strcmp(m.author, "Ada"));
    assert(strstr(care, "FILE theme.ctheme\n") && strstr(care, "---ENDFILE---\n---END---\n"));
    memset(&u, 0, sizeof u);
    assert(theme_pkg_from_care(care, cn, &u));
    assert(u.primary == t.primary && !strcmp(u.name, "Sunset Glow") && u.widgets == 5);
    assert(!theme_pkg_from_care("CARE 1.0\nname=x\n---FILES---\n", 29, &u));
    puts("theme_pkg ok");
    return 0;
}
