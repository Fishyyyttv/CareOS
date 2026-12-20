#include "pure.h"
#include "care_wallpaper.h"
#include <assert.h>

static u32 *buf;

static int ch(u32 px, int shift) { return (int)((px >> shift) & 0xFF); }

static void near_rgb(u32 px, int r, int g, int b, int tol) {
    int dr = ch(px, 16) - r, dg = ch(px, 8) - g, db = ch(px, 0) - b;
    if (dr < -tol || dr > tol || dg < -tol || dg > tol || db < -tol || db > tol) {
        fprintf(stderr, "got %06x want %02x%02x%02x\n", px, r, g, b);
        assert(0);
    }
}

static void dump(const char *path, u32 w, u32 h) {
    const char *dir = getenv("CARE_WALLPAPER_PPM");
    if (!dir) return;
    char name[512];
    snprintf(name, sizeof(name), "%s/%s", dir, path);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (u32 i = 0; i < w * h; i++) {
        unsigned char c[3] = { (unsigned char)ch(buf[i], 16), (unsigned char)ch(buf[i], 8), (unsigned char)ch(buf[i], 0) };
        fwrite(c, 1, 3, f);
    }
    fclose(f);
}

int main(void) {
    u32 w = 1440, h = 900;
    const u32 coral = 0xFF8562, indigo = 0x8B9BFF;
    buf = malloc((size_t)w * h * 4);

    /* Dusk, Arc. Top-left is beyond the disc, the ring and the glow: pure ground. */
    care_wallpaper_render(buf, w, h, w, true, coral, CARE_WALL_ARC);
    near_rgb(buf[0], 0x0F, 0x13, 0x1D, 1);
    /* Inside the disc (centre 160,900, radius 520), far from the ring: --wb. */
    near_rgb(buf[700 * w + 100], 0x14, 0x1A, 0x28, 1);
    /* Inside the ring band only (centre 1170,800; 520..650), clear of the disc
     * and the glow: ground + white 3.5 %. */
    near_rgb(buf[390 * w + 760], 0x17, 0x1B, 0x25, 2);
    /* Glow core (centre 1300,20): ground + 10 % of the accent. */
    near_rgb(buf[20 * w + 1300], 0x43, 0x2C, 0x2C, 3);
    dump("next-dusk-arc.ppm", w, h);

    /* The glow takes the Flow accent and nothing else moves. */
    u32 ground_before = buf[0], disc_before = buf[700 * w + 100];
    care_wallpaper_render(buf, w, h, w, true, indigo, CARE_WALL_ARC);
    assert(buf[0] == ground_before && buf[700 * w + 100] == disc_before);
    near_rgb(buf[20 * w + 1300], 0x2A, 0x30, 0x4E, 3);

    /* Daylight, Arc: ground DDE2EC, disc D2D9E7. */
    care_wallpaper_render(buf, w, h, w, false, 0xC8461F, CARE_WALL_ARC);
    near_rgb(buf[0], 0xDD, 0xE2, 0xEC, 1);
    near_rgb(buf[700 * w + 100], 0xD2, 0xD9, 0xE7, 1);
    dump("next-daylight-arc.ppm", w, h);

    /* Dunes: shapes rise from the bottom edge; the top stays ground. Plain: ground + glow only. */
    care_wallpaper_render(buf, w, h, w, true, coral, CARE_WALL_DUNES);
    near_rgb(buf[100 * w + 100], 0x0F, 0x13, 0x1D, 1);
    near_rgb(buf[800 * w + 300], 0x14, 0x1A, 0x28, 1);
    dump("next-dusk-dunes.ppm", w, h);
    care_wallpaper_render(buf, w, h, w, true, coral, CARE_WALL_PLAIN);
    near_rgb(buf[700 * w + 100], 0x0F, 0x13, 0x1D, 1);
    near_rgb(buf[390 * w + 760], 0x0F, 0x13, 0x1D, 1);

    /* Colours: each is clearly its own, Daylight brighter than Dusk, the same for
     * every accent, with the shapes visible on the ground. */
    {
        static const struct { const char *name; int hi, lo; } HUE[] = {      /* strongest and weakest channel: 16 red, 8 green, 0 blue */
            { "Red", 16, 8 }, { "Orange", 16, 0 }, { "Yellow", 16, 0 }, { "Lime", 8, 0 }, { "Green", 8, 16 }, { "Teal", 8, 16 },
            { "Cyan", 0, 16 }, { "Blue", 0, 16 }, { "Indigo", 0, 8 }, { "Purple", 0, 8 }, { "Magenta", 16, 8 }, { "Pink", 16, 8 },
        };
        u32 seen[2][16];
        assert(CARE_WALL_LIVE - CARE_WALL_COLORS == 12 && CARE_WALL_COUNT - CARE_WALL_LIVE == 3);
        for (u32 k = 0; k < 12; k++) {
            u32 st = CARE_WALL_COLORS + k;
            assert(!strcmp(care_wallpaper_name(st), HUE[k].name));
            for (int dark = 0; dark < 2; dark++) {
                care_wallpaper_render(buf, w, h, w, dark, coral, st);
                u32 g = buf[0], disc = buf[700 * w + 100], glow = buf[20 * w + 1300];
                assert(ch(g, HUE[k].hi) - ch(g, HUE[k].lo) > 60);
                for (int c = 0; c <= 16; c += 8) assert(ch(g, HUE[k].hi) >= ch(g, c) && ch(g, HUE[k].lo) <= ch(g, c));
                assert(g != disc && glow != g);
                for (u32 j = 0; j < k; j++) {
                    int d = 0;
                    for (int c = 0; c <= 16; c += 8) d += abs(ch(g, c) - ch(seen[dark][j], c));
                    assert(d > 40);
                }
                seen[dark][k] = g;
                care_wallpaper_render(buf, w, h, w, dark, indigo, st);
                assert(buf[0] == g && buf[700 * w + 100] == disc && buf[20 * w + 1300] == glow);
            }
            assert(ch(seen[0][k], 16) + ch(seen[0][k], 8) + ch(seen[0][k], 0) > ch(seen[1][k], 16) + ch(seen[1][k], 8) + ch(seen[1][k], 0) + 60);
        }
        assert(!strcmp(care_wallpaper_name(CARE_WALL_ARC), "Arc") && !strcmp(care_wallpaper_name(CARE_WALL_COUNT), "Arc"));
        /* The ones that move: named, drawn from the accent, with a still picture here. */
        static const char *const LIVE[] = { "Drift", "Mist", "Fireflies" };
        for (u32 k = 0; k < 3; k++) {
            u32 st = CARE_WALL_LIVE + k, differ = 0;
            assert(!strcmp(care_wallpaper_name(st), LIVE[k]) && !care_wallpaper_color(st) && care_wallpaper_style(WALLPAPER_CARE + st) == st);
            care_wallpaper_render(buf, w, h, w, true, coral, st); u32 was = buf[850 * w + 700];
            for (u32 i = 1; i < h; i++) differ += buf[i * w + 700] != buf[700];
            assert(differ > h / 4);
            care_wallpaper_render(buf, w, h, w, false, coral, st); assert(buf[850 * w + 700] != was);
        }
        /* What was saved: the old photos and anything unknown are Arc now. */
        assert(care_wallpaper_style(0) == CARE_WALL_ARC && care_wallpaper_style(5) == CARE_WALL_ARC);
        assert(care_wallpaper_style(WALLPAPER_CARE + 1) == CARE_WALL_DUNES && care_wallpaper_style(WALLPAPER_CARE + CARE_WALL_COUNT) == CARE_WALL_ARC);
        assert(care_wallpaper_style(WALLPAPER_CARE + CARE_WALL_COLORS) == CARE_WALL_COLORS);
    }

    /* Odd sizes and a stride wider than the width must not write past rows. */
    u32 sw = 1366, sh = 768, stride = 1400;
    u32 *big = malloc((size_t)stride * sh * 4);
    for (u32 s = 0; s < CARE_WALL_COUNT; s++) {
        for (u32 i = 0; i < stride * sh; i++) big[i] = 0xDEADBEEF;
        care_wallpaper_render(big, sw, sh, stride, true, coral, s);
        for (u32 y = 0; y < sh; y++)
            for (u32 x = sw; x < stride; x++) assert(big[y * stride + x] == 0xDEADBEEF);
    }
    /* A thumbnail-sized render (the Settings swatch) is fine too. */
    care_wallpaper_render(big, 132, 64, stride, false, coral, CARE_WALL_ARC);
    free(big);
    free(buf);
    puts("care_wallpaper OK");
    return 0;
}
