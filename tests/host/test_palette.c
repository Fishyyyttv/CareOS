/* tests/host/test_palette.c -- colours taken from a wallpaper. */
#include "palette.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N PALETTE_SIDE
static u32 s_px[N * N];
static i32 R(u32 c) { return (i32)(c >> 16 & 255); }
static i32 G(u32 c) { return (i32)(c >> 8 & 255); }
static i32 B(u32 c) { return (i32)(c & 255); }
static i32 spread(u32 c) { i32 a = R(c), b = G(c), d = B(c), hi = a > b ? a : b, lo = a < b ? a : b; if (d > hi) hi = d; if (d < lo) lo = d; return hi - lo; }
static i32 far(u32 a, u32 b) { return abs(R(a) - R(b)) + abs(G(a) - G(b)) + abs(B(a) - B(b)); }
static void fill(u32 c) { for (u32 i = 0; i < N * N; i++) s_px[i] = c; }
/* The last pct % of the picture, with a little deterministic noise. */
static void part(u32 pct, u32 c) {
    for (u32 i = N * N * (100 - pct) / 100; i < N * N; i++) {
        i32 d = (i32)(i * 2654435761u >> 29) - 4;
        s_px[i] = (u32)((R(c) + d) & 255) << 16 | (u32)((G(c) + d) & 255) << 8 | (u32)((B(c) + d) & 255);
    }
}

