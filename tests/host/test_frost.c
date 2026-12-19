/* tests/host/test_frost.c -- the glass look's pixel rules against plain C. */
#include "frost.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static u32 rnd(void) { return (u32)rand() << 16 ^ (u32)rand(); }
static u32 d255(u32 v) { return (v + 127) / 255; }
static int near1(u32 a, u32 b, int tol) {
    for (int s = 0; s < 24; s += 8) if (abs((int)(a >> s & 255) - (int)(b >> s & 255)) > tol) return 0;
    return 1;
}
static u32 mix(u32 top, u32 bot, u32 a) {
    u32 o = 0;
    for (int s = 0; s < 24; s += 8) o |= d255((top >> s & 255) * a + (bot >> s & 255) * (255 - a)) << s;
    return o;
}

int main(void) {
    static const u32 key[4] = { 0x171B26, 0x10141D, 0xFFFFFF, 0x171B26 };
    srand(4);
    for (int t = 0; t < 400; t++) {
        u32 n = (u32)rand() % 70, px[80], under[80], was[80]; u8 al = (u8)rand(), sh[80];
        for (u32 i = 0; i < 80; i++) {
            px[i] = was[i] = rand() % 2 ? (key[rand() % 4] | (rand() % 2 ? 0xFF000000u : 0)) : rnd();
            under[i] = rnd(); sh[i] = rand() % 4 ? (u8)rand() : 0;
        }
        frost_key(px, n, key, al);
        for (u32 i = 0; i < 80; i++) {
            u32 c = was[i] & 0xFFFFFF; int k = c == key[0] || c == key[1] || c == key[2];
            if (i >= n) assert(px[i] == was[i]);                       /* never past the end */
            else if (!k) assert(px[i] == (c | 0xFF000000u));           /* content stays solid */
            else { assert(px[i] >> 24 == al); assert(near1(px[i], mix(c, 0, al), 1)); }
        }
        u32 g[80]; memcpy(g, px, sizeof g);
        frost_under(g, under, n);
        for (u32 i = 0; i < n; i++) {
            u32 c = was[i] & 0xFFFFFF;
            if (px[i] >> 24 == 255) assert((g[i] & 0xFFFFFF) == (px[i] & 0xFFFFFF));
            else assert(near1(g[i], mix(c, under[i], al), 2));         /* tint over the wallpaper */
        }
        frost_fill(g, under, n, 0x1C2130, al);
        for (u32 i = 0; i < n; i++) assert(near1(g[i], mix(0x1C2130, under[i], al), 1));
        for (u32 i = n; i < 80; i++) assert(g[i] == px[i]);
        memcpy(g, was, sizeof g);
        frost_darken(g, sh, n);
        for (u32 i = 0; i < 80; i++)
            if (i >= n || !sh[i]) assert((g[i] & 0xFFFFFF) == (was[i] & 0xFFFFFF));
            else assert(near1(g[i], mix(0, was[i], sh[i]), 1));
    }
    /* White text on glass over white must not wrap round to black. */
    u32 w[4] = { 0xFFFFFF, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF }, b[4] = { ~0u, ~0u, ~0u, ~0u };
    for (int a = 0; a < 256; a++) { u32 p[4]; memcpy(p, w, 16); frost_key(p, 4, key, (u8)a); frost_under(p, b, 4); for (int i = 0; i < 4; i++) assert(near1(p[i], 0xFFFFFF, 1)); }

    /* Blur: flat stays flat, an edge becomes a smooth ramp, odd sizes work. */
    static const i32 size[][2] = { { 320, 200 }, { 333, 187 }, { 5, 3 }, { 1, 1 } };
    for (u32 s = 0; s < 4; s++) {
        i32 W = size[s][0], H = size[s][1]; u32 *a = malloc((size_t)W * H * 4 + 16), *o = malloc((size_t)W * H * 4 + 16);
        for (i32 i = 0; i < W * H; i++) a[i] = 0x336699;
        o[W * H] = 0x5A5A5A5A;
        assert(frost_blur(o, a, W, H, 0, 255, 1000));
        for (i32 i = 0; i < W * H; i++) assert(near1(o[i], 0x336699, 1));
        assert(o[W * H] == 0x5A5A5A5A);
        if (W > 100) {
            for (i32 i = 0; i < W * H; i++) a[i] = i % W < W / 2 ? 0 : 0xFFFFFF;
            assert(frost_blur(o, a, W, H, 0, 255, 1000));
            for (i32 y = 0; y < H; y++) for (i32 x = 1; x < W; x++) {
                i32 d = (i32)(o[y * W + x] & 255) - (i32)(o[y * W + x - 1] & 255);
                assert(d >= 0 && d < 12);
            }
            assert((o[W * 9] & 255) < 10 && (o[W * 9 + W - 1] & 255) > 245);
        }
        /* Brightness limits: colours keep their hue, nothing passes the limits. */
        for (i32 i = 0; i < W * H; i++) a[i] = i % W < W / 2 ? 0xFFFFFF : 0x40E0A0;
        assert(frost_blur(o, a, W, H, 0, 120, 1000));
        for (i32 i = 0; i < W * H; i++) { assert(frost_luma(o[i]) <= 122); assert(frost_luma(o[i]) >= 110); }
        for (i32 i = 0; i < W * H; i++) a[i] = i % W < W / 2 ? 0 : 0x601020;
        assert(frost_blur(o, a, W, H, 160, 255, 1000));
        for (i32 i = 0; i < W * H; i++) { assert(frost_luma(o[i]) >= 157); assert(frost_luma(o[i]) <= 170); }
        for (i32 i = 0; i < W * H; i++) a[i] = 0x336699;                /* within the limits: as it was */
        assert(frost_blur(o, a, W, H, 40, 160, 1000));
        for (i32 i = 0; i < W * H; i++) assert(near1(o[i], 0x336699, 1));
        free(a); free(o);
    }
    /* blur.strength: 0 leaves the picture sharp, and every step up softens an edge more. */
    {
        enum { W = 240, H = 130 };
        u32 *a = malloc(W * H * 4), *o = malloc(W * H * 4); i32 last = 256;
        for (i32 i = 0; i < W * H; i++) a[i] = i % W < W / 2 ? 0x404040 : 0x909090;
        assert(frost_blur(o, a, W, H, 0, 255, 0));
        for (i32 i = 0; i < W * H; i++) assert(near1(o[i], a[i], 1));
        for (u32 k = 250; k <= 1000; k += 250) {
            assert(frost_blur(o, a, W, H, 0, 255, k));
            i32 jump = frost_luma(o[W * 60 + W / 2 + 4]) - frost_luma(o[W * 60 + W / 2 - 5]);
            assert(jump < last); last = jump;
        }
        free(a); free(o);
    }
    /* Mix: 0 is what lies below, 255 the picture, and in between a straight blend, whatever the length. */
    for (u32 n = 0; n < 20; n++)
        for (int al = 0; al < 256; al += 5) {
            u32 p[20], b[20], o[20];
            for (u32 i = 0; i < 20; i++) { p[i] = o[i] = (u32)rand() * 37u; b[i] = (u32)rand() * 41u; }
            frost_mix(p, b, n, (u8)al);
            for (u32 i = 0; i < 20; i++)
                for (int s = 0; s < 24; s += 8) {
                    i32 x = (i32)(o[i] >> s & 255), y = (i32)(b[i] >> s & 255), got = (i32)(p[i] >> s & 255);
                    i32 want = i < n ? (x * al + y * (255 - al) + 127) / 255 : x;
                    assert(got - want <= 1 && want - got <= 1);
                    if (i < n && (al == 0 || al == 255)) assert(got == want);
                }
        }
    puts("frost OK");
    return 0;
}
