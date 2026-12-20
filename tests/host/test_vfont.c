/* Text at any size (gui/vfont.c). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vfont.h"
static const char *FILES[VF_COUNT] = { "ui", "ui_bold", "display", "display_big", "mono", "mono_bold" };
static u8 *load(const char *name, u32 *len) {
    char p[96]; snprintf(p, sizeof p, "fonts/scaled/%s.ttf", name);
    FILE *f = fopen(p, "rb"); assert(f);
    fseek(f, 0, SEEK_END); *len = (u32)ftell(f); rewind(f);
    u8 *b = malloc(*len); assert(fread(b, 1, *len, f) == *len); fclose(f);
    return b;
}
#define ALL 0xFFFFFFFFu
typedef struct { i32 x0, x1, y0, y1; u32 n; } box_t;
static void put(void *u, i32 x, i32 y, const u8 *cov, i32 w, i32 h) {
    box_t *b = u; assert(cov && w > 0 && h > 0);
    if (!b->n || x < b->x0) b->x0 = x;
    if (!b->n || x + w > b->x1) b->x1 = x + w;
    if (!b->n || y < b->y0) b->y0 = y;
    if (!b->n || y + h > b->y1) b->y1 = y + h;
    b->n++;
}
int main(void) {
    vglyph_t g; vmetrics_t m;
    assert(!vfont_metrics(VF_UI, 20, &m));                                /* nothing loaded yet */
    assert(vfont_width(VF_UI, 20, 0, "abc", ALL) == 0);
    assert(!vfont_use(VF_UI, (const u8 *)"this is not a font at all", 25));
    for (u32 i = 0; i < VF_COUNT; i++) { u32 n; u8 *b = load(FILES[i], &n); assert(vfont_use(i, b, n)); }
    assert(!vfont_use(VF_COUNT, (const u8 *)"x", 1));

    /* Every size gives a glyph of that size, with soft edges. */
    for (u32 f = 0; f < VF_COUNT; f++)
        for (i32 px = 8; px <= 320; px += 13) {
            assert(vfont_metrics(f, px, &m));
            assert(m.cap > px * 60 / 100 && m.cap < px * 80 / 100 + 2 && m.line_h >= m.ascent + m.descent && m.ascent > m.cap);
            assert(vfont_glyph(f, px, 'H', &g));
            assert(abs(g.h - m.cap) <= 1 && g.oy == -g.h && g.adv > 0);
            u32 full = 0; for (i32 i = 0; i < g.w * g.h; i++) full += g.cov[i] > 200;
            if (px > 30) assert(full > 0);
        }
    assert(vfont_glyph(VF_DISPLAY, 60, 'O', &g));
    u32 soft = 0; for (i32 i = 0; i < g.w * g.h; i++) soft += g.cov[i] > 20 && g.cov[i] < 235;
    assert(soft > 20);

    /* Sizes are held to what can be drawn. */
    assert(vfont_glyph(VF_UI, 100000, 'H', &g) && g.h <= VF_MAX);
    assert(vfont_glyph(VF_UI, -5, 'H', &g) && g.h >= 1);

    /* Width grows with the size and is where the ink ends. */
    i32 a = vfont_width(VF_UI, 20, 0, "Hello there", ALL), b = vfont_width(VF_UI, 40, 0, "Hello there", ALL);
    assert(a > 80 && abs(b - 2 * a) <= 2);
    assert(vfont_width(VF_UI, 40, 0, "Hello there", 5) == vfont_width(VF_UI, 40, 0, "Hello", ALL));
    assert(vfont_width(VF_UI, 40, 0, "", ALL) == 0 && vfont_width(VF_UI, 40, 0, NULL, ALL) == 0);
    assert(vfont_width(VF_DISPLAY, 100, -40, "12:34", ALL) < vfont_width(VF_DISPLAY, 100, 0, "12:34", ALL));
    box_t box = { 0 };
    vfont_draw(VF_UI, 40, 0, 100, 200, "Hxg", ALL, put, &box);
    assert(box.n == 3 && box.x0 >= 98 && box.x1 <= 102 + vfont_width(VF_UI, 40, 0, "Hxg", ALL));
    assert(box.y0 < 200 && box.y1 > 200);                                  /* the g hangs below the line */
    /* Pairs are set closer together. */
    assert(vfont_width(VF_UI, 200, 0, "AV", ALL) < vfont_width(VF_UI, 200, 0, "A", ALL) + vfont_width(VF_UI, 200, 0, "V", ALL));
    /* Code stays on its grid. */
    assert(vfont_width(VF_MONO, 50, 0, "iiii", ALL) == vfont_width(VF_MONO, 50, 0, "WWWW", ALL));
    /* A space has a width and no ink. */
    assert(vfont_glyph(VF_UI, 40, ' ', &g) && g.adv > 0 && g.w == 0);

    /* What fits in a line: whole letters, whole words, never nothing. */
    static const char L[] = "One two three\nfour";
    assert(vfont_fit(VF_UI, 20, 0, L, 10000) == 13);                      /* the line ends there */
    assert(vfont_fit(VF_UI, 20, 0, L, 0) == 0);
    for (i32 room = 1; room < 200; room += 3) {
        u32 k = vfont_fit(VF_UI, 20, 0, L, room);
        assert(vfont_width(VF_UI, 20, 0, L, k) <= room && (k == 13 || vfont_width(VF_UI, 20, 0, L, k + 1) > room));
        u32 skip, b = vfont_break(VF_UI, 20, 0, L, room, &skip);
        assert(b >= 1 && b <= 13 && skip >= b);
        if (room > vfont_width(VF_UI, 20, 0, "three", ALL)) assert(b == 3 || b == 7 || b == 13);
    }
    u32 skip; assert(vfont_break(VF_UI, 20, 0, L, 10000, &skip) == 13 && skip == 14);
    assert(vfont_break(VF_UI, 20, 0, L, vfont_width(VF_UI, 20, 0, "One two", ALL) + 2, &skip) == 7 && skip == 8);
    assert(vfont_break(VF_UI, 20, 0, "\xE2\x82\xAC\xE2\x82\xAC", 1, &skip) == 3 && skip == 3);      /* a letter is never cut in two */
    assert(vfont_break(VF_UI, 20, 0, "", 50, &skip) == 0 && skip == 0);
    assert(vfont_break(VF_UI, 20, 0, "\nx", 50, &skip) == 0 && skip == 1);

    /* Letters outside ASCII; a bad byte is one sign, and reading never runs past the end. */
    const char *s = "\xC3\xA9\xE2\x82\xAC" "A", *e = s + 6;
    assert(vfont_utf8(&s, e) == 0xE9 && vfont_utf8(&s, e) == 0x20AC && vfont_utf8(&s, e) == 'A' && vfont_utf8(&s, e) == 0);
    const char bad[] = { (char)0xFF, 'a', (char)0xE2, (char)0x82, 0 };
    s = bad; assert(vfont_utf8(&s, bad + 4) == 0xFFFD && vfont_utf8(&s, bad + 4) == 'a' && vfont_utf8(&s, bad + 4) == 0xFFFD);
    while (vfont_utf8(&s, bad + 4)) { }
    assert(s == bad + 4);
    const char over[] = { (char)0xC0, (char)0x80, 'z', 0 };                  /* a zero in disguise */
    s = over; assert(vfont_utf8(&s, over + 3) == 0xFFFD);
    assert(vfont_glyph(VF_UI, 40, 0xE9, &g) && g.h > vfont_width(VF_UI, 40, 0, "i", ALL));
    vglyph_t h; assert(vfont_glyph(VF_UI, 40, 0x4E00, &h) && h.adv > 0);     /* no such letter: the empty box */

    /* What a typeface lacks comes from another: Greek in the interface font, Cyrillic in the display one. */
    vglyph_t box_; assert(vfont_glyph(VF_UI, 40, 0x4E00, &box_));
    static const u32 LACK[][2] = { { VF_UI, 0x3A9 }, { VF_UI_BOLD, 0x3B1 }, { VF_DISPLAY, 0x416 }, { VF_DISPLAY_BIG, 0x3A9 } };
    for (u32 i = 0; i < 4; i++) {
        vglyph_t m_; assert(vfont_glyph(LACK[i][0], 40, 0x4E00, &m_) && vfont_glyph(LACK[i][0], 40, LACK[i][1], &g) && g.w > 0);
        assert(g.w != m_.w || g.h != m_.h);
    }

    /* Kept: the same again draws nothing new. The store never outgrows its limit. */
    u32 bytes, n, made, again;
    vfont_width(VF_UI, 33, 0, "The same words", ALL);
    box = (box_t){ 0 }; vfont_draw(VF_UI, 33, 0, 0, 50, "The same words", ALL, put, &box);
    vfont_stats(&bytes, &n, &made);
    vfont_draw(VF_UI, 33, 0, 0, 50, "The same words", ALL, put, &box);
    vfont_stats(&bytes, &n, &again); assert(again == made && n > 0 && bytes > 0);
    for (i32 px = 100; px < 400; px++) for (u32 c = 'A'; c < 'H'; c++) { assert(vfont_glyph(VF_DISPLAY_BIG, px, c, &g)); vfont_stats(&bytes, &n, &made); assert(bytes <= VF_CACHE_BYTES); }
    vfont_forget(); vfont_stats(&bytes, &n, &made); assert(!bytes && !n);
    puts("test_vfont: ok");
    return 0;
}
