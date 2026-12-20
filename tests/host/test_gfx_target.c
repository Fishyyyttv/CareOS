/* tests/host/test_gfx_target.c -- drawing at (x, y) into a target whose origin
 * is (ox, oy) must give the same pixels as drawing on the screen, for every
 * primitive, also where the window hangs over the screen's edge.
 * Links the real gui/gfx.c and gui/image.c; what they need and this does not
 * draw is left unresolved (see the Makefile). */
#include "kernel.h"
#include "gui.h"
#include "image.h"
#undef assert
#include <assert.h>
void *malloc(size_t); void free(void *); int puts(const char *); int printf(const char *, ...);
void *memcpy(void *, const void *, size_t); void *memset(void *, int, size_t);

void *kmalloc(size_t n) { return malloc(n); }
void  kfree(void *p) { free(p); }
#undef kmemcpy
#undef kmemset
void *kmemcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *kmemset(void *d, int c, size_t n) { return memset(d, c, n); }
void  serial_write(const char *s) { (void)s; }
void  font_init(void) {}
u64   perf_now_us(void) { return 0; }
bool  gpu_active(void) { return false; }
bool  gpu_gmr_active(void) { return false; }
const struct render_backend *render_backend_pick(void) { return 0; }   /* no device: CPU copy */
void latecursor_drop(void) {}
bool g_inspect_on = false;
static theme_t s_theme;
theme_t *g_theme = &s_theme;

#define SW 320
#define SH 200
static u32 fb[SW * SH], img[24 * 18];
static u8  mask[16 * 16];

static void scene(i32 x, i32 y, i32 w, i32 h) {
    gfx_rect(x, y, w, h, 0x203040);
    gfx_set_clip_base(x + 1, y + 1, w - 2, h - 2);
    gfx_rect_blend(x - 5, y + 4, 60, 20, 0xFF8800, 90);
    gfx_hline(x - 3, y + 30, w + 9, 0x00FF00);
    gfx_vline(x + 7, y - 4, h + 9, 0x0000FF);
    gfx_setpixel(x + 2, y + 2, 0xFFFFFF);
    gfx_line(x + 3, y + 3, x + w + 10, y + h + 4, 0xABCDEF);
    gfx_triangle_fill(x + 40, y + 40, x + 80, y + 55, x + 50, y + 85, 0x99AA11);
    gfx_rect_rounded(x + 60, y + 8, 40, 30, 9, 0x556677);
    gfx_rect_rounded_blend(x + 70, y + 12, 50, 36, 8, 0xFFFFFF, 60);
    gfx_rect_rounded_outline(x + 20, y + 50, 44, 30, 8, 0xEE1122);
    gfx_gradient_rect(x + 100, y + 60, 30, 20, 0x111111, 0xEEEEEE);
    gfx_shadow_soft_ex(x + 90, y + 50, 30, 20, 6, 12, 120, 4);
    gfx_blend_mask(x + 5, y + 60, mask, 16, 16, 0x12FF90);
    gfx_blend_argb(x + 30, y + 20, img, 24, 18);
    gfx_blend_image(x + 110, y + 70, img, 24, 18, 130);
    gfx_blit_argb(x - 8, y + 70, img, 24, 18, x, y, w, h);
    gfx_blit_argb_rounded(x + 120, y + 5, img, 24, 18, 5);
    gfx_blit_argb_scaled(x + 60, y + 70, img, 24, 18, 98304, 200);
    gfx_buffer_t sb = { img, 24, 18, 24 * 4, 0, 0 };
    gfx_blit(&sb, x + 4, y + 34);
    gfx_set_clip(x + 10, y + 10, 70, 60);
    gfx_blur_region(x + 5, y + 5, 60, 50, 3);
    gfx_setpixel(x + 12, y + 12, gfx_getpixel(x + 30, y + 30) ^ 0xFFFFFF);
    gfx_clear_clip();
    gfx_clear_clip_base();
}

int main(void) {
    for (u32 i = 0; i < 24 * 18; i++) img[i] = (i * 2654435761u) | 0x40000000u;
    for (u32 i = 0; i < 256; i++) mask[i] = (u8)(i * 7);
    gfx_init(fb, SW, SH, SW * 4);
    const i32 W = 150, H = 96;
    static u32 want[150 * 96], got[150 * 96], px[160 * 96];
    gfx_clear(0);
    scene(40, 50, W, H);
    gfx_snapshot_rect(40, 50, W, H, want);

    static const i32 at[][2] = { { 40, 50 }, { 0, 0 }, { -70, -30 }, { SW - 20, SH - 11 }, { 5000, -4000 } };
    for (u32 k = 0; k < sizeof at / sizeof at[0]; k++) {
        static u32 before[SW * SH];
        memcpy(before, g_screen_buf.pixels, sizeof before);
        for (u32 i = 0; i < 160 * 96; i++) px[i] = 0xDEADBEEFu;
        gfx_buffer_t t = { px, (u32)W, (u32)H, 160 * 4, at[k][0], at[k][1] };   /* stride wider than w */
        gfx_ctx_t saved;
        gfx_target_begin(&t, &saved);
        scene(at[k][0], at[k][1], W, H);
        gfx_snapshot_rect(at[k][0], at[k][1], W, H, got);
        gfx_target_end(&saved);
        for (i32 i = 0; i < W * H; i++)
            if (got[i] != want[i]) { printf("origin %d,%d: pixel %d,%d is %06x, not %06x\n", at[k][0], at[k][1], i % W, i / W, got[i], want[i]); return 1; }
        for (i32 y = 0; y < H; y++) for (i32 x = W; x < 160; x++) assert(px[y * 160 + x] == 0xDEADBEEFu);
        assert(!__builtin_memcmp(before, g_screen_buf.pixels, sizeof before));      /* the screen was left alone */
    }

    /* A partial frame's box limits the screen, not a surface drawn meanwhile,
     * and is back in force afterwards. */
    gfx_frame_clip_set(10, 10, 5, 5);
    gfx_buffer_t t = { px, (u32)W, (u32)H, 160 * 4, 40, 50 };
    gfx_ctx_t saved;
    gfx_target_begin(&t, &saved);
    assert(!gfx_frame_partial());
    scene(40, 50, W, H);
    gfx_snapshot_rect(40, 50, W, H, got);
    gfx_target_end(&saved);
    assert(!__builtin_memcmp(got, want, sizeof got));
    assert(gfx_frame_partial());
    gfx_rect(0, 0, SW, SH, 0x777777);
    assert(gfx_getpixel(12, 12) == 0x777777 && gfx_getpixel(9, 12) != 0x777777);
    gfx_frame_clip_clear();

    /* Surface to screen: rounded, clipped, from a wider stride. */
    gfx_clear(0x010203);
    gfx_target_begin(&t, &saved); scene(40, 50, W, H); gfx_target_end(&saved);
    gfx_blit_surface(40, 50, px, W, H, 160, 8);
    assert(gfx_getpixel(40, 50) == 0x010203 && gfx_getpixel(40 + W - 1, 50 + H - 1) == 0x010203);
    for (i32 x = 8; x < W - 8; x++) assert(gfx_getpixel(40 + x, 50 + 3) == want[3 * W + x]);
    gfx_blit_surface(-100, 150, px, W, H, 160, 8);
    puts("gfx_target: ok");
    return 0;
}