static void oklab_there_and_back(void) {
    for (u32 r = 0; r < 256; r += 15) for (u32 g = 0; g < 256; g += 15) for (u32 b = 0; b < 256; b += 15) {
        u32 c = r << 16 | g << 8 | b;
        assert(far(palette_mix(c, c, 128), c) == 0);
        assert(palette_mix(c, 0x123456, 0) == c && palette_mix(c, 0x123456, 255) == 0x123456);
    }
    u32 last = 0;                                         /* black to white only gets lighter, and stays gray */
    for (u32 t = 0; t < 256; t++) { u32 c = palette_mix(0, 0xFFFFFF, (u8)t); assert(spread(c) <= 1 && c >= last); last = c; }
}
static void lightness_and_contrast(void) {
    assert(palette_lightness(0) == 0 && palette_lightness(0xFFFFFF) == 1000);
    assert(palette_contrast(0, 0xFFFFFF) == 2100 && palette_contrast(0x777777, 0x777777) == 100);
    assert(abs((i32)palette_contrast(0x767676, 0xFFFFFF) - 454) <= 1);      /* the well-known 4.54:1 gray */
}
static void the_accent_is_vivid_not_the_commonest_gray(void) {
    palette_t p;
    fill(0x7A7C80); part(14, 0xD02878);
    assert(palette_extract(s_px, N * N, &p) && !p.gray);
    assert(R(p.accent) > G(p.accent) + 60 && B(p.accent) > G(p.accent));
    assert(far(p.ground, 0x7A7C80) < 24);                  /* the surfaces follow the commonest */
}
static void a_few_odd_pixels_do_not_win(void) {
    palette_t p;
    fill(0x2060C0); s_px[5] = 0xFF0000; s_px[900] = 0x00FF00;
    assert(palette_extract(s_px, N * N, &p) && B(p.accent) > R(p.accent) + 60);
}
static void a_gray_picture_is_gray(void) {
    palette_t p;
    for (u32 i = 0; i < N * N; i++) { u32 v = i * 255 / (N * N); s_px[i] = v << 16 | v << 8 | v; }
    assert(palette_extract(s_px, N * N, &p) && p.gray);
    palette_accent_t a = palette_accent(&p, true, 0x171B26), l = palette_accent(&p, false, 0xFFFFFF);
    assert(spread(a.ac) <= 2 && spread(a.ink) <= 2 && spread(a.tx) <= 2 && spread(l.ac) <= 2);
    assert(spread(palette_tint(0x171B26, &p)) <= 1);
}
static void light_or_dark_follows_the_picture(void) {
    palette_t p;
    fill(0xF2C8D8); assert(palette_extract(s_px, N * N, &p) && !p.dark && p.light > 600);
    fill(0x101828); assert(palette_extract(s_px, N * N, &p) && p.dark && p.light < 400);
}
static void the_same_picture_gives_the_same_colours(void) {
    palette_t a, b;
    for (u32 i = 0; i < N * N; i++) s_px[i] = i * 2654435761u >> 8;
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    assert(palette_extract(s_px, N * N, &a) && palette_extract(s_px, N * N, &b) && !memcmp(&a, &b, sizeof a));
    u32 sum = 0; for (u32 i = 0; i < PALETTE_K; i++) sum += a.share[i];
    assert(sum >= 990 && sum <= 1000);
}
static void tinting_keeps_the_lightness(void) {
    palette_t p; fill(0xE86A9A); palette_extract(s_px, N * N, &p);
    static const u32 IN[] = { 0x171B26, 0x12151E, 0x283044, 0xA7ADC0, 0xF4F5F8, 0xDDE2EC, 0x555B6E };
    for (u32 i = 0; i < sizeof IN / sizeof *IN; i++) {
        u32 t = palette_tint(IN[i], &p);
        assert(abs((i32)palette_lightness(t) - (i32)palette_lightness(IN[i])) <= 12);
        assert(R(t) > G(t) && R(t) >= B(t));               /* pink, whatever blue it was designed with */
    }
    assert(palette_tint(0xFFFFFF, &p) != 0xFFFFFF);        /* even white paper takes a hint of it */
}
static void text_is_always_readable(void) {
    u32 seed = 7;
    for (u32 i = 0; i < 4000; i++) {
        seed = seed * 1664525u + 1013904223u; u32 fg = seed >> 8;
        seed = seed * 1664525u + 1013904223u; u32 bg = seed >> 8;
        u32 c = palette_readable(fg, bg, 450);
        assert(palette_contrast(c, bg) >= 450);
        if (palette_contrast(fg, bg) >= 450) assert(c == fg);
    }
    static const u32 SURF[2] = { 0xFFFFFF, 0x171B26 };
    for (u32 h = 0; h < 600; h++) {                        /* any wallpaper colour at all */
        seed = seed * 1664525u + 1013904223u; fill(seed >> 8);
        palette_t p; assert(palette_extract(s_px, N * N, &p));
        for (u32 d = 0; d < 2; d++) {
            palette_accent_t a = palette_accent(&p, d, SURF[d]);
            assert(palette_contrast(a.ink, a.ac) >= 450 && palette_contrast(a.tx, SURF[d]) >= 450);
            assert(palette_contrast(a.ac, SURF[d]) >= 300);   /* the accent itself shows, as WCAG asks of controls */
        }
    }
}
static void shrinking_averages_and_never_reads_outside(void) {
    u32 w = 101, h = 67, pitch = 110;
    u32 *px = malloc((size_t)pitch * (h - 1) * 4 + w * 4), out[N * N];
    for (u32 y = 0; y < h; y++) for (u32 x = 0; x < w; x++) px[y * pitch + x] = x < w / 2 ? 0xFF204060u : 0xFFE0C0A0u;
    palette_shrink(px, w, h, pitch, out);
    assert(out[0] == 0x204060 && out[N - 1] == 0xE0C0A0 && out[N * N - 1] == 0xE0C0A0);
    free(px);
    u32 tiny[2] = { 0x102030, 0xF0E0D0 };                  /* smaller than the result */
    palette_shrink(tiny, 2, 1, 2, out);
    assert(out[0] == 0x102030 && out[N * N - 1] == 0xF0E0D0);
    u32 big = 640; px = malloc(big * big * 4);
    for (u32 i = 0; i < big * big; i++) px[i] = (i ^ i / big) & 1 ? 0xFFFFFF : 0;
    palette_shrink(px, big, big, big, out);
    assert(abs(R(out[1000]) - 127) <= 1);                  /* a fine pattern becomes its average, not a stray pixel */
    free(px);
}
int main(void) {
    oklab_there_and_back(); lightness_and_contrast(); the_accent_is_vivid_not_the_commonest_gray();
    a_few_odd_pixels_do_not_win(); a_gray_picture_is_gray(); light_or_dark_follows_the_picture();
    the_same_picture_gives_the_same_colours(); tinting_keeps_the_lightness(); text_is_always_readable();
    shrinking_averages_and_never_reads_outside();
    palette_t p; assert(!palette_extract(s_px, 0, &p));
    puts("palette: ok"); return 0;
}
