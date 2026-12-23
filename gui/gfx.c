/* =============================================================================
 * CareOS gui/gfx.c  --  buffered framebuffer renderer
 * Draw into a 32-bpp backbuffer, then copy once per frame to the real FB.
 * ============================================================================= */
#include "theme.h"
#include "scale.h"
#include "par.h"
#include "kernel.h"
#include "gui.h"
#include "textglue.h"
#include "latecursor.h"
#include "aa.h"
#include "inspect.h"
#include "nightlight.h"
#include "hue.h"
#include "font.h"
#include "blit.h"
#include "shadow.h"
#include "frost.h"
#include "perf.h"
#include "render_backend.h"
#include "vtext.h"
#define GFX_TRANSPARENT 0xFFFFFFFF  /* internal skip-pixel sentinel */

u32  SCREEN_W     = 1920;
u32  SCREEN_H     = 1080;
u32  SCREEN_PITCH = 1920*4;
u32 *FRAMEBUFFER  = (u32*)0;
u32  GFX_FONT_SCALE = 1;
u32  GFX_FONT_W = 8;
u32  GFX_FONT_H = 13;
static u32 FB_BPP        = 32;
static u32 *BACKBUFFER   = (u32*)0;
static bool gfx_direct_mode = false;

/* Present through the VMSVGA device when it is up. On by default (Phase 0 bench
 * said GO); build with GPU_PRESENT=0 for the CPU baseline, or boot with "nogpu"
 * to skip the driver entirely. Flip-time stats feed the bench. */
#ifndef GPU_PRESENT_DEFAULT
#define GPU_PRESENT_DEFAULT 1
#endif
#if GPU_PRESENT_DEFAULT
bool gfx_gpu_present = true;
#else
bool gfx_gpu_present = false;
#endif

/* With VMSVGA up, the backbuffer can be registered as a guest memory region so
 * the host pulls dirty rects from it (BLIT_GMRFB_TO_SCREEN) instead of the CPU
 * copying them into VRAM. Off by default since the whole framebuffer is
 * write-combined: the copy takes about 1 ms at 1080p, waiting for the host to
 * finish reading takes about 3. Build with GMR_PRESENT=1 to compare; it falls
 * back to the CPU copy when the device lacks GMR2 or a blit fails. */
#ifndef GMR_PRESENT_DEFAULT
#define GMR_PRESENT_DEFAULT 0
#endif
bool gfx_gmr_present = GMR_PRESENT_DEFAULT;
/* The present backend bound to the back buffer (render_backend.h), or NULL: then
 * the CPU copies damaged rects into the framebuffer. */
static bool be_tried = false, be_paused = false, be_full = false;
static const render_backend_t *be = NULL;

u32  gfx_flip_count = 0;
u64  gfx_flip_us_total = 0;
u32  gfx_flip_us_worst = 0;
u32  gfx_last_present_px = 0;
u64  gfx_present_px_total = 0;

/* -- B-01: Per-channel bit shifts for the hardware pixel format ----------- */
static u8 FB_R_SHIFT = 16;
static u8 FB_G_SHIFT =  8;
static u8 FB_B_SHIFT =  0;

static i32  clip_x = 0, clip_y = 0, clip_w = 0, clip_h = 0;
static bool clip_active = false;
static bool clip_base_active = false;
static i32  cb_x, cb_y, cb_w, cb_h;
static bool fc_on = false;                       /* v0.10 frame clip, see gfx_frame_clip_set */
static i32  fc_x, fc_y, fc_w, fc_h;
#define FC_MAX 4
static struct { i32 x, y, w, h; } fc_list[FC_MAX];   /* every box composed this frame */
static u32  fc_n = 0;

/* -- Drawing enlarged -----------------------------------------------------------
 * A window whose content is shown at another size (gui/cscale.h) is not stretched:
 * the app lays out as always, and between gfx_zoom_begin and gfx_zoom_end every
 * position it draws at is turned into the pixels it covers. Shapes get their real
 * size, text comes from the outlines (gui/vfont.h), so all of it is as sharp as at
 * 1:1. The target and the clip are always in real pixels; ZOOMED runs the body of a
 * function again, one to one, once its arguments are real. */
static struct { u32 s; i32 ox, oy; } s_zoom;             /* s Q16, 0: off; ox, oy stay where they are */
#define ZOOMED(call) do { u32 zs_ = s_zoom.s; s_zoom.s = 0; call; s_zoom.s = zs_; } while (0)
static inline i32 zx(i32 v) { return s_zoom.ox + (i32)(((i64)(v - s_zoom.ox) * s_zoom.s + 32768) >> 16); }
static inline i32 zy(i32 v) { return s_zoom.oy + (i32)(((i64)(v - s_zoom.oy) * s_zoom.s + 32768) >> 16); }
static inline i32 zlen(i32 n) { i32 v = (i32)(((i64)n * s_zoom.s + 32768) >> 16); return n > 0 && v < 1 ? 1 : v; }
/* Neighbours stay neighbours; hairlines are all equally thick. */
static void zbox(i32 *x, i32 *y, i32 *w, i32 *h) {
    i32 a = zx(*x), b = zy(*y);
    bool dot = *w <= 2 && *h <= 2;
    *w = *w > 2 || (dot && *w > 0) ? zx(*x + *w) - a : *w > 0 ? zlen(*w) : 0;
    *h = *h > 2 || (dot && *h > 0) ? zy(*y + *h) - b : *h > 0 ? zlen(*h) : 0;
    *x = a; *y = b;
}
/* The same without the hairlines: see-through rows must neither overlap nor leave gaps. */
static void zbox_flush(i32 *x, i32 *y, i32 *w, i32 *h) {
    i32 a = zx(*x), b = zy(*y);
    *w = *w > 0 ? zx(*x + *w) - a : 0; *h = *h > 0 ? zy(*y + *h) - b : 0;
    *x = a; *y = b;
}
void gfx_zoom_begin(i32 ox, i32 oy, u32 s) { s_zoom.ox = ox; s_zoom.oy = oy; s_zoom.s = s == 65536u ? 0 : s; }
void gfx_zoom_end(void) { s_zoom.s = 0; }
u32  gfx_zoom_pause(void) { u32 s = s_zoom.s; s_zoom.s = 0; return s; }
void gfx_zoom_resume(u32 s) { s_zoom.s = s; }
u32  gfx_zoom(void) { return s_zoom.s ? s_zoom.s : 65536u; }
i32  gfx_zoom_x64(i32 x) { return s_zoom.s ? s_zoom.ox * 64 + (i32)((i64)(x - s_zoom.ox) * 64 * s_zoom.s >> 16) : x * 64; }
void gfx_zoom_box(i32 *x, i32 *y, i32 *w, i32 *h) { if (s_zoom.s) zbox(x, y, w, h); }

/* Clamp [x0,x1) x [y0,y1) to the active clip. False when nothing is left. */
static bool clip_box(i32 *x0, i32 *y0, i32 *x1, i32 *y1) {
    if (clip_active) {
        if (*x0 < clip_x) *x0 = clip_x;
        if (*y0 < clip_y) *y0 = clip_y;
        if (*x1 > clip_x + clip_w) *x1 = clip_x + clip_w;
        if (*y1 > clip_y + clip_h) *y1 = clip_y + clip_h;
    }
    return *x0 < *x1 && *y0 < *y1;
}

/* The target's rectangle cut to [x0,x1) x [y0,y1) and the clip: false if empty. */
static bool target_cut(i32 *x0, i32 *y0, i32 *x1, i32 *y1) {
    if (*x0 < gfx_tx0()) *x0 = gfx_tx0();
    if (*y0 < gfx_ty0()) *y0 = gfx_ty0();
    if (*x1 > gfx_tx1()) *x1 = gfx_tx1();
    if (*y1 > gfx_ty1()) *y1 = gfx_ty1();
    return clip_box(x0, y0, x1, y1);
}

void gfx_set_pixel_format(u8 r_shift, u8 g_shift, u8 b_shift) {
    FB_R_SHIFT = r_shift;
    FB_G_SHIFT = g_shift;
    FB_B_SHIFT = b_shift;
}

static inline u32 gfx_pack_color(u32 color) {
    u8 r = (u8)((color >> 16) & 0xFF);
    u8 g = (u8)((color >>  8) & 0xFF);
    u8 b = (u8)( color        & 0xFF);
    return ((u32)r << FB_R_SHIFT) | ((u32)g << FB_G_SHIFT) | ((u32)b << FB_B_SHIFT);
}

static inline void fb_write_pixel(u32 x, u32 y, u32 color) {
    if (!FRAMEBUFFER) return;
    if (x >= SCREEN_W || y >= SCREEN_H) return;
    u32 packed = gfx_pack_color(color);
    u8 *base = (u8*)FRAMEBUFFER + y * SCREEN_PITCH + x * (FB_BPP / 8);
    base[0] = (u8)( packed        & 0xFF);
    base[1] = (u8)((packed >>  8) & 0xFF);
    base[2] = (u8)((packed >> 16) & 0xFF);
    if (FB_BPP == 32) base[3] = 0xFF;
}

/* -- Dirty-rectangle tracker ---------------------------------------------- */
#define MAX_DIRTY 32
typedef struct { i32 x, y, w, h; } dirty_rect_t;
static dirty_rect_t dirty_rects[MAX_DIRTY];
static u32          dirty_count = 0;
static bool         dirty_full  = false;

static void dirty_reset(void) { dirty_count = 0; dirty_full = false; }

void gfx_dirty(i32 x, i32 y, i32 w, i32 h) {
    if (dirty_full || g_target != &g_screen_buf) return;      /* only the screen is presented */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w <= 0 || h <= 0) return;
    if ((u32)(x + w) > SCREEN_W) w = (i32)SCREEN_W - x;
    if ((u32)(y + h) > SCREEN_H) h = (i32)SCREEN_H - y;
    for (u32 i = 0; i < dirty_count; i++) {
        dirty_rect_t *d = &dirty_rects[i];
        if (x >= d->x && y >= d->y && x+w <= d->x+d->w && y+h <= d->y+d->h) return;
    }
    if (dirty_count >= MAX_DIRTY) { dirty_full = true; return; }
    dirty_rects[dirty_count++] = (dirty_rect_t){x, y, w, h};
}

/* Bind lazily: the first flips run before the drivers start, and gfx_init() resets this. */
static void be_try_bind(void) {
    if (be_tried) return;
    const render_backend_t *want = render_backend_pick();
    if (!want) return;                       /* maybe later: a device not up yet */
    be_tried = true;
    if (!BACKBUFFER || gfx_direct_mode || FB_BPP != 32 ||
        FB_R_SHIFT != 16 || FB_G_SHIFT != 8 || FB_B_SHIFT != 0) {
        serial_write("[gfx] present backend: unsupported framebuffer layout\n");
        return;
    }
    if (want->bind(BACKBUFFER, SCREEN_W, SCREEN_H)) { be = want; be_full = true; }
    serial_write("[gfx] present: "); serial_write(be ? be->name : "cpu copy"); serial_write("\n");
}

/* Is the backend presenting this frame? */
static bool be_use(void) { return be && !be_paused && be->usable(); }

const char *gfx_present_path(void) {
    if (be_use()) return be->name;
    return (gfx_gpu_present && gpu_active()) ? "gpu" : "cpu";
}
bool gfx_backend_on(void) { return be_use(); }
/* Present with the CPU copy for a while (the benchmark compares both); the
 * backend takes the whole screen again when it comes back. */
void gfx_backend_pause(bool paused) {
    if (be_paused && !paused) be_full = true;
    be_paused = paused;
}

/* Present one rect: the backend takes it when bound, otherwise (or if it
 * refused the rect) the CPU copies it into the framebuffer. */
typedef struct { u8 *fb; i32 x, w; } show_t;
static void show_rows(void *p, i32 y0, i32 y1) {
    const show_t *s = p;
    blit_copy_rows(s->fb, SCREEN_PITCH, FB_BPP, BACKBUFFER, SCREEN_W, s->x, y0, s->w, y1 - y0, FB_R_SHIFT, FB_G_SHIFT, FB_B_SHIFT);
}
static void present_rect(u8 *fb, i32 x, i32 y, i32 w, i32 h, bool gpu, bool use_be) {
    if (use_be && be->present(x, y, w, h)) return;
    show_t s = { fb, x, w };
    par_rows(y, y + h, w, show_rows, &s);
    if (gpu) gpu_update_rect(x, y, w, h);
}

/* One doorbell per frame, not per rect. A backend makes the host read the back
 * buffer itself, so it waits until the host has: otherwise the next frame is
 * already being painted over what the host is still copying, and half-drawn
 * frames reach the screen (seen as flicker on screens that repaint every frame). */
static bool flip_defer = false;
static void present_end(bool gpu, bool use_be) {
    if (use_be) { if (flip_defer && be->kick) be->kick(); else be->end_frame(); }
    else if (gpu) gpu_flush();
}

/* Wait for a frame sent with gfx_flip_deferred(): call before painting the screen buffer. */
u32 gfx_settle_count = 0, gfx_settle_us_total = 0, gfx_settle_us_worst = 0;   /* waits that happened */
void gfx_present_settle(void) {
    if (!be || !be->settle) return;
    u64 t0 = perf_now_us();
    be->settle();
    u32 us = (u32)(perf_now_us() - t0);
    if (us < 2) return;                      /* nothing was in flight */
    gfx_settle_count++; gfx_settle_us_total += us;
    if (us > gfx_settle_us_worst) gfx_settle_us_worst = us;
}

/* The desktop loop's flip: it settles before its next frame (and the late cursor
 * before it draws), so the host's copy overlaps the time between frames. */
void gfx_flip_deferred(void) {
    flip_defer = true;
    gfx_flip();
    flip_defer = false;
}

/* Present the backbuffer. Rows go through blit_copy_rows, which honours the
 * framebuffer's real pitch (padded modes used to skew), 24 bpp, and non-RGB
 * channel order; the native 32 bpp RGB case is still one memcpy per row.
 * (The old __SSE2__ path was dead under -mno-sse2 and dropped up to three
 * pixels at the right edge of every dirty rect.) */
/* Show two boxes of the back buffer at once, outside a frame (the compositor
 * task). Never while gfx_flip may be running. */
void gfx_present_now(rect_t a, rect_t b) {
    if (!FRAMEBUFFER || !BACKBUFFER || gfx_direct_mode) return;
    gfx_present_settle();
    bool gpu = gfx_gpu_present && gpu_active(), use_be = be_use();
    rect_t q[2] = { a, b };
    for (int i = 0; i < 2; i++) {
        i32 x0 = q[i].x < 0 ? 0 : q[i].x, y0 = q[i].y < 0 ? 0 : q[i].y;
        i32 x1 = q[i].x + q[i].w > (i32)SCREEN_W ? (i32)SCREEN_W : q[i].x + q[i].w;
        i32 y1 = q[i].y + q[i].h > (i32)SCREEN_H ? (i32)SCREEN_H : q[i].y + q[i].h;
        if (x0 < x1 && y0 < y1) present_rect((u8 *)FRAMEBUFFER, x0, y0, x1 - x0, y1 - y0, gpu, use_be);
    }
    present_end(gpu, use_be);
}

void gfx_flip(void) {
    if (!flip_defer) gfx_present_settle();  /* a frame still in flight is finished first */
    latecursor_drop();                       /* what it knows is the frame before this one */
    if (!FRAMEBUFFER || !BACKBUFFER || gfx_direct_mode) {
        /* Direct mode draws straight into VRAM: VMSVGA still needs a full update. */
        if (FRAMEBUFFER && gfx_direct_mode && gfx_gpu_present && gpu_active()) {
            gpu_update_rect(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); gpu_flush();
        }
        dirty_reset(); return;
    }
    u8 *fb = (u8 *)FRAMEBUFFER;
    be_try_bind();
#ifdef GMR_DIAG
    if (be) {                           /* known gradient: x -> red, y -> green */
        for (u32 y = 0; y < SCREEN_H; y++)
            for (u32 x = 0; x < SCREEN_W; x++)
                BACKBUFFER[y * SCREEN_W + x] = ((x * 255u / SCREEN_W) << 16) | ((y * 255u / SCREEN_H) << 8) | 0x40u;
        dirty_full = true;
    }
#endif
    u64 t0 = perf_now_us();
    bool gpu = gfx_gpu_present && gpu_active();
    bool use_be = be_use();
    u32 px = 0;
    if (use_be && be_full) { dirty_full = true; fc_n = 0; be_full = false; }   /* just bound: all of it */
    if (fc_n) {                             /* partial frame: exactly the recomposed boxes */
        for (u32 i = 0; i < fc_n; i++) {
            present_rect(fb, fc_list[i].x, fc_list[i].y, fc_list[i].w, fc_list[i].h, gpu, use_be);
            px += (u32)(fc_list[i].w * fc_list[i].h);
        }
    } else if (dirty_full || dirty_count == 0) {
        present_rect(fb, 0, 0, (i32)SCREEN_W, (i32)SCREEN_H, gpu, use_be);
        px = SCREEN_W * SCREEN_H;
    } else {
        for (u32 i = 0; i < dirty_count; i++) {
            dirty_rect_t *d = &dirty_rects[i];
            present_rect(fb, d->x, d->y, d->w, d->h, gpu, use_be);
            px += (u32)(d->w * d->h);
        }
    }
    gfx_last_present_px = px; gfx_present_px_total += px;
    present_end(gpu, use_be);
    u32 us = (u32)(perf_now_us() - t0);
    gfx_flip_count++; gfx_flip_us_total += us;
    if (us > gfx_flip_us_worst) gfx_flip_us_worst = us;
    dirty_reset();
}

/* Copy an ARGB image into the current target at (dx,dy), clipped to the
 * given rect, the active gfx clip, and the target. One memcpy per row. */
void gfx_blit_argb(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh,
                   i32 cx, i32 cy, i32 cw, i32 ch) {
    if (!g_target || !g_target->pixels || !src || sw <= 0 || sh <= 0) return;
    if (gfx_zoom() != 65536u) {
        u32 z = gfx_zoom(), step = (u32)(((u64)1 << 32) / z);
        i32 w = sw, h = sh;
        gfx_zoom_box(&dx, &dy, &w, &h); gfx_zoom_box(&cx, &cy, &cw, &ch);
        i32 bx = dx > cx ? dx : cx, by = dy > cy ? dy : cy, ex = dx + w < cx + cw ? dx + w : cx + cw, ey = dy + h < cy + ch ? dy + h : cy + ch;
        i64 half = ((i64)step - 65536) / 2;
        gfx_zoom_pause();
        gfx_blit_surface_scaled(bx, by, ex - bx, ey - by, src, sw, sh, (u32)sw, (i64)(bx - dx) * step + half, (i64)(by - dy) * step + half, step, 0, z < 65536u);
        gfx_zoom_resume(z);
        return;
    }
    i32 x0 = dx > cx ? dx : cx, y0 = dy > cy ? dy : cy;
    i32 x1 = dx + sw < cx + cw ? dx + sw : cx + cw, y1 = dy + sh < cy + ch ? dy + sh : cy + ch;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    for (i32 y = y0; y < y1; y++)
        kmemcpy(gfx_tpx(x0, y), &src[(u64)(u32)(y - dy) * (u32)sw + (u32)(x0 - dx)], (size_t)(x1 - x0) * 4u);
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

/* Copy the target's pixels in (x,y,w,h) into dst (w*h, row-major);
 * pixels outside the target come back as 0. */
void gfx_snapshot_rect(i32 x, i32 y, i32 w, i32 h, u32 *dst) {
    if (!dst || w <= 0 || h <= 0) return;
    if (s_zoom.s) {                          /* as many pixels as asked for, each from the middle of what it covers */
        for (i32 r = 0; r < h; r++) for (i32 c = 0; c < w; c++) dst[(u64)(u32)r * (u32)w + (u32)c] = gfx_getpixel(x + c, y + r);
        return;
    }
    kmemset(dst, 0, (size_t)w * (size_t)h * 4u);
    if (!g_target || !g_target->pixels) return;
    i32 x0 = x < gfx_tx0() ? gfx_tx0() : x, y0 = y < gfx_ty0() ? gfx_ty0() : y;
    i32 x1 = x + w > gfx_tx1() ? gfx_tx1() : x + w, y1 = y + h > gfx_ty1() ? gfx_ty1() : y + h;
    if (x0 >= x1) return;
    for (i32 r = y0; r < y1; r++)
        kmemcpy(&dst[(u64)(u32)(r - y) * (u32)w + (u32)(x0 - x)], gfx_tpx(x0, r), (size_t)(x1 - x0) * 4u);
}

/* -- Wallpaper cache ------------------------------------------------------
 * The desktop wallpaper is the same every frame until the theme, accent, or
 * resolution changes -- yet the old renderer paid for it in full on every
 * frame: a cover-fitted full-screen image scale (gfx_draw_image_cover), or the
 * procedural fallback with several 800x600 alpha-blend passes. On a software-
 * emulated GPU that per-frame cost is exactly what made the pointer lag while
 * moving, because every mouse packet forced a from-scratch recomposite.
 *
 * Compose the wallpaper once, keep the pixels, and blit them back at the top of
 * each frame (one memcpy) instead of re-rendering. Invalidated on theme/accent
 * change; reallocated by gfx_init() on a resolution change. If the cache buffer
 * cannot be allocated, blit reports failure and the caller falls back to the
 * original per-frame draw, so this is a pure fast-path with a safe fallback. */
static u32 *WALLPAPER_CACHE     = (u32*)0;
static bool wallpaper_cache_ok  = false;

/* The same wallpaper, blurred: what glass shows (gui/frost.h). It is as large as
 * the screen because copying is several times faster than scaling a small one up
 * in every frame. Made when glass first asks for it after a change. */
static u32 *FROST;
static bool s_frost_ok;
static u32  s_frost_us;
static u32 s_frost_gen;
u32  gfx_frost_gen(void) { return s_frost_gen; }          /* a new number for every new picture */
void gfx_frost_drop(void) { s_frost_ok = false; }
u32  gfx_frost_us(void) { return s_frost_us; }
const u32 *gfx_frost(void) {
    if (s_frost_ok || !wallpaper_cache_ok || !WALLPAPER_CACHE) return FROST;    /* until the new one is drawn: the old */
    u32 *px = FROST ? FROST : (u32 *)kmalloc((size_t)SCREEN_W * SCREEN_H * 4u);
    u64 t0 = perf_now_us();
    bool d = g_theme->is_dark;                              /* a theme change redraws the wallpaper, so this follows */
    if (px && !frost_blur(px, WALLPAPER_CACHE, (i32)SCREEN_W, (i32)SCREEN_H, d ? 0 : 160, d ? 120 : 255, (u32)theme_num(LK_BLUR))) { kfree(px); px = NULL; }
    s_frost_us = (u32)(perf_now_us() - t0);
    FROST = px;
    s_frost_ok = px != NULL;
    s_frost_gen++;
    return FROST;
}

#ifdef CAREOS_QA_WL
u32 *gfx_qa_back(void) { return BACKBUFFER; }
#endif
void gfx_screen_copy(u32 *px) { kmemcpy(px, BACKBUFFER, (size_t)SCREEN_W * SCREEN_H * 4u); }
void gfx_fade_from(const u32 *old, u8 done) { frost_mix(BACKBUFFER, old, SCREEN_W * SCREEN_H, done); }

void gfx_wallpaper_cache_invalidate(void) {
    wallpaper_cache_ok = false;
    gfx_desktop_cache_invalidate();  /* chrome sits on the wallpaper */
}

/* -- v0.10 frame clip ----------------------------------------------------------
 * A partial frame recomposes only its damage box. While the frame clip is on,
 * every clip intersects it, the full-screen copies below copy only the box,
 * and gfx_flip presents only the box. Outside the box nothing is written, so
 * the back buffer keeps equalling what is on the screen. Caches are not
 * captured during a partial frame: outside the box the back buffer holds the
 * finished frame (windows, Shelf, cursor), not the layer being cached. */
bool gfx_frame_partial(void) { return fc_on; }
bool gfx_frame_box(rect_t *out) {
    if (!fc_on) return false;
    if (out) { out->x = fc_x; out->y = fc_y; out->w = fc_w; out->h = fc_h; }
    return true;
}

/* Screen-sized pictures, a box of one into the other. */
typedef struct { u32 *dst; const u32 *src; i32 x, w; } copy_t;
static void copy_rows(void *p, i32 y0, i32 y1) {
    const copy_t *c = p;
    for (i32 r = y0; r < y1; r++) kmemcpy(c->dst + (size_t)(u32)r * SCREEN_W + (u32)c->x, c->src + (size_t)(u32)r * SCREEN_W + (u32)c->x, (size_t)c->w * 4u);
}
static void copy_box(u32 *dst, const u32 *src, i32 x, i32 y, i32 w, i32 h) { copy_t c = { dst, src, x, w }; if (w > 0) par_rows(y, y + h, w / 4, copy_rows, &c); }
static void fc_copy_in(u32 *dst, const u32 *src) {
    if (!fc_on) { copy_box(dst, src, 0, 0, (i32)SCREEN_W, (i32)SCREEN_H); dirty_full = true; return; }
    copy_box(dst, src, fc_x, fc_y, fc_w, fc_h);
}

bool gfx_wallpaper_cache_valid(void) { return wallpaper_cache_ok && WALLPAPER_CACHE; }
bool gfx_wallpaper_cache_blit(void) {
    if (!wallpaper_cache_ok || !WALLPAPER_CACHE || !BACKBUFFER) return false;
    fc_copy_in(BACKBUFFER, WALLPAPER_CACHE);
    return true;
}

void gfx_wallpaper_cache_capture(void) {
    if (!WALLPAPER_CACHE || !BACKBUFFER) return;
    if (fc_on) { wallpaper_cache_ok = false; gfx_desktop_cache_invalidate(); return; }
    kmemcpy(WALLPAPER_CACHE, BACKBUFFER, (size_t)SCREEN_W * SCREEN_H * 4);
    wallpaper_cache_ok = true;
    s_frost_ok = false;
}

/* Blit the cached backdrop shifted a few pixels opposite the cursor so the
 * desktop has subtle depth as the pointer moves. Still one pass over the
 * screen (no re-composite); the small exposed edge is filled by clamping the
 * source, which is imperceptible at this offset. */
bool gfx_wallpaper_parallax_blit(i32 cursor_x, i32 cursor_y) {
    if (!wallpaper_cache_ok || !WALLPAPER_CACHE || !BACKBUFFER) return false;
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    const i32 M = 12;                          /* max drift, px */
    /* cursor at left edge -> +M (wallpaper slides right), right edge -> -M. */
    i32 ox = M - (cursor_x * 2 * M) / (sw > 1 ? sw : 1);
    i32 oy = M - (cursor_y * 2 * M) / (sh > 1 ? sh : 1);
    if (ox < -M) ox = -M; else if (ox > M) ox = M;
    if (oy < -M) oy = -M; else if (oy > M) oy = M;

    i32 ya = fc_on ? fc_y : 0, yb = fc_on ? fc_y + fc_h : sh;
    i32 xa = fc_on ? fc_x : 0, xb = fc_on ? fc_x + fc_w : sw;
    for (i32 y = ya; y < yb; y++) {
        i32 sy = y - oy; if (sy < 0) sy = 0; else if (sy >= sh) sy = sh - 1;
        u32 *src = &WALLPAPER_CACHE[sy * sw];
        u32 *dst = &BACKBUFFER[y * sw];
        for (i32 x = xa; x < xb; x++) {
            i32 sx = x - ox; if (sx < 0) sx = 0; else if (sx >= sw) sx = sw - 1;
            dst[x] = src[sx];
        }
    }
    if (!fc_on) dirty_full = true;
    return true;
}

/* Desktop backdrop cache -- see header. Holds wallpaper + composited chrome so
 * frames that don't change the chrome skip the blur/shadow recompute. */
static u32 *DESKTOP_CACHE    = (u32*)0;
static bool desktop_cache_ok = false;

void gfx_desktop_cache_invalidate(void) { desktop_cache_ok = false; }

bool gfx_desktop_cache_blit(void) {
    if (!desktop_cache_ok || !DESKTOP_CACHE || !BACKBUFFER) return false;
    fc_copy_in(BACKBUFFER, DESKTOP_CACHE);
    return true;
}

bool gfx_desktop_cache_blit_region(const blit_region_t *g) {
    if (!desktop_cache_ok || !DESKTOP_CACHE || !BACKBUFFER) return false;
    for (u32 i = 0; i < g->n; i++) {
        blit_box_t b = g->box[i];
        copy_box(BACKBUFFER, DESKTOP_CACHE, b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
    }
    if (!fc_on) dirty_full = true;
    return true;
}

void gfx_desktop_cache_capture(void) {
    if (!DESKTOP_CACHE || !BACKBUFFER) return;
    if (fc_on) { desktop_cache_ok = false; return; }
    kmemcpy(DESKTOP_CACHE, BACKBUFFER, (size_t)SCREEN_W * SCREEN_H * 4);
    desktop_cache_ok = true;
}

bool gfx_desktop_cache_valid(void) { return desktop_cache_ok && DESKTOP_CACHE; }
/* px: the box's new pixels, w to a row. The box lies on the screen. */
void gfx_desktop_cache_put(i32 x, i32 y, i32 w, i32 h, const u32 *px) {
    if (!gfx_desktop_cache_valid()) return;
    for (i32 r = 0; r < h; r++) kmemcpy(DESKTOP_CACHE + (size_t)(u32)(y + r) * SCREEN_W + (u32)x, px + (size_t)(u32)r * (u32)w, (size_t)(u32)w * 4u);
}

static u32 *SCREEN_FB;
static u32  SCREEN_W_VAL, SCREEN_H_VAL, SCREEN_P;

gfx_buffer_t g_screen_buf;
gfx_buffer_t *g_target = &g_screen_buf;

void gfx_set_target(gfx_buffer_t *target) {
    if (!target) g_target = &g_screen_buf;
    else g_target = target;
}

static void clip_apply_frame(void);
void gfx_ctx_save(gfx_ctx_t *s) {
    s->target = g_target;
    s->zoom[0] = (i32)s_zoom.s; s->zoom[1] = s_zoom.ox; s->zoom[2] = s_zoom.oy;
    s->clip[0] = clip_x; s->clip[1] = clip_y; s->clip[2] = clip_w; s->clip[3] = clip_h; s->clip_on = clip_active;
    s->base[0] = cb_x; s->base[1] = cb_y; s->base[2] = cb_w; s->base[3] = cb_h; s->base_on = clip_base_active;
    s->box[0] = fc_x; s->box[1] = fc_y; s->box[2] = fc_w; s->box[3] = fc_h; s->box_on = fc_on;
}
void gfx_target_begin(gfx_buffer_t *t, gfx_ctx_t *s) {
    gfx_ctx_save(s);
    clip_active = clip_base_active = fc_on = false;
    s_zoom.s = 0;
    g_target = t;
}
void gfx_target_end(const gfx_ctx_t *s) {
    g_target = s->target;
    s_zoom.s = (u32)s->zoom[0]; s_zoom.ox = s->zoom[1]; s_zoom.oy = s->zoom[2];
    clip_x = s->clip[0]; clip_y = s->clip[1]; clip_w = s->clip[2]; clip_h = s->clip[3]; clip_active = s->clip_on;
    cb_x = s->base[0]; cb_y = s->base[1]; cb_w = s->base[2]; cb_h = s->base[3]; clip_base_active = s->base_on;
    fc_x = s->box[0]; fc_y = s->box[1]; fc_w = s->box[2]; fc_h = s->box[3]; fc_on = s->box_on;
}

void gfx_init(u32 *fb, u32 w, u32 h, u32 pitch) {
    font_init();
    SCREEN_FB = fb; SCREEN_W_VAL = w; SCREEN_H_VAL = h; SCREEN_P = pitch;
    SCREEN_W = w; SCREEN_H = h; SCREEN_PITCH = pitch; FRAMEBUFFER = fb;
    GFX_FONT_SCALE = (h >= 1800) ? 2 : 1;
    
    g_screen_buf.pixels = fb;
    g_screen_buf.w = w;
    g_screen_buf.h = h;
    g_screen_buf.pitch = pitch;
    g_target = &g_screen_buf;

    u32 bytes_per_px = pitch / w;
    FB_BPP = (bytes_per_px >= 4) ? 32 : 24;
    size_t sz = (size_t)(w * h * sizeof(u32));
    sz = (sz + 15) & ~15u;

    /* gfx_init runs again on every resolution change (vesa_set_mode). Release
     * the previous screen-sized buffers first; they used to leak three full
     * frames per mode switch (~25 MB at 1080p, and ~3.7 MB at every VirtualBox
     * boot, which switches from GRUB's 640x480). */
    if (be) { be->unbind(); be = NULL; }   /* host must stop reading it first */
    be_tried = false;
    if (BACKBUFFER && !gfx_direct_mode) kfree(BACKBUFFER);
    if (WALLPAPER_CACHE) kfree(WALLPAPER_CACHE);
    if (DESKTOP_CACHE)   kfree(DESKTOP_CACHE);
    if (FROST)           kfree(FROST);
    FROST = NULL; s_frost_ok = false;
    BACKBUFFER = WALLPAPER_CACHE = DESKTOP_CACHE = (u32*)0;
    gfx_direct_mode = false;

    BACKBUFFER = (u32*)kmalloc(sz);
    if (!BACKBUFFER) {
        gfx_direct_mode = true;
        BACKBUFFER = FRAMEBUFFER;
    } else {
        g_screen_buf.pixels = BACKBUFFER;
        g_screen_buf.pitch  = SCREEN_W * 4;
    }

    /* Full-screen wallpaper cache. Same size as the backbuffer; a NULL result
     * just disables the fast path (see gfx_wallpaper_cache_blit). */
    WALLPAPER_CACHE    = (u32*)kmalloc(sz);
    wallpaper_cache_ok = false;
    DESKTOP_CACHE      = (u32*)kmalloc(sz);
    desktop_cache_ok   = false;

    dirty_reset();
    dirty_full = true;
    gfx_clear(0);
    gfx_flip();
}


void gfx_clear(u32 color) {
    if (!BACKBUFFER) return;
    if (fc_on) {
        for (i32 y = fc_y; y < fc_y + fc_h; y++) {
            u32 *row = BACKBUFFER + (u32)y * SCREEN_W + (u32)fc_x;
            for (i32 x = 0; x < fc_w; x++) row[x] = color;
        }
        return;
    }
    u32 count = SCREEN_W * SCREEN_H;
    u8 r = (color >> 16) & 0xFF;
    u8 g = (color >> 8) & 0xFF;
    u8 b = color & 0xFF;
    if (r == g && g == b) {
        kmemset(BACKBUFFER, r, count * 4);
    } else {
        for (u32 i = 0; i < count; i++) BACKBUFFER[i] = color;
    }
    dirty_full = true;
}

static inline u32 color_blend(u32 bg, u32 fg, u8 alpha) {
    if (alpha >= 250) return fg;
    if (alpha <= 5)   return bg;
    u32 a = (u32)alpha;
    u32 inv_a = 256 - a;
    u32 r = (((bg >> 16) & 0xFF) * inv_a + ((fg >> 16) & 0xFF) * a) >> 8;
    u32 g = (((bg >> 8) & 0xFF) * inv_a + ((fg >> 8) & 0xFF) * a) >> 8;
    u32 b = ((bg & 0xFF) * inv_a + (fg & 0xFF) * a) >> 8;
    return (r << 16) | (g << 8) | b;
}

void gfx_setpixel(i32 x, i32 y, u32 col) {
    if (!g_target) return;
    if (s_zoom.s) { i32 a = zx(x), b = zy(y), w = zx(x + 1) - a, h = zy(y + 1) - b; ZOOMED(gfx_rect(a, b, w > 0 ? w : 1, h > 0 ? h : 1, col)); return; }
    if (x < gfx_tx0() || x >= gfx_tx1() || y < gfx_ty0() || y >= gfx_ty1()) return;
    if (clip_active && (x < clip_x || x >= clip_x + clip_w || y < clip_y || y >= clip_y + clip_h)) return;
    *gfx_tpx(x, y) = col;
}

static inline void gfx_setpixel_blend(i32 x, i32 y, u32 col, u8 alpha) {
    if (!g_target) return;
    if (x < gfx_tx0() || x >= gfx_tx1() || y < gfx_ty0() || y >= gfx_ty1()) return;
    if (clip_active && (x < clip_x || x >= clip_x + clip_w || y < clip_y || y >= clip_y + clip_h)) return;
    u32 *p = gfx_tpx(x, y);
    *p = color_blend(*p, col, alpha);
}

static inline void gfx_hline_raw(i32 x, i32 y, i32 len, u32 color) {
    if (!g_target || !g_target->pixels) return;
    if (y < gfx_ty0() || y >= gfx_ty1() || len <= 0) return;
    i32 x1 = x < gfx_tx0() ? gfx_tx0() : x;
    i32 x2 = (x+len) > gfx_tx1() ? gfx_tx1() : (x+len);
    if (clip_active) {      /* every fill honours the clip rect, not just text */
        if (y < clip_y || y >= clip_y + clip_h) return;
        if (x1 < clip_x)          x1 = clip_x;
        if (x2 > clip_x + clip_w) x2 = clip_x + clip_w;
    }
    if (x1 >= x2) return;
    u32 *row = gfx_tpx(x1, y);
    i32 n = x2 - x1; while (n-- > 0) *row++ = color;
}

void gfx_hline(i32 x, i32 y, i32 len, u32 color) {
    if (s_zoom.s) { gfx_rect(x, y, len, 1, color); return; }
    gfx_hline_raw(x, y, len, color);
    i32 x1 = x < 0 ? 0 : x;
    i32 x2 = (x+len) > (i32)SCREEN_W ? (i32)SCREEN_W : (x+len);
    if (x1 < x2 && y >= 0 && (u32)y < SCREEN_H) gfx_dirty(x1, y, x2 - x1, 1);
}

void gfx_vline(i32 x, i32 y, i32 len, u32 color) {
    if (s_zoom.s) { gfx_rect(x, y, 1, len, color); return; }
    for (i32 i = 0; i < len; i++) gfx_setpixel(x, y+i, color);
    gfx_dirty(x, y, 1, len);
}

typedef struct { i32 x, w; u32 color, a; } fill_t;
static void fill_rows(void *p, i32 y0, i32 y1) { const fill_t *f = p; for (i32 y = y0; y < y1; y++) gfx_hline_raw(f->x, y, f->w, f->color); }
void gfx_rect(i32 x, i32 y, i32 w, i32 h, u32 color) {
    if (s_zoom.s) { zbox(&x, &y, &w, &h); ZOOMED(gfx_rect(x, y, w, h, color)); return; }
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (w <= 0 || h <= 0 || !g_target || !g_target->pixels) return;
    fill_t f = { x, w, color, 0 };
    if (target_cut(&x0, &y0, &x1, &y1)) par_rows(y0, y1, (x1 - x0) / 4, fill_rows, &f);
    gfx_dirty(x, y, w, h);
}

static void tint_rows(void *p, i32 y0, i32 y1) {
    const fill_t *f = p;
    u32 a = f->a;
    u32 inv_a = 256 - a;
    u32 r_fg = (f->color >> 16) & 0xFF;
    u32 g_fg = (f->color >> 8) & 0xFF;
    u32 b_fg = f->color & 0xFF;
    for (i32 i = y0; i < y1; i++) {
        u32 *row = gfx_tpx(f->x, i);
        for (i32 j = 0; j < f->w; j++) {
            u32 bg = row[j];
            u32 r = (((bg >> 16) & 0xFF) * inv_a + r_fg * a) >> 8;
            u32 g = (((bg >> 8) & 0xFF) * inv_a + g_fg * a) >> 8;
            u32 b = ((bg & 0xFF) * inv_a + b_fg * a) >> 8;
            row[j] = (r << 16) | (g << 8) | b;
        }
    }
}
void gfx_rect_blend(i32 x, i32 y, i32 w, i32 h, u32 color, u8 alpha) {
    if (alpha <= 2) return;
    if (alpha >= 253) { gfx_rect(x, y, w, h, color); return; }
    if (!g_target || !g_target->pixels) return;
    if (s_zoom.s) { zbox_flush(&x, &y, &w, &h); ZOOMED(gfx_rect_blend(x, y, w, h, color, alpha)); return; }
    i32 bx1 = x + w, by1 = y + h;
    if (!target_cut(&x, &y, &bx1, &by1)) return;
    w = bx1 - x; h = by1 - y;

    fill_t f = { x, w, color, alpha };
    par_rows(y, y + h, w, tint_rows, &f);
    gfx_dirty(x, y, w, h);
}

void gfx_rect_alpha(i32 x, i32 y, i32 w, i32 h, u32 color, u8 alpha) {
    gfx_rect_blend(x, y, w, h, color, alpha);
}

/* An outline as thick as a hairline is now. */
static void ring(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, i32 t) {
    if (r > AA_MAX_R) r = AA_MAX_R;
    for (i32 i = 0; i < t && w - 2 * i > 2 && h - 2 * i > 2; i++) gfx_rect_rounded_outline(x + i, y + i, w - 2 * i, h - 2 * i, r > i ? r - i : 0, color);
}
void gfx_rect_outline(i32 x, i32 y, i32 w, i32 h, u32 color) {
    if (s_zoom.s) { i32 t = zlen(1); zbox(&x, &y, &w, &h); ZOOMED(ring(x, y, w, h, 0, color, t)); return; }
    gfx_hline(x, y, w, color); gfx_hline(x, y+h-1, w, color);
    gfx_vline(x, y, h, color); gfx_vline(x+w-1, y, h, color);
}

void gfx_shadow(i32 x, i32 y, i32 w, i32 h) {
    gfx_rect_blend(x + 4, y + 4, w, h, 0, 40);
}

void gfx_shadow_ext(i32 x, i32 y, i32 w, i32 h, u32 alpha) {
    gfx_rect_blend(x, y, w, h, 0, (u8)alpha);
}

/* ── CDL primitives ───────────────────────────────────────────────────────
 * The shared foundation the rest of the design language is built on: a soft
 * shadow, a real blur, and a glass panel, plus the rounded-shape blended fill
 * they all lean on. Kept together so the "floating surface" look is defined in
 * exactly one place. */

u32 gfx_isqrt(u32 v) {
    if (v == 0) return 0;
    u32 x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

/* One blended horizontal span, honouring the clip rect, no per-span dirty. */
static inline void blend_span(i32 x, i32 y, i32 len, u32 color, u32 a) {
    if (!g_target || !g_target->pixels || len <= 0) return;
    if (y < gfx_ty0() || y >= gfx_ty1()) return;
    i32 x1 = x < gfx_tx0() ? gfx_tx0() : x;
    i32 x2 = x + len; if (x2 > gfx_tx1()) x2 = gfx_tx1();
    if (clip_active) {
        if (y < clip_y || y >= clip_y + clip_h) return;
        if (x1 < clip_x)          x1 = clip_x;
        if (x2 > clip_x + clip_w) x2 = clip_x + clip_w;
    }
    if (x1 >= x2) return;
    u32 inv = 256 - a;
    u32 rf = (color >> 16) & 0xFF, gf = (color >> 8) & 0xFF, bf = color & 0xFF;
    u32 *row = gfx_tpx(x1, y);
    for (i32 i = x1; i < x2; i++) {
        u32 bg = *row;
        u32 rr = (((bg >> 16) & 0xFF) * inv + rf * a) >> 8;
        u32 gg = (((bg >>  8) & 0xFF) * inv + gf * a) >> 8;
        u32 bb = (( bg        & 0xFF) * inv + bf * a) >> 8;
        *row++ = (rr << 16) | (gg << 8) | bb;
    }
}

/* -- v0.10 anti-aliased corners -------------------------------------------------
 * Every rounded fill, blend and outline takes its four corners from one cached
 * coverage mask per radius (gui/aa.c), mirrored, so corners are smooth and the
 * left and right sides match to the pixel. */
static u8 *s_aa_corner[AA_MAX_R + 1], *s_aa_ring[AA_MAX_R + 1];
static const u8 *aa_mask(i32 r, bool ring) {
    if (r <= 0 || r > AA_MAX_R) return NULL;
    u8 **slot = ring ? &s_aa_ring[r] : &s_aa_corner[r];
    if (!*slot) {
        *slot = (u8 *)kmalloc((size_t)(r * r));
        if (!*slot) return NULL;
        if (ring) aa_ring_fill(r, *slot); else aa_corner_fill(r, *slot);
    }
    return *slot;
}
/* Paint the four mirrored corners of box (x,y,w,h) through mask m (r x r). */
static void aa_corners(i32 x, i32 y, i32 w, i32 h, i32 r, const u8 *m, u32 color, u32 alpha) {
    for (i32 j = 0; j < r; j++)
        for (i32 i = 0; i < r; i++) {
            u32 a = m[j * r + i];
            if (!a) continue;
            a = a * alpha / 255u;
            if (!a) continue;
            i32 xl = x + i, xr = x + w - 1 - i, yt = y + j, yb = y + h - 1 - j;
            if (a >= 250) {
                gfx_setpixel(xl, yt, color); gfx_setpixel(xr, yt, color);
                gfx_setpixel(xl, yb, color); gfx_setpixel(xr, yb, color);
            } else {
                gfx_setpixel_blend(xl, yt, color, (u8)a); gfx_setpixel_blend(xr, yt, color, (u8)a);
                gfx_setpixel_blend(xl, yb, color, (u8)a); gfx_setpixel_blend(xr, yb, color, (u8)a);
            }
        }
}

void gfx_rect_rounded_blend(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, u8 alpha) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (s_zoom.s) { inspect_note(x, y, w, h); r = zlen(r); zbox(&x, &y, &w, &h); ZOOMED(gfx_rect_rounded_blend(x, y, w, h, r > AA_MAX_R ? AA_MAX_R : r, color, alpha)); return; }
    inspect_note(x, y, w, h);
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    const u8 *m = aa_mask(r, false);
    if (r <= 0 || !m) { gfx_rect_blend(x, y, w, h, color, alpha); return; }
    for (i32 row = 0; row < r; row++) {              /* corner bands: the straight middle */
        blend_span(x + r, y + row, w - 2 * r, color, alpha);
        blend_span(x + r, y + h - 1 - row, w - 2 * r, color, alpha);
    }
    for (i32 row = r; row < h - r; row++) blend_span(x, y + row, w, color, alpha);
    aa_corners(x, y, w, h, r, m, color, alpha);
    gfx_dirty(x, y, w, h);
}

/* Separable box blur (horizontal then vertical) of the target in place, using a
 * sliding window so each pass is O(w*h) rather than O(w*h*radius) -- roughly a
 * (2*rad+1)x speedup, which is what keeps panel-sized glass affordable per
 * frame. The result is identical to the naive box blur. */
void gfx_blur_region(i32 x, i32 y, i32 w, i32 h, i32 rad) {
    if (rad < 1 || !g_target || !g_target->pixels) return;
    if (s_zoom.s) { rad = zlen(rad); zbox(&x, &y, &w, &h); ZOOMED(gfx_blur_region(x, y, w, h, rad)); return; }
    i32 st = (i32)(g_target->pitch / 4);
    {   /* honour the clip (partial frames must not write outside their box) */
        i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
        if (!target_cut(&x0, &y0, &x1, &y1)) return;
        x = x0; y = y0; w = x1 - x0; h = y1 - y0;
    }
    if (w <= 0 || h <= 0) return;
    static u32 line[4096];              /* IMAGE_MAX_DIM ceiling */
    if (w > 4096 || h > 4096) return;
    u32 *tl = gfx_tpx(x, y);

    for (i32 j = 0; j < h; j++) {
        u32 *rowp = &tl[j * st];
        for (i32 i = 0; i < w; i++) line[i] = rowp[i];
        u32 sr = 0, sg = 0, sb = 0; i32 cnt = 0;
        for (i32 k = 0; k <= rad && k < w; k++) {
            u32 c = line[k]; sr += (c>>16)&0xFF; sg += (c>>8)&0xFF; sb += c&0xFF; cnt++;
        }
        for (i32 i = 0; i < w; i++) {
            rowp[i] = ((sr / (u32)cnt) << 16) | ((sg / (u32)cnt) << 8) | (sb / (u32)cnt);
            i32 rem = i - rad, add = i + rad + 1;
            if (rem >= 0) { u32 c = line[rem]; sr -= (c>>16)&0xFF; sg -= (c>>8)&0xFF; sb -= c&0xFF; cnt--; }
            if (add < w)  { u32 c = line[add]; sr += (c>>16)&0xFF; sg += (c>>8)&0xFF; sb += c&0xFF; cnt++; }
        }
    }
    for (i32 i = 0; i < w; i++) {
        for (i32 j = 0; j < h; j++) line[j] = tl[j * st + i];
        u32 sr = 0, sg = 0, sb = 0; i32 cnt = 0;
        for (i32 k = 0; k <= rad && k < h; k++) {
            u32 c = line[k]; sr += (c>>16)&0xFF; sg += (c>>8)&0xFF; sb += c&0xFF; cnt++;
        }
        for (i32 j = 0; j < h; j++) {
            tl[j * st + i] =
                ((sr / (u32)cnt) << 16) | ((sg / (u32)cnt) << 8) | (sb / (u32)cnt);
            i32 rem = j - rad, add = j + rad + 1;
            if (rem >= 0) { u32 c = line[rem]; sr -= (c>>16)&0xFF; sg -= (c>>8)&0xFF; sb -= c&0xFF; cnt--; }
            if (add < h)  { u32 c = line[add]; sr += (c>>16)&0xFF; sg += (c>>8)&0xFF; sb += c&0xFF; cnt++; }
        }
    }
    gfx_dirty(x, y, w, h);
}

/* Soft drop shadow, one blend per pixel (gui/shadow.c). It looks like the
 * original L stacked rings, which blended most shadow pixels L times. With
 * hollow, pixels under the opaque rounded body are skipped entirely. */
static void shadow_single_pass(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha,
                               i32 dy, bool hollow) {
    if (w <= 0 || h <= 0 || blur <= 0 || alpha == 0) return;
    if (s_zoom.s) { r = zlen(r); blur = zlen(blur); dy = zlen(dy); zbox(&x, &y, &w, &h); ZOOMED(shadow_single_pass(x, y, w, h, r, blur, alpha, dy, hollow)); return; }
    /* One ring per ~3 px of reach, so a wide shadow (the focused window's
     * --sh3) fades smoothly instead of showing 7 px bands. */
    i32 L = blur / 3;
    if (L < 6) L = 6;
    if (L > 16) L = 16;
    u32 A[17];
    for (i32 i = 1; i <= L; i++) A[i] = shadow_combined_alpha(alpha, (u32)L, (u32)i);
    shadow_seg_t seg[40];
    i32 y0 = y - blur + dy, y1 = y + h + blur + dy;
    i32 ya = y0, yb = y1;                        /* rows the clip can show at all */
    if (clip_active) { if (ya < clip_y) ya = clip_y; if (yb > clip_y + clip_h) yb = clip_y + clip_h; }
    if (clip_active && (x + w + blur <= clip_x || x - blur >= clip_x + clip_w)) ya = yb;
    for (i32 yy = ya; yy < yb; yy++) {
        u32 n = shadow_row(x, y, w, h, r, blur, dy, L, hollow, yy, seg, 40);
        for (u32 k = 0; k < n; k++)
            blend_span(seg[k].x0, yy, seg[k].x1 - seg[k].x0, COL_SHADOW, A[seg[k].level]);
    }
    gfx_dirty(x - blur, y0, w + 2 * blur, y1 - y0);
}

void gfx_shadow_soft_ex(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy) {
    shadow_single_pass(x, y, w, h, r, blur, alpha, dy, false);
}

void gfx_shadow_soft_hollow(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy) {
    shadow_single_pass(x, y, w, h, r, blur, alpha, dy, true);
}

/* Read (x,y,w,h) into dst (w*h) like gfx_snapshot_rect, but only where drawing
 * would reach now: pixels outside the clip keep what dst held. */
void gfx_read_clipped(i32 x, i32 y, i32 w, i32 h, u32 *dst) {
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!g_target || !g_target->pixels || !target_cut(&x0, &y0, &x1, &y1)) return;
    for (i32 r = y0; r < y1; r++)
        kmemcpy(&dst[(r - y) * w + (x0 - x)], gfx_tpx(x0, r), (size_t)(x1 - x0) * 4u);
}

void gfx_blit_surface(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh, u32 stride, i32 r) {
    if (!g_target || !g_target->pixels || !src || sw <= 0 || sh <= 0) return;
    if (s_zoom.s) { gfx_blit_surface_scaled(dx, dy, sw, sh, src, sw, sh, stride, 0, 0, 65536u, r, true); return; }
    if (r * 2 > sw) r = sw / 2;
    if (r * 2 > sh) r = sh / 2;
    i32 bx0 = dx, by0 = dy, bx1 = dx + sw, by1 = dy + sh;
    if (!target_cut(&bx0, &by0, &bx1, &by1)) return;
    for (i32 y = by0; y < by1; y++) {
        i32 row = y - dy, dyr = -1, inset = 0;
        if (row < r) dyr = (r - 1) - row;
        else if (row >= sh - r) dyr = row - (sh - r);
        if (dyr >= 0) inset = r - (i32)gfx_isqrt((u32)(r * r - dyr * dyr));
        i32 x0 = dx + inset, x1 = dx + sw - inset;
        if (x0 < bx0) x0 = bx0;
        if (x1 > bx1) x1 = bx1;
        if (x1 <= x0) continue;
        kmemcpy(gfx_tpx(x0, y), &src[(u64)(u32)row * stride + (u32)(x0 - dx)], (size_t)(x1 - x0) * 4u);
    }
    gfx_dirty(bx0, by0, bx1 - bx0, by1 - by0);
}

void gfx_blit_surface_scaled(i32 dx, i32 dy, i32 w, i32 h, const u32 *src, i32 sw, i32 sh, u32 stride,
                             i64 u, i64 v, u32 du, i32 r, bool smooth) {
    if (!g_target || !g_target->pixels || !src || w <= 0 || h <= 0) return;
    if (s_zoom.s) {                                          /* u and v are at a pixel's middle, and the pixels are others now */
        u32 d = (u32)(((u64)du << 16) / s_zoom.s);
        i64 half = ((i64)d - (i64)du) / 2;
        r = zlen(r); zbox(&dx, &dy, &w, &h);
        ZOOMED(gfx_blit_surface_scaled(dx, dy, w, h, src, sw, sh, stride, u + half, v + half, d, r > AA_MAX_R ? AA_MAX_R : r, smooth));
        return;
    }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    i32 bx0 = dx, by0 = dy, bx1 = dx + w, by1 = dy + h, ox = gfx_tx0(), oy = gfx_ty0();
    if (!target_cut(&bx0, &by0, &bx1, &by1)) return;
    u -= (i64)(dx - ox) * du; v -= (i64)(dy - oy) * du;      /* as seen from the target's first pixel */
    u32 *to = g_target->pixels, st = g_target->pitch / 4u;
    for (i32 y = by0; y < by1; ) {
        i32 row = y - dy, dyr = -1, inset = 0, next = y + 1;
        if (row < r) dyr = (r - 1) - row;
        else if (row >= h - r) dyr = row - (h - r);
        else next = dy + h - r < by1 ? dy + h - r : by1;     /* all the straight rows at once */
        if (dyr >= 0) inset = r - (i32)gfx_isqrt((u32)(r * r - dyr * dyr));
        blit_box_t b = { dx + inset > bx0 ? dx + inset : bx0, y, dx + w - inset < bx1 ? dx + w - inset : bx1, next };
        b.x0 -= ox; b.x1 -= ox; b.y0 -= oy; b.y1 -= oy;
        if (b.x0 < b.x1 && (!smooth || !scale_smooth(to, st, b, src, sw, sh, stride, u, v, du, du)))
            scale_bilinear(to, st, b, src, sw, sh, stride, u, v, du, du);
        y = next;
    }
    gfx_dirty(bx0, by0, bx1 - bx0, by1 - by0);
}

/* -- The spatial look ----------------------------------------------------------- */
static u32 s_below[4][AA_MAX_R * AA_MAX_R];          /* what the four corners cover */

/* Keep (put false), or put back through the coverage mask, what is under the
 * corners of box (x,y,w,h), as far as [x0,x1) x [y0,y1) reaches. */
static void soft_corners(i32 x, i32 y, i32 w, i32 h, i32 r, i32 x0, i32 y0, i32 x1, i32 y1, bool put) {
    const u8 *m = aa_mask(r, false);
    if (!m) return;
    for (i32 k = 0; k < 4; k++) {
        i32 cx = k & 1 ? x + w - r : x, cy = k & 2 ? y + h - r : y;
        i32 ax = cx > x0 ? cx : x0, bx = cx + r < x1 ? cx + r : x1;
        i32 ay = cy > y0 ? cy : y0, by = cy + r < y1 ? cy + r : y1;
        for (i32 yy = ay; yy < by; yy++) {
            u32 *p = gfx_tpx(0, yy), *b = s_below[k] + (yy - cy) * r;
            i32 j = k & 2 ? r - 1 - (yy - cy) : yy - cy;
            for (i32 xx = ax; xx < bx; xx++) {
                if (!put) { b[xx - cx] = p[xx]; continue; }
                u32 a = m[j * r + (k & 1 ? r - 1 - (xx - cx) : xx - cx)], o = b[xx - cx], n = p[xx];
                if (a == 255) continue;
                u32 rb = ((n & 0xFF00FFu) * a + (o & 0xFF00FFu) * (255u - a) + (1u << 23 | 1u << 7)) >> 8 & 0xFF00FFu;          /* not a colour: rounding */
                u32 g  = ((n & 0x00FF00u) * a + (o & 0x00FF00u) * (255u - a) + 0x008000u) >> 8 & 0x00FF00u;          /* not a colour */
                p[xx] = a ? rb | g : o;
            }
        }
    }
}
static i32 fit_radius(i32 w, i32 h, i32 r) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    return r > AA_MAX_R ? AA_MAX_R : r;
}
/* The ground of a bar that is kept as a picture: as gfx_glass_rect, square, into any buffer. */
bool gfx_glass_ground(i32 x, i32 y, i32 w, i32 h, u32 tint, u8 alpha) {
    const u32 *under = glass_on() ? gfx_frost() : NULL;
    i32 x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > (i32)SCREEN_W ? (i32)SCREEN_W : x + w, y1 = y + h > (i32)SCREEN_H ? (i32)SCREEN_H : y + h;
    if (!under || !g_target || !g_target->pixels) return false;
    if (!target_cut(&x0, &y0, &x1, &y1)) return true;
    for (i32 yy = y0; yy < y1; yy++)
        frost_fill(gfx_tpx(x0, yy), under + (size_t)(u32)yy * SCREEN_W + x0, (u32)(x1 - x0), tint, alpha);
    return true;
}
static bool on_screen_target(void) { return g_target == &g_screen_buf && g_target->pixels; }

typedef struct { u32 *to; u32 st; const u32 *src; i32 sw, sh; u32 stride; i64 u0, v0; u32 du; i32 dx, dy, x0, x1; bool copy, smooth, fade; const u32 *under; u8 alpha; } win_t;
static void window_rows(void *p, i32 y0, i32 y1) {
    static u32 s_behind[16 * 2560];                          /* what a fading window is blended with: then nobody else is here */
    const win_t *w = p; u32 *to = w->to; const u32 st = w->st; const i32 x0 = w->x0, x1 = w->x1; const size_t row = (size_t)(x1 - x0) * 4u;
    for (i32 y = y0; y < y1; y += 16) {                      /* few rows at a time: they stay in the cache */
        i32 e = y + 16 < y1 ? y + 16 : y1;
        blit_box_t b = { x0, y, x1, e };
        for (i32 yy = y; w->fade && yy < e; yy++) kmemcpy(s_behind + (yy - y) * 2560, to + (size_t)(u32)yy * st + x0, row);
        if (!w->copy && (!w->smooth || !scale_smooth(to, st, b, w->src, w->sw, w->sh, w->stride, w->u0, w->v0, w->du, w->du)))
            scale_bilinear(to, st, b, w->src, w->sw, w->sh, w->stride, w->u0, w->v0, w->du, w->du);
        for (i32 yy = y; yy < e && (w->copy || w->under); yy++) {
            u32 *d = to + (size_t)(u32)yy * st + x0;
            if (w->copy) kmemcpy(d, w->src + (size_t)(u32)(yy - w->dy) * w->stride + (x0 - w->dx), row);
            if (w->under) frost_under(d, w->under + (size_t)(u32)yy * SCREEN_W + x0, (u32)(x1 - x0));
        }
        for (i32 yy = y; w->fade && yy < e; yy++) frost_mix(to + (size_t)(u32)yy * st + x0, s_behind + (yy - y) * 2560, (u32)(x1 - x0), w->alpha);
    }
}
void gfx_blit_window(i32 dx, i32 dy, i32 w, i32 h, const u32 *src, i32 sw, i32 sh, u32 stride,
                     i64 u, i64 v, u32 du, i32 r, bool smooth, const u32 *under, u8 alpha) {
    i32 x0 = dx, y0 = dy, x1 = dx + w, y1 = dy + h;
    if (!on_screen_target() || !src || w <= 0 || h <= 0 || !target_cut(&x0, &y0, &x1, &y1)) return;
    r = fit_radius(w, h, r);
    soft_corners(dx, dy, w, h, r, x0, y0, x1, y1, false);
    bool copy = du == 65536u && !((u | v) & 0xFFFF) && w == sw && h == sh;
    win_t c = { g_target->pixels, g_target->pitch / 4u, src, sw, sh, stride, u - (i64)dx * du, v - (i64)dy * du, du, dx, dy, x0, x1,
                copy, smooth, alpha < 255 && x1 - x0 <= 2560, under, alpha };
    if (c.fade) window_rows(&c, y0, y1);
    else par_rows(y0, y1, copy && !under ? (x1 - x0) / 4 : x1 - x0, window_rows, &c);
    soft_corners(dx, dy, w, h, r, x0, y0, x1, y1, true);
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

typedef struct { const u32 *under, *key; i32 x0; u32 n, tint; u8 alpha; } glass_t;
static void glass_rows(void *p, i32 y0, i32 y1) {
    const glass_t *g = p;
    for (i32 y = y0; y < y1; y++) {
        const u32 *u = g->under + (size_t)(u32)y * SCREEN_W + g->x0;
        if (!g->key) { frost_fill(gfx_tpx(g->x0, y), u, g->n, g->tint, g->alpha); continue; }
        frost_key(gfx_tpx(g->x0, y), g->n, g->key, g->alpha);
        frost_under(gfx_tpx(g->x0, y), u, g->n);
    }
}
bool gfx_glass_rect(i32 x, i32 y, i32 w, i32 h, i32 r, u32 tint, u8 alpha) {
    const u32 *under = on_screen_target() && glass_on() ? gfx_frost() : NULL;
    if (!under) return false;
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (w <= 0 || h <= 0 || !target_cut(&x0, &y0, &x1, &y1)) return true;
    r = fit_radius(w, h, r);
    soft_corners(x, y, w, h, r, x0, y0, x1, y1, false);
    glass_t g = { under, NULL, x0, (u32)(x1 - x0), tint, alpha };
    par_rows(y0, y1, x1 - x0, glass_rows, &g);
    soft_corners(x, y, w, h, r, x0, y0, x1, y1, true);
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
    return true;
}

void gfx_glass_keyed(i32 x, i32 y, i32 w, i32 h, const u32 key[4], u8 alpha) {
    const u32 *under = on_screen_target() ? gfx_frost() : NULL;
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!under || !target_cut(&x0, &y0, &x1, &y1)) return;
    glass_t g = { under, key, x0, (u32)(x1 - x0), 0, alpha };
    par_rows(y0, y1, x1 - x0, glass_rows, &g);
}

void gfx_shadow9(i32 x, i32 y, i32 w, i32 h, i32 r, const shadow9_t *t, u32 zoom, u8 alpha, i32 dy, bool hollow) {
    static u8 row[SCALE_MAX_W];
    i32 reach = (i32)(((i64)t->reach * zoom + 32768) >> 16);
    if (!on_screen_target() || w <= 0 || h <= 0 || reach < 1 || !alpha) return;
    i32 sx = x - reach, sy = y - reach + dy, sw = w + 2 * reach, sh = h + 2 * reach;
    i32 x0 = sx, y0 = sy, x1 = sx + sw, y1 = sy + sh;
    if (!target_cut(&x0, &y0, &x1, &y1) || x1 - x0 > SCALE_MAX_W) return;
    u32 step = (u32)(((u64)1 << 32) / zoom);
    i32 flat = shadow9_flat(t, step); bool mid = false;      /* row[] holds the stretched part's alphas */
    for (i32 yy = y0; yy < y1; yy++) {
        i32 at = yy - sy, a = x1, b = x1;
        bool same = at >= flat && at < sh - flat;
        if (hollow && rr_row_span(x, y, w, h, r, yy, &a, &b)) {
            if (yy < y + r || yy >= y + h - r) { a += 2; b -= 2; }       /* below the corners' soft edge */
            if (a < x0) a = x0;
            if (b > x1) b = x1;
            if (a >= b) a = b = x1;
        } else a = b = x1;
        if (!(same && mid)) shadow9_row(t, sw, sh, at, step, alpha, x0 - sx, x1 - sx, row);
        mid = same;
        frost_darken(gfx_tpx(x0, yy), row, (u32)(a - x0));
        if (b < x1) frost_darken(gfx_tpx(b, yy), row + (b - x0), (u32)(x1 - b));
    }
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

void gfx_ring_blend(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, u8 alpha) {
    if (w <= 2 || h <= 2 || !alpha) return;
    if (s_zoom.s) {
        i32 t = zlen(1); r = zlen(r); zbox(&x, &y, &w, &h);
        for (i32 i = 0; i < t; i++) ZOOMED(gfx_ring_blend(x + i, y + i, w - 2 * i, h - 2 * i, r > i ? r - i : 0, color, alpha));
        return;
    }
    r = fit_radius(w, h, r);
    const u8 *m = aa_mask(r, true);
    if (!m) r = 0;
    gfx_rect_blend(x + r, y, w - 2 * r, 1, color, alpha);
    gfx_rect_blend(x + r, y + h - 1, w - 2 * r, 1, color, alpha);
    gfx_rect_blend(x, y + r, 1, h - 2 * r, color, alpha);
    gfx_rect_blend(x + w - 1, y + r, 1, h - 2 * r, color, alpha);
    if (m) aa_corners(x, y, w, h, r, m, color, alpha);
    gfx_dirty(x, y, w, h);
}

void gfx_blit_argb_rounded(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh, i32 r) {
    gfx_blit_surface(dx, dy, src, sw, sh, (u32)sw, r);
}

void gfx_shadow_soft(i32 x, i32 y, i32 w, i32 h, i32 r) {
    gfx_shadow_soft_ex(x, y, w, h, r, CDL_SHADOW_BLUR, CDL_SHADOW_ALPHA, CDL_SHADOW_DY);
}

void gfx_glass_panel_ex(i32 x, i32 y, i32 w, i32 h, i32 r, u32 tint, u8 alpha, i32 blur) {
    gfx_blur_region(x, y, w, h, blur);
    gfx_rect_rounded_blend(x, y, w, h, r, tint, alpha);
    /* Top sheen sells the "frosted" read; brighter on dark themes. */
    gfx_rect_rounded_blend(x + 1, y + 1, w - 2, h / 3, r, COL_WHITE,
                           g_theme->is_dark ? 14 : 24);
    gfx_rect_rounded_outline(x, y, w, h, r, COL_BORDER);
}

void gfx_glass_panel(i32 x, i32 y, i32 w, i32 h, i32 r) {
    gfx_glass_panel_ex(x, y, w, h, r, COL_GLASS_TINT, CDL_GLASS_ALPHA, CDL_GLASS_BLUR);
}

/* Ease-out cubic mapped to 0..256 fixed-point; saturates at duration. */
u32 cdl_ease_out(u32 elapsed_ms, u32 duration_ms) {
    if (duration_ms == 0 || elapsed_ms >= duration_ms) return 256;
    u32 t = elapsed_ms * 256 / duration_ms;   /* 0..256 */
    u32 inv = 256 - t;                          /* (1-t) */
    u32 cube = (inv * inv / 256) * inv / 256;   /* (1-t)^3 */
    return 256 - cube;                          /* 1-(1-t)^3 */
}

i32 cdl_lerp(i32 a, i32 b, u32 t256) {
    return a + (i32)(((i64)(b - a) * (i32)t256) / 256);
}

void gfx_rect_rounded(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color) {
    if (w <= 0 || h <= 0) return;
    if (s_zoom.s) { inspect_note(x, y, w, h); r = zlen(r); zbox(&x, &y, &w, &h); ZOOMED(gfx_rect_rounded(x, y, w, h, r > AA_MAX_R ? AA_MAX_R : r, color)); return; }
    inspect_note(x, y, w, h);
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    const u8 *m = aa_mask(r, false);
    if (r <= 0 || !m) { gfx_rect(x, y, w, h, color); return; }
    gfx_rect(x + r, y, w - 2 * r, r, color);           /* top band between the corners */
    gfx_rect(x, y + r, w, h - 2 * r, color);           /* full-width middle */
    gfx_rect(x + r, y + h - r, w - 2 * r, r, color);   /* bottom band */
    aa_corners(x, y, w, h, r, m, color, 255);
}


void gfx_circle(i32 cx, i32 cy, i32 r, u32 color) {
    if (s_zoom.s) {
        i32 t = zlen(1), x = cx - r, y = cy - r, w = 2 * r + 1, h = w;
        zbox(&x, &y, &w, &h);
        if (w / 2 <= AA_MAX_R) ZOOMED(ring(x, y, w, h, w / 2, color, t));
        else for (i32 i = 0; i < t; i++) ZOOMED(gfx_circle(x + w / 2, y + h / 2, w / 2 - i, color));
        return;
    }
    i32 x=r,y=0,err=0;
    while(x>=y){
        gfx_setpixel(cx+x,cy+y,color);gfx_setpixel(cx+y,cy+x,color);
        gfx_setpixel(cx-y,cy+x,color);gfx_setpixel(cx-x,cy+y,color);
        gfx_setpixel(cx-x,cy-y,color);gfx_setpixel(cx-y,cy-x,color);
        gfx_setpixel(cx+y,cy-x,color);gfx_setpixel(cx+x,cy-y,color);
        if(err<=0){y++;err+=2*y+1;}else{x--;err-=2*x+1;}
    }
    gfx_dirty(cx-r, cy-r, 2*r+1, 2*r+1);
}

void gfx_circle_fill(i32 cx, i32 cy, i32 r, u32 color) {
    /* Anti-aliased disc around pixel (cx, cy), covering what the old midpoint
     * fill did (pixels within r of the centre pixel) with a soft edge. */
    if (r < 0) return;
    if (s_zoom.s) {
        i32 x = cx - r, y = cy - r, w = 2 * r + 1, h = w;
        zbox(&x, &y, &w, &h);
        if (w / 2 <= AA_MAX_R) ZOOMED(gfx_rect_rounded(x, y, w, h, w / 2, color));
        else ZOOMED(gfx_circle_fill(x + w / 2, y + h / 2, w / 2, color));
        return;
    }
    i32 r8 = r * 256;                       /* edge at r + 0.5: the old 2r+1 diameter */
    for (i32 dy = -r - 1; dy <= r + 1; dy++)
        for (i32 dx = -r - 1; dx <= r + 1; dx++) {
            u8 a = aa_disc_cov(r8, 2 * dx, 2 * dy);
            if (!a) continue;
            if (a >= 250) gfx_setpixel(cx + dx, cy + dy, color);
            else gfx_setpixel_blend(cx + dx, cy + dy, color, a);
        }
    gfx_dirty(cx - r - 1, cy - r - 1, 2 * r + 3, 2 * r + 3);
}


/* Blit one glyph. (x,y) is the TOP-LEFT of the text cell, never the baseline;
 * every existing caller depends on that. */
static void glyph_blit(const font_face_t *f, const glyph_t *g,
                       i32 x, i32 y, u32 fg, i32 sc) {
    i32 ox = x + (i32)g->bearing_x * sc;
    i32 oy = y + ((i32)f->baseline - (i32)g->bearing_y) * sc;
    for (i32 row = 0; row < (i32)g->h; row++) {
        const u8 *src = &f->coverage[g->offset + (u32)row * g->w];
        for (i32 col = 0; col < (i32)g->w; col++) {
            u8 a = src[col];
            if (!a) continue;
            for (i32 sy = 0; sy < sc; sy++)
                for (i32 sx = 0; sx < sc; sx++)
                    gfx_setpixel_blend(ox + col*sc + sx, oy + row*sc + sy, fg, a);
        }
    }
}

/* Opaque text background. gfx_rect() fills through gfx_hline_raw(), which
 * clamps to the target but does NOT honour the clip rectangle -- the old
 * renderer painted its background through gfx_setpixel(), which did. Intersect
 * here so clipped text (e.g. a long filename in Files->Rename) cannot paint a
 * band past its window edge. Kept local: gfx_hline_raw has too many callers to
 * change safely. */
static void text_bg_fill(i32 x, i32 y, i32 w, i32 h, u32 col) {
    if (w <= 0 || h <= 0) return;
    if (clip_active) {
        i32 x2 = x + w, y2 = y + h;
        if (x  < clip_x)          x  = clip_x;
        if (y  < clip_y)          y  = clip_y;
        if (x2 > clip_x + clip_w) x2 = clip_x + clip_w;
        if (y2 > clip_y + clip_h) y2 = clip_y + clip_h;
        if (x2 <= x || y2 <= y) return;
        w = x2 - x; h = y2 - y;
    }
    gfx_rect(x, y, w, h, col);
}

/* Horizontal advance of one character in unscaled px. Monospace faces have no
 * `advances` table and fall back to the single cell width, so their layout is
 * identical to before; proportional faces carry a real per-glyph advance. */
static inline i32 glyph_adv(const font_face_t *f, u8 ch) {
    if (ch < FONT_FIRST_CH || ch > FONT_LAST_CH) return (i32)f->advance;
    return f->advances ? (i32)f->advances[ch - FONT_FIRST_CH] : (i32)f->advance;
}

static void draw_text_face(i32 x, i32 y, const char *s, u32 fg, u32 bg,
                           const font_face_t *f);

static void draw_text(i32 x, i32 y, const char *s, u32 fg, u32 bg,
                      font_size_t size, bool bold) {
    draw_text_face(x, y, s, fg, bg, bold ? font_bold_face_at((u32)size)
                                         : font_face_at((u32)size));
}

/* Role text (gui/font_roles.c) names its face directly. */
void gfx_str_face(i32 x, i32 y, const char *s, u32 fg, const font_face_t *f) {
    if (s && f) draw_text_face(x, y, s, fg, COL_TRANSPARENT, f);
}

i32 gfx_str_face_width_n(const char *s, u32 n, const font_face_t *f) {
    if (!s || !f) return 0;
    i32 w = 0;
    for (u32 i = 0; i < n && s[i]; i++) w += glyph_adv(f, (u8)s[i]);
    return w * (i32)GFX_FONT_SCALE;
}

/* One glyph's coverage, w x h, drawn dw x dh. */
static void mask_scaled(i32 x, i32 y, i32 dw, i32 dh, const u8 *m, i32 w, i32 h, u32 color) {
    if (dw <= 0 || dh <= 0) return;
    u32 du = (u32)(((u64)(u32)w << 16) / (u32)dw), dv = (u32)(((u64)(u32)h << 16) / (u32)dh);
    for (i32 r = 0; r < dh; r++) {
        i64 v = (i64)r * dv + dv / 2 - 32768; if (v < 0) v = 0;
        i32 v0 = (i32)(v >> 16), v1 = v0 + 1 < h ? v0 + 1 : v0, fv = (i32)(v >> 8 & 255);
        for (i32 c = 0; c < dw; c++) {
            i64 u = (i64)c * du + du / 2 - 32768; if (u < 0) u = 0;
            i32 u0 = (i32)(u >> 16), u1 = u0 + 1 < w ? u0 + 1 : u0, fu = (i32)(u >> 8 & 255);
            i32 a = m[v0 * w + u0] * (256 - fu) + m[v0 * w + u1] * fu, b = m[v1 * w + u0] * (256 - fu) + m[v1 * w + u1] * fu;
            i32 k = (a * (256 - fv) + b * fv) >> 16;
            if (k) gfx_setpixel_blend(x + c, y + r, color, (u8)k);
        }
    }
    gfx_dirty(x, y, dw, dh);
}
/* Text enlarged: every letter where the ready-made face puts it, so that it fits what
 * was measured with it, and drawn from the outline of the same typeface. */
static void put_letter(void *u, i32 x, i32 y, const u8 *cov, i32 w, i32 h) { ZOOMED(gfx_blend_mask(x, y, cov, w, h, *(const u32 *)u)); }
static void draw_text_zoomed(i32 x, i32 y, const char *s, u32 fg, u32 bg, const font_face_t *f) {
    u32 z = s_zoom.s, face = 0; bool outline = font_outline(f, &face) && vtext_ready(face);
    i32 px = (i32)(((u64)f->px * z + 32768) >> 16);
    if (px < VF_MIN || px > VF_MAX) outline = false;
    for (i32 cy = y; ; cy += (i32)f->line_h) {
        const char *e = s; i32 pen = 0; bool plain = outline;
        for (; *e && *e != '\n'; pen += glyph_adv(f, (u8)*e++)) if (*e < FONT_FIRST_CH || *e > FONT_LAST_CH) plain = false;
        if (bg != COL_TRANSPARENT) gfx_rect(x, cy, pen, (i32)f->line_h, bg);
        i32 base = zy(cy + (i32)f->baseline);
        if (plain) vfont_draw_wide(face, px, 0, gfx_zoom_x64(x), base, s, (u32)(e - s), gfx_zoom_x64(x + pen) - gfx_zoom_x64(x), put_letter, &fg);
        pen = 0;
        for (const char *p = s; !plain && p < e; pen += glyph_adv(f, (u8)*p++)) {
            if (*p <= FONT_FIRST_CH || *p > FONT_LAST_CH) continue;
            const glyph_t *g = &f->glyphs[(u8)*p - FONT_FIRST_CH];
            vglyph_t v; i32 at = zx(x + pen);
            if (outline && vfont_glyph(face, px, (u8)*p, &v)) {
                if (v.cov) ZOOMED(gfx_blend_mask(at + v.ox, base + v.oy, v.cov, v.w, v.h, fg));
            } else if (g->w && g->h) {
                i32 gx = x + pen + g->bearing_x, gy = cy + (i32)f->baseline - g->bearing_y, gw = zx(gx + g->w) - zx(gx), gh = zy(gy + g->h) - zy(gy);
                mask_scaled(zx(gx), zy(gy), gw, gh, f->coverage + g->offset, g->w, g->h, fg);
            }
        }
        if (!*e) return;
        s = e + 1;
    }
}

static void draw_text_face(i32 x, i32 y, const char *s, u32 fg, u32 bg,
                           const font_face_t *f) {
    if (s_zoom.s && GFX_FONT_SCALE == 1) { draw_text_zoomed(x, y, s, fg, bg, f); return; }
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 lh  = (i32)f->line_h  * sc;
    i32 cy = y, start_x = x, start_y = y, max_x = x;

    while (*s) {
        const char *p;
        i32 pen = 0, right = 0;   /* pen = running x within the line (scaled) */

        /* Measure the line: the pen advance, and how far ink actually reaches.
         * Some faces have bearing_x + w > advance, so ink can outrun the pen. */
        for (p = s; *p && *p != '\n'; p++) {
            if (*p >= FONT_FIRST_CH && *p <= FONT_LAST_CH) {
                const glyph_t *g = &f->glyphs[(u8)*p - FONT_FIRST_CH];
                i32 r = pen + ((i32)g->bearing_x + (i32)g->w) * sc;
                if (r > right) right = r;
            }
            pen += glyph_adv(f, (u8)*p) * sc;
        }
        if (pen > right) right = pen;

        /* One background band for the whole line. Filling per character would
         * let cell N's background erase cell N-1's rightmost antialiased
         * column, and would emit two gfx_dirty calls per character -- enough
         * to overrun MAX_DIRTY after ~16 characters. */
        if (bg != COL_TRANSPARENT) text_bg_fill(x, cy, pen, lh, bg);

        i32 cx = x;
        for (p = s; *p && *p != '\n'; p++) {
            if (*p >= FONT_FIRST_CH && *p <= FONT_LAST_CH)
                glyph_blit(f, &f->glyphs[(u8)*p - FONT_FIRST_CH], cx, cy, fg, sc);
            cx += glyph_adv(f, (u8)*p) * sc;
        }

        if (x + right > max_x) max_x = x + right;
        s = p;
        if (*s == '\n') { s++; cy += lh; }
    }
    gfx_dirty(start_x, start_y, max_x - start_x, (cy - start_y) + lh);
}

void gfx_char(i32 x, i32 y, char c, u32 fg, u32 bg) {
    if (c < FONT_FIRST_CH || c > FONT_LAST_CH) c = '?';
    char buf[2] = { c, '\0' };
    draw_text(x, y, buf, fg, bg, FONT_BODY, false);
}

void gfx_str_ex(i32 x, i32 y, const char *s, u32 fg, u32 bg, font_size_t size) {
    draw_text(x, y, s, fg, bg, size, false);
}

void gfx_str_bold(i32 x, i32 y, const char *s, u32 fg, u32 bg) {
    draw_text(x, y, s, fg, bg, FONT_BODY, true);
}

i32 gfx_str_width_ex(const char *s, font_size_t size) {
    const font_face_t *f = font_face_at((u32)size);
    if (!f->advances)   /* monospace fast path -- identical to the old formula */
        return (i32)(kstrlen(s) * f->advance * GFX_FONT_SCALE);
    i32 w = 0;
    for (const char *p = s; *p; p++) w += glyph_adv(f, (u8)*p);
    return w * (i32)GFX_FONT_SCALE;
}

/* Width of the first `n` characters -- lets callers place a caret correctly in
 * a proportional face. Monospace stays exact via the same per-glyph path. */
i32 gfx_str_width_n(const char *s, u32 n, font_size_t size) {
    const font_face_t *f = font_face_at((u32)size);
    i32 w = 0;
    for (u32 i = 0; i < n && s[i]; i++) w += glyph_adv(f, (u8)s[i]);
    return w * (i32)GFX_FONT_SCALE;
}

i32 gfx_line_h_ex(font_size_t size) {
    return (i32)font_face_at((u32)size)->line_h * (i32)GFX_FONT_SCALE;
}

void gfx_str(i32 x, i32 y, const char *s, u32 fg, u32 bg) {
    gfx_str_ex(x, y, s, fg, bg, FONT_BODY);
}

void gfx_str_centered_ex(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg, font_size_t size) {
    gfx_str_ex(x + (w - gfx_str_width_ex(s, size)) / 2, y, s, fg, bg, size);
}

void gfx_str_centered(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg) {
    gfx_str_centered_ex(x, y, w, s, fg, bg, FONT_BODY);
}

void gfx_str_bg_none(i32 x, i32 y, const char *s, u32 fg) {
    gfx_str_ex(x, y, s, fg, COL_TRANSPARENT, FONT_BODY);
}

/* Two-level clipping. The window manager sets a BASE clip (a window's client
 * area) around each app's draw. App clips intersect with it, and clearing an
 * app clip restores the base instead of disabling clipping -- apps used to
 * gfx_set_clip/gfx_clear_clip for inner regions, which dropped the window
 * clip and let later text spill outside their window. */

/* Intersect the active clip with the frame clip (v0.10 partial frames). */
static void clip_apply_frame(void) {
    if (!fc_on) return;
    blit_box_t b;
    if (clip_active && blit_clip(clip_x, clip_y, clip_w, clip_h, fc_x, fc_y, fc_w, fc_h, 0x7FFFFFFF, 0x7FFFFFFF, &b)) {
        clip_x = b.x0; clip_y = b.y0; clip_w = b.x1 - b.x0; clip_h = b.y1 - b.y0;
    } else if (clip_active) {
        clip_w = 0; clip_h = 0;                                       /* disjoint: draw nothing */
    } else {
        clip_x = fc_x; clip_y = fc_y; clip_w = fc_w; clip_h = fc_h;
    }
    clip_active = true;
}

void gfx_set_clip(i32 x,i32 y,i32 w,i32 h){
    if (s_zoom.s) zbox(&x, &y, &w, &h);
    if (clip_base_active) {
        /* Coordinates may be negative: a window can hang over the screen's edge. */
        i32 x0 = x > cb_x ? x : cb_x, y0 = y > cb_y ? y : cb_y;
        i32 x1 = x + w < cb_x + cb_w ? x + w : cb_x + cb_w, y1 = y + h < cb_y + cb_h ? y + h : cb_y + cb_h;
        if (x0 < x1 && y0 < y1) {
            clip_x = x0; clip_y = y0; clip_w = x1 - x0; clip_h = y1 - y0;
        } else {
            clip_x = cb_x; clip_y = cb_y; clip_w = 0; clip_h = 0;     /* empty: draw nothing */
        }
    } else {
        clip_x = x; clip_y = y; clip_w = w; clip_h = h;
    }
    clip_active = true;
    clip_apply_frame();
}
void gfx_clear_clip(void){
    if (clip_base_active) { clip_x = cb_x; clip_y = cb_y; clip_w = cb_w; clip_h = cb_h; clip_active = true; }
    else clip_active = false;
    clip_apply_frame();
}
void gfx_set_clip_base(i32 x, i32 y, i32 w, i32 h){
    if (s_zoom.s) zbox(&x, &y, &w, &h);
    cb_x = x; cb_y = y; cb_w = w > 0 ? w : 0; cb_h = h > 0 ? h : 0;
    clip_base_active = true;
    gfx_clear_clip();
}
void gfx_clear_clip_base(void){ clip_base_active = false; clip_active = false; clip_apply_frame(); }

/* Start a partial frame clipped to r (clamped to the screen), or end it. */
void gfx_frame_clip_set(i32 x, i32 y, i32 w, i32 h) {
    blit_box_t b;
    if (!BACKBUFFER || gfx_direct_mode ||
        !blit_clip(x, y, w, h, 0, 0, (i32)SCREEN_W, (i32)SCREEN_H, (i32)SCREEN_W, (i32)SCREEN_H, &b)) return;
    fc_x = b.x0; fc_y = b.y0; fc_w = b.x1 - b.x0; fc_h = b.y1 - b.y0;
    fc_on = true;
    if (fc_n < FC_MAX) { fc_list[fc_n].x = fc_x; fc_list[fc_n].y = fc_y; fc_list[fc_n].w = fc_w; fc_list[fc_n].h = fc_h; fc_n++; }
    clip_base_active = false; clip_active = false;
    clip_apply_frame();
}
/* End a compose pass; the box stays listed for gfx_flip. */
void gfx_frame_clip_end_pass(void) {
    fc_on = false;
    clip_base_active = false; clip_active = false;
}
/* After the flip: back to whole-screen frames. */
void gfx_frame_clip_clear(void) {
    fc_on = false; fc_n = 0;
    clip_base_active = false; clip_active = false;
}

/* Read back the active clip rect. The image blitter resolves the clip once per
 * draw into a bounds box instead of testing it per pixel, which is the whole
 * difference between an affordable and an unaffordable full-screen wallpaper.
 * Returns false (and leaves *out untouched) when no clip is set. */
bool gfx_get_clip(rect_t *out){
    if (!clip_active) return false;
    if (out) { out->x = clip_x; out->y = clip_y; out->w = clip_w; out->h = clip_h; }
    if (out && s_zoom.s) {                   /* in the app's own units, and rather more than less */
        i64 z = s_zoom.s, x0 = (i64)(clip_x - s_zoom.ox) * 65536, y0 = (i64)(clip_y - s_zoom.oy) * 65536;
        i64 x1 = x0 + (i64)clip_w * 65536, y1 = y0 + (i64)clip_h * 65536;
        out->x = s_zoom.ox + (i32)(x0 >= 0 ? x0 / z : -((-x0 + z - 1) / z)); out->y = s_zoom.oy + (i32)(y0 >= 0 ? y0 / z : -((-y0 + z - 1) / z));
        out->w = s_zoom.ox + (i32)((x1 + z - 1) / z) - out->x; out->h = s_zoom.oy + (i32)((y1 + z - 1) / z) - out->y;
        if (!clip_w || !clip_h) out->w = out->h = 0;
    }
    return true;
}
static inline bool in_clip(i32 x,i32 y){ if(!clip_active) return true; return x>=clip_x&&x<clip_x+clip_w&&y>=clip_y&&y<clip_y+clip_h; }

static inline void put_px(i32 x, i32 y, u32 c){
    gfx_setpixel(x, y, c);
}

u32 gfx_getpixel(i32 x, i32 y){
    if (s_zoom.s) { i32 a = (zx(x) + zx(x + 1)) / 2, b = (zy(y) + zy(y + 1)) / 2; u32 c; ZOOMED(c = gfx_getpixel(a, b)); return c; }
    if (!g_target || !g_target->pixels || x < gfx_tx0() || y < gfx_ty0() || x >= gfx_tx1() || y >= gfx_ty1()) return 0;
    return *gfx_tpx(x, y);
}

void gfx_line(i32 x0, i32 y0, i32 x1, i32 y1, u32 c){
    if (s_zoom.s) {
        i32 t = zlen(1); x0 = zx(x0); y0 = zy(y0); x1 = zx(x1); y1 = zy(y1);
        bool flat = kabs(x1 - x0) > kabs(y1 - y0);
        for (i32 i = 0; i < t; i++) ZOOMED(gfx_line(x0 + (flat ? 0 : i), y0 + (flat ? i : 0), x1 + (flat ? 0 : i), y1 + (flat ? i : 0), c));
        return;
    }
    int dx=x1-x0<0?x0-x1:x1-x0, dy=y1-y0<0?y0-y1:y1-y0;
    int sx=x0<x1?1:-1, sy=y0<y1?1:-1, err=dx-dy;
    while(1){ put_px(x0,y0,c); if(x0==x1&&y0==y1) break;
        int e2=2*err; if(e2>-dy){err-=dy;x0+=sx;} if(e2<dx){err+=dx;y0+=sy;}
    }
}

void gfx_triangle_fill(i32 x0, i32 y0, i32 x1, i32 y1, i32 x2, i32 y2, u32 c){
    if (s_zoom.s) { x0 = zx(x0); y0 = zy(y0); x1 = zx(x1); y1 = zy(y1); x2 = zx(x2); y2 = zy(y2); ZOOMED(gfx_triangle_fill(x0, y0, x1, y1, x2, y2, c)); return; }
    if(y0>y1){i32 t=y0;y0=y1;y1=t;t=x0;x0=x1;x1=t;}
    if(y0>y2){i32 t=y0;y0=y2;y2=t;t=x0;x0=x2;x2=t;}
    if(y1>y2){i32 t=y1;y1=y2;y2=t;t=x1;x1=x2;x2=t;}
    for(i32 y=y0;y<=y2;y++){
        i32 xa,xb;
        if(y<=y1&&y0!=y1) xa=x0+(x1-x0)*(y-y0)/(y1-y0); else if(y2!=y1) xa=x1+(x2-x1)*(y-y1)/(y2-y1); else xa=x1;
        if(y2!=y0) xb=x0+(x2-x0)*(y-y0)/(y2-y0); else xb=x0;
        if(xa>xb){i32 t=xa;xa=xb;xb=t;}
        gfx_hline(xa,y,xb-xa+1,c);
    }
}

void gfx_gradient_rect(i32 x, i32 y, i32 w, i32 h, u32 top, u32 bot){
    if (s_zoom.s) { zbox(&x, &y, &w, &h); ZOOMED(gfx_gradient_rect(x, y, w, h, top, bot)); return; }
    for(i32 row=0;row<h;row++){
        u32 t=(u32)row*255/(u32)(h?h:1);
        u8 r=(u8)(((top>>16&0xff)*(255-t)+(bot>>16&0xff)*t)>>8);
        u8 g=(u8)(((top>>8&0xff)*(255-t)+(bot>>8&0xff)*t)>>8);
        u8 b=(u8)(((top&0xff)*(255-t)+(bot&0xff)*t)>>8);
        gfx_hline(x,y+row,w,((u32)r<<16)|((u32)g<<8)|b);
    }
}

void gfx_rect_rounded_outline(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c){
    if (w <= 0 || h <= 0) return;
    if (s_zoom.s) { i32 t = zlen(1); inspect_note(x, y, w, h); r = zlen(r); zbox(&x, &y, &w, &h); ZOOMED(ring(x, y, w, h, r, c, t)); return; }
    inspect_note(x, y, w, h);
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    const u8 *m = aa_mask(r, true);
    if (r <= 0 || !m) { gfx_rect_outline(x, y, w, h, c); return; }
    gfx_hline(x + r, y, w - 2 * r, c);
    gfx_hline(x + r, y + h - 1, w - 2 * r, c);
    gfx_vline(x, y + r, h - 2 * r, c);
    gfx_vline(x + w - 1, y + r, h - 2 * r, c);
    aa_corners(x, y, w, h, r, m, c, 255);
    gfx_dirty(x, y, w, h);
}

i32 gfx_str_width(const char *s){ return gfx_str_width_ex(s, FONT_BODY); }
void gfx_str_right(i32 x, i32 y, i32 w, const char *s, u32 fg, u32 bg){ i32 sw=gfx_str_width(s); gfx_str(x+w-sw,y,s,fg,bg); }
void gfx_str_clipped(i32 x, i32 y, i32 maxw, const char *s, u32 fg, u32 bg){
    i32 cw = (i32)font_face_at((u32)FONT_BODY)->advance * (i32)GFX_FONT_SCALE;
    if (cw <= 0) return;
    int maxchars = maxw / cw;
    i32 px = x;
    for(int i=0;s[i]&&i<maxchars;i++){ gfx_char(px,y,s[i],fg,bg); px+=cw; }
}

void gfx_bar(i32 x, i32 y, i32 w, i32 h, u32 bg, u32 fg, u32 pct){
    gfx_rect(x,y,w,h,bg); gfx_rect_outline(x,y,w,h,COL_BORDER);
    if(pct>100) pct=100; gfx_rect(x+1,y+1,(w-2)*pct/100,h-2,fg);
}

void gfx_draw_icon(app_id_t app, i32 x, i32 y, i32 size, u32 color) {
    i32 r = size / 2; i32 cx = x + r; i32 cy = y + r;
    switch (app) {
    case APP_TERMINAL:
        gfx_rect_rounded(x, y, size, size * 3/4, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size * 3/4, 4, color);
        gfx_str_ex(x+4, y+4, ">_", color, COL_TRANSPARENT, FONT_CAPTION);
        break;
    case APP_NOTES:
        gfx_rect_rounded(x, y, size * 7/8, size, 2, COL_YELLOW);
        gfx_rect(x, y, size * 7/8, size/6, COL_ORANGE);
        for (int l=0; l<4; l++) gfx_hline(x+4, y + size/4 + l*size/6, size/2, COL_SURFACE);
        break;
    case APP_FILES:
        gfx_rect_rounded(x, y + size/4, size, size * 3/4, 3, color);
        gfx_rect_rounded(x, y + size/8, size/2, size/4, 2, color);
        gfx_rect(x + 2, y + size/3, size/3, size/6, COL_SURFACE2);
        break;
    case APP_SYSMON:
        gfx_rect_rounded(x, y, size, size * 3/4, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size * 3/4, 4, color);
        for (int b=0; b<5; b++) { i32 bh = size/4 + (b*5) % (size/2); gfx_rect(x + 4 + b*size/6, y + size*2/3 - bh, size/8, bh, color); }
        break;
    case APP_SETTINGS:
        gfx_circle_fill(cx, cy, size/2, COL_SURFACE2);
        gfx_circle(cx, cy, size/2, color);
        gfx_circle_fill(cx, cy, size/5, color);
        break;
    case APP_BROWSER:
        gfx_rect_rounded(x, y, size, size * 3/4, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size * 3/4, 4, color);
        gfx_rect(x, y, size, size/5, COL_SURFACE3);
        gfx_circle_fill(x + size/10, y + size/10, 2, COL_RED);
        break;
    case APP_PAINT:
        gfx_circle_fill(cx, cy, size/2, COL_WHITE);
        gfx_circle_fill(cx - size/4, cy - size/4, size/4, COL_RED);
        gfx_circle_fill(cx + size/4, cy, size/5, COL_YELLOW);
        gfx_circle_fill(cx, cy + size/4, size/6, COL_PRIMARY);
        break;
    case APP_PHOTOS:
        gfx_rect_rounded(x, y, size, size * 3/4 + size/8, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size * 3/4 + size/8, 4, color);
        gfx_circle_fill(x + size*3/4, y + size/4, size/9 + 1, COL_YELLOW);
        gfx_triangle_fill(x + size/8, y + size*3/4, x + size*3/8, y + size/3, x + size*5/8, y + size*3/4, COL_GREEN);
        break;
    case APP_TIMELINE:
        gfx_circle_fill(cx, cy, size/2, COL_SURFACE2);
        gfx_circle(cx, cy, size/2, color);
        gfx_line(cx, cy, cx, cy - size/3, color);
        gfx_line(cx, cy, cx + size/4, cy + size/8, COL_PRIMARY);
        break;
    case APP_THEMESTUDIO:
        gfx_rect_rounded(x, y, size, size, 4, COL_SURFACE2);
        gfx_circle_fill(x + size/3, y + size/3, size/6, COL_RED);
        gfx_circle_fill(x + size*2/3, y + size/3, size/6, COL_YELLOW);
        gfx_circle_fill(x + size/3, y + size*2/3, size/6, COL_GREEN);
        gfx_circle_fill(x + size*2/3, y + size*2/3, size/6, COL_PRIMARY);
        break;
    case APP_CALC:
        gfx_rect_rounded(x, y, size, size, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size, 4, color);
        gfx_rect(x + 4, y + 4, size - 8, size/4, COL_SURFACE3);
        gfx_circle_fill(x + size/3, y + size/2 + 2, 2, color);
        gfx_circle_fill(x + size*2/3, y + size/2 + 2, 2, color);
        gfx_circle_fill(x + size/3, y + size*3/4 + 2, 2, color);
        gfx_circle_fill(x + size*2/3, y + size*3/4 + 2, 2, color);
        break;
    case APP_NETMON:
        gfx_rect_rounded(x, y, size, size * 3/4, 4, COL_SURFACE2);
        gfx_rect_rounded_outline(x, y, size, size * 3/4, 4, color);
        gfx_line(x + 4, y + size/2, x + size/3, y + size/4, COL_GREEN);
        gfx_line(x + size/3, y + size/4, x + size*2/3, y + size/2, COL_GREEN);
        gfx_line(x + size*2/3, y + size/2, x + size - 4, y + size/8, COL_GREEN);
        break;
    case APP_CLOCK:
        gfx_circle_fill(cx, cy, size/2, COL_SURFACE2);
        gfx_circle(cx, cy, size/2, color);
        gfx_line(cx, cy, cx, cy - size/3, color);
        gfx_line(cx, cy, cx + size/4, cy + size/4, COL_ACCENT);
        break;
    case APP_USERS:
        gfx_circle_fill(cx, cy - size/6, size/4, COL_SURFACE2);
        gfx_circle(cx, cy - size/6, size/4, color);
        gfx_circle_fill(cx, cy + size/3, size/2, COL_SURFACE2);
        gfx_circle(cx, cy + size/3, size/2, color);
        break;
    default:
        gfx_circle_fill(cx, cy, size/2, COL_DIM);
        gfx_circle_fill(cx, cy, size/3, COL_SURFACE);
        break;
    }
    gfx_dirty(x, y, size, size);
}

void button_draw(const button_t *b){
    i32 x = b->rect.x, y = b->rect.y, w = b->rect.w, h = b->rect.h;
    u32 base = b->bg ? b->bg : COL_SURFACE2;
    u32 bg_col, border;
    if (b->pressed) { bg_col = g_theme->selection; border = COL_PRIMARY; }
    else if (b->active && b->bg) { bg_col = base; border = COL_PRIMARY; }
    else if (b->hover) { bg_col = COL_HOVER; border = COL_ACCENT; }
    else if (b->active) { bg_col = g_theme->surface3; border = COL_PRIMARY; }
    else { bg_col = base; border = COL_BORDER; }
    /* Hover glow: a faint accent halo bleeding out behind the button so it
     * lifts toward the cursor. Drawn first, under the body. */
    if (b->hover && !b->pressed)
        gfx_rect_rounded_blend(x - 2, y - 2, w + 4, h + 4, CDL_R_BUTTON + 2, COL_ACCENT, 34);
    gfx_rect_rounded(x, y, w, h, CDL_R_BUTTON, bg_col);
    gfx_rect_blend(x + 1, y + 1, w - 2, h / 3, COL_WHITE, b->hover ? 12 : 5);
    /* Press feedback: a quick inset darken so a click reads as a push. */
    if (b->pressed)
        gfx_rect_rounded_blend(x, y, w, h, CDL_R_BUTTON, COL_BLACK, 42);
    gfx_rect_rounded_outline(x, y, w, h, CDL_R_BUTTON, border);
    if (b->active && !b->bg) gfx_rect_rounded(x + 8, y + h - 3, w - 16, 2, 1, COL_PRIMARY);
    i32 ty = y + (h - (i32)(FONT_H * GFX_FONT_SCALE)) / 2;
    u32 fg = b->fg ? b->fg : COL_TEXT;
    gfx_set_clip(x + 5, y + 2, w - 10, h - 4);
    gfx_str_centered(x, ty, w, b->label, fg, COL_TRANSPARENT);
    gfx_clear_clip();
}
bool button_hit(const button_t *b,i32 mx,i32 my){ return rect_contains(b->rect,mx,my); }
void button_update(button_t *b, const mouse_t *m){ if (!b || !m) return; b->hover = button_hit(b, m->x, m->y); if (!m->left) b->pressed = false; if (b->hover && m->left_clicked) b->pressed = true; }
bool button_take_click(button_t *b, const mouse_t *m){ button_update(b, m); return b && m && b->hover && m->left_clicked; }

void textinput_draw(const textinput_t *t){
    u32 bg = t->focused ? COL_INPUT_BG : g_theme->surface2;
    u32 border_col = t->focused ? COL_PRIMARY : (t->hover ? COL_ACCENT : COL_BORDER);
    i32 x = t->rect.x, y = t->rect.y, w = t->rect.w, h = t->rect.h;
    /* Focused fields get the same accent halo as a hovered button. */
    if (t->focused)
        gfx_rect_rounded_blend(x - 2, y - 2, w + 4, h + 4, CDL_R_INPUT + 2, COL_PRIMARY, 30);
    gfx_rect_rounded(x, y, w, h, CDL_R_INPUT, bg);
    if (t->focused) gfx_rect_blend(x + 1, y + 1, w - 2, h / 3, COL_WHITE, 8);
    gfx_rect_rounded_outline(x, y, w, h, CDL_R_INPUT, border_col);
    i32 pad = 10;
    i32 ty  = y + (h - (i32)(FONT_H * GFX_FONT_SCALE)) / 2;
    if (t->focused && t->anchor != t->cursor && t->anchor <= t->len && t->cursor <= t->len) {
        u32 a = t->anchor < t->cursor ? t->anchor : t->cursor, b = t->anchor < t->cursor ? t->cursor : t->anchor;
        gfx_rect_blend(x + pad + gfx_str_width_n(t->buf, a, FONT_BODY), ty - 1,
                       gfx_str_width_n(t->buf + a, b - a, FONT_BODY), (i32)(FONT_H * GFX_FONT_SCALE) + 2, g_theme->accent, 70);
    }
    if (t->len > 0) { gfx_str_clipped(x + pad, ty, w - pad * 2, t->buf, COL_TEXT, COL_TRANSPARENT); }
    else { gfx_str_clipped(x + pad, ty, w - pad * 2, t->placeholder, COL_MUTED, COL_TRANSPARENT); }
    if (t->focused) { i32 cx = x + pad + gfx_str_width_n(t->buf, t->cursor, FONT_BODY); gfx_vline(cx, y + 4, h - 8, COL_ACCENT); }
}

/* Single-line editing through the shared engine (no undo history here). */
void textinput_key(textinput_t *t,char c){
    tedit_t e = field_tedit(t->buf, TEXTINPUT_MAX, t->cursor, t->anchor, NULL);
    tedit_key(&e, c, te_mods());
    field_tedit_store(&e, &t->cursor, &t->anchor);
    t->len = e.len;
}
void textinput_handle_mouse(textinput_t *t, const mouse_t *m){ if (!t || !m || !m->left_clicked) return; t->focused = rect_contains(t->rect, m->x, m->y); t->hover = t->focused; }

void gfx_blit(gfx_buffer_t *src, i32 dx, i32 dy) {
    if (!src || !src->pixels || !g_target) return;
    i32 sw = (i32)src->w;
    i32 sh = (i32)src->h;
    for (i32 y = 0; y < sh; y++) {
        i32 sy = dy + y;
        if (sy < gfx_ty0() || sy >= gfx_ty1()) continue;
        for (i32 x = 0; x < sw; x++) {
            i32 sx = dx + x;
            if (sx < gfx_tx0() || sx >= gfx_tx1()) continue;
            u32 col = src->pixels[y * (src->pitch / 4) + x];
            if (col == 0xFFFFFFFF || !in_clip(sx, sy)) continue;
            *gfx_tpx(sx, sy) = col;
        }
    }
}

/* Blend `color` through an 8-bit coverage mask (w*h, row-major) at (x,y).
 * Honours the clip rect; used by the UI kit's glyph cache. */
void gfx_blend_mask(i32 x, i32 y, const u8 *mask, i32 w, i32 h, u32 color) {
    if (!mask || w <= 0 || h <= 0) return;
    if (s_zoom.s) { i32 dx = zx(x), dy = zy(y); mask_scaled(dx, dy, zx(x + w) - dx, zy(y + h) - dy, mask, w, h, color); return; }
    for (i32 r = 0; r < h; r++) {
        const u8 *row = mask + (u32)r * (u32)w;
        for (i32 c = 0; c < w; c++)
            if (row[c]) gfx_setpixel_blend(x + c, y + r, color, row[c]);
    }
    gfx_dirty(x, y, w, h);
}

/* Blend an ARGB image (alpha = coverage, colour not premultiplied) at (x,y).
 * Honours the clip rect; used for the UI kit's anti-aliased app icons. */
void gfx_blend_argb(i32 x, i32 y, const u32 *src, i32 w, i32 h) {
    if (!src || !g_target || !g_target->pixels || w <= 0 || h <= 0) return;
    if (s_zoom.s) { gfx_blend_argb_box(x, y, w, h, src, w, h); return; }
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    for (i32 r = y0; r < y1; r++) {
        const u32 *row = src + (size_t)(u32)(r - y) * (u32)w + (u32)(x0 - x);
        u32 *d = gfx_tpx(x0, r);
        for (i32 c = 0; c < x1 - x0; c++) {
            u32 a = row[c] >> 24;
            if (a) d[c] = color_blend(d[c], row[c] & 0xFFFFFFu, (u8)a);
        }
    }
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

static inline u32 over_premul(u32 d, u32 s) {
    u32 a = 255u - (s >> 24);
    if (!a) return s & 0xFFFFFFu;
    u32 rb = (d & 0xFF00FFu) * a + (1u << 23 | 1u << 7), g = (d & 0x00FF00u) * a + 0x8000u;
    rb = ((rb + ((rb >> 8) & 0xFF00FFu)) >> 8) & 0xFF00FFu; g = ((g + ((g >> 8) & 0x00FF00u)) >> 8) & 0x00FF00u;
    u32 r = (s >> 16 & 255u) + (rb >> 16), gg = (s >> 8 & 255u) + (g >> 8), b = (s & 255u) + (rb & 255u);
    return (r > 255 ? 255 : r) << 16 | (gg > 255 ? 255 : gg) << 8 | (b > 255 ? 255 : b);
}
static inline u32 mix_px(u32 p, u32 q, u32 t) {              /* all four channels, t of 256 */
    u32 a = ((p & 0xFF00FFu) * (256u - t) + (q & 0xFF00FFu) * t) >> 8 & 0xFF00FFu;
    u32 b = ((p >> 8 & 0xFF00FFu) * (256u - t) + (q >> 8 & 0xFF00FFu) * t) & 0xFF00FF00u;
    return a | b;
}
/* src (alpha = coverage), sw x sh, over the box. */
void gfx_blend_argb_box(i32 x, i32 y, i32 w, i32 h, const u32 *src, i32 sw, i32 sh) {
    if (!src || !g_target || !g_target->pixels || sw <= 0 || sh <= 0) return;
    if (s_zoom.s) zbox(&x, &y, &w, &h);
    if (w <= 0 || h <= 0) return;
    if (w == sw && h == sh) { ZOOMED(gfx_blend_argb(x, y, src, w, h)); return; }
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    u32 du = (u32)(((u64)(u32)sw << 16) / (u32)w), dv = (u32)(((u64)(u32)sh << 16) / (u32)h);
    for (i32 r = y0; r < y1; r++) {
        i64 v = (i64)(r - y) * dv + dv / 2 - 32768; if (v < 0) v = 0;
        i32 v0 = (i32)(v >> 16), v1 = v0 + 1 < sh ? v0 + 1 : v0; u32 fv = (u32)(v >> 8 & 255);
        const u32 *a = src + (size_t)v0 * (u32)sw, *b = src + (size_t)v1 * (u32)sw;
        u32 *d = gfx_tpx(x0, r);
        for (i32 c = 0; c < x1 - x0; c++) {
            i64 u = (i64)(x0 - x + c) * du + du / 2 - 32768; if (u < 0) u = 0;
            i32 u0 = (i32)(u >> 16), u1 = u0 + 1 < sw ? u0 + 1 : u0; u32 fu = (u32)(u >> 8 & 255);
            const u32 p[4] = { a[u0], a[u1], b[u0], b[u1] }, k[4] = { (256 - fu) * (256 - fv), fu * (256 - fv), (256 - fu) * fv, fu * fv };
            u32 al = 0, rr = 0, gg = 0, bb = 0;              /* each colour counts as much as it covers */
            for (u32 i = 0; i < 4; i++) { u32 q = (p[i] >> 24) * (k[i] >> 8); al += q; rr += (p[i] >> 16 & 255) * (q >> 4); gg += (p[i] >> 8 & 255) * (q >> 4); bb += (p[i] & 255) * (q >> 4); }
            u32 n = 0; for (u32 i = 0; i < 4; i++) n += (p[i] >> 24) * (k[i] >> 8) >> 4;
            if (!n) continue;
            al = (al + 128) >> 8;
            d[c] = color_blend(d[c], rr / n << 16 | gg / n << 8 | bb / n, (u8)(al > 255 ? 255 : al));
        }
    }
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}
typedef struct { i32 x, y, x0, x1; const u32 *src; i32 sw, sh; u32 stride, du, dv; bool plain, opaque; } premul_t;
static void premul_rows(void *p, i32 y0, i32 y1) {
    const premul_t *t = p; const u32 *src = t->src; const u32 stride = t->stride; const i32 n = t->x1 - t->x0;
    for (i32 r = y0; r < y1; r++) {
        u32 *d = gfx_tpx(t->x0, r);
        if (t->plain) {
            const u32 *s = src + (size_t)(u32)(r - t->y) * stride + (u32)(t->x0 - t->x);
            if (t->opaque) { kmemcpy(d, s, (size_t)n * 4u); continue; }
            for (i32 c = 0; c < n; c++) if (s[c]) d[c] = over_premul(d[c], s[c]);
            continue;
        }
        i64 v = (i64)(r - t->y) * t->dv + t->dv / 2 - 32768; if (v < 0) v = 0;      /* pixel middles line up */
        u32 v0 = (u32)(v >> 16), v1 = v0 + 1 < (u32)t->sh ? v0 + 1 : v0, fv = (u32)(v >> 8 & 255);
        const u32 *a = src + (size_t)v0 * stride, *b = src + (size_t)v1 * stride;
        for (i32 c = 0; c < n; c++) {
            i64 u = (i64)(t->x0 - t->x + c) * t->du + t->du / 2 - 32768; if (u < 0) u = 0;
            u32 u0 = (u32)(u >> 16), u1 = u0 + 1 < (u32)t->sw ? u0 + 1 : u0, fu = (u32)(u >> 8 & 255);
            u32 q = mix_px(mix_px(a[u0], a[u1], fu), mix_px(b[u0], b[u1], fu), fv);
            d[c] = t->opaque ? q & 0xFFFFFFu : over_premul(d[c], q);
        }
    }
}
void gfx_blend_premul(i32 x, i32 y, i32 dw, i32 dh, const u32 *src, i32 sw, i32 sh, u32 stride, bool opaque) {
    if (!src || !g_target || !g_target->pixels || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    if (s_zoom.s) {
        zbox(&x, &y, &dw, &dh);
        if (kabs(dw - sw) <= 1 && kabs(dh - sh) <= 1) { dw = sw; dh = sh; }      /* the picture was made for this place */
        ZOOMED(gfx_blend_premul(x, y, dw, dh, src, sw, sh, stride, opaque));
        return;
    }
    i32 x0 = x, y0 = y, x1 = x + dw, y1 = y + dh;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    bool plain = dw == sw && dh == sh;
    premul_t t = { x, y, x0, x1, src, sw, sh, stride, (u32)(((u64)(u32)sw << 16) / (u32)dw), (u32)(((u64)(u32)sh << 16) / (u32)dh), plain, opaque };
    par_rows(y0, y1, plain && opaque ? (x1 - x0) / 4 : plain ? x1 - x0 : 3 * (x1 - x0), premul_rows, &t);
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

/* Blend an opaque RGB image over the target at a global alpha (0..255). Used
 * to fade a prepared backdrop in or out without rebuilding it. */
void gfx_blend_image(i32 x, i32 y, const u32 *src, i32 w, i32 h, u8 alpha) {
    if (!src || !g_target || !g_target->pixels || w <= 0 || h <= 0 || alpha == 0) return;
    if (s_zoom.s) { i32 cx = (zx(x) + zx(x + w)) / 2, cy = (zy(y) + zy(y + h)) / 2; u32 z = s_zoom.s; ZOOMED(gfx_blit_argb_scaled(cx, cy, src, w, h, z, alpha)); return; }
    i32 x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    for (i32 r = y0; r < y1; r++) {
        const u32 *s = src + (u32)(r - y) * (u32)w + (u32)(x0 - x);
        u32 *d = gfx_tpx(x0, r);
        if (alpha >= 250) { kmemcpy(d, s, (size_t)(x1 - x0) * 4u); continue; }
        for (i32 c = 0; c < x1 - x0; c++) d[c] = color_blend(d[c], s[c], alpha);
    }
    gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

/* Draw an ARGB sprite scaled about its centre, which lands at (cx, cy).
 * scale is Q16 (65536 = 1:1), nearest-neighbour; every pixel's own alpha is
 * multiplied by the global alpha. For short zoom animations. */
void gfx_blit_argb_scaled(i32 cx, i32 cy, const u32 *src, i32 w, i32 h, u32 scale, u8 alpha) {
    if (!src || !g_target || !g_target->pixels || w <= 0 || h <= 0 || scale < 1024 || alpha == 0) return;
    if (s_zoom.s) { cx = zx(cx); cy = zy(cy); scale = (u32)(((u64)scale * s_zoom.s) >> 16); ZOOMED(gfx_blit_argb_scaled(cx, cy, src, w, h, scale, alpha)); return; }
    i32 dw = (i32)(((i64)w * scale) >> 16), dh = (i32)(((i64)h * scale) >> 16);
    if (dw <= 0 || dh <= 0) return;
    i32 dx = cx - dw / 2, dy = cy - dh / 2;
    i32 x0 = dx, y0 = dy, x1 = dx + dw, y1 = dy + dh;
    if (!target_cut(&x0, &y0, &x1, &y1)) return;
    u32 inv = (u32)(((u64)1 << 32) / scale);          /* Q16 source step per dest pixel */
    for (i32 r = y0; r < y1; r++) {
        i32 sy = (i32)(((u64)(u32)(r - dy) * inv) >> 16);
        if (sy >= h) sy = h - 1;
        const u32 *srow = src + (u32)sy * (u32)w;
        u32 *d = gfx_tpx(x0, r);
        u64 sxq = (u64)(u32)(x0 - dx) * inv;
        for (i32 c = x0; c < x1; c++, sxq += inv) {
            i32 sx = (i32)(sxq >> 16);
            if (sx >= w) sx = w - 1;
            u32 p = srow[sx], a = p >> 24;
            if (!a) continue;
            a = a * alpha / 255u;
            d[c - x0] = color_blend(d[c - x0], p & 0xFFFFFFu, (u8)a);
        }
    }
    if (x1 > x0 && y1 > y0) gfx_dirty(x0, y0, x1 - x0, y1 - y0);
}

/* Rotate the hue of everything on the back buffer (used to tint each desktop's wallpaper). */
void gfx_hue_rotate_screen(u32 degrees) {
    if (!BACKBUFFER || degrees % 360 == 0) return;
    if (fc_on) {
        for (i32 r = fc_y; r < fc_y + fc_h; r++)
            hue_rotate_px(BACKBUFFER + (u32)r * SCREEN_W + (u32)fc_x, (u32)fc_w, degrees);
        return;
    }
    hue_rotate_px(BACKBUFFER, (u32)(SCREEN_W * SCREEN_H), degrees);
}

/* Night light: warm the finished frame, inside the frame's box on a partial
 * frame (the rest of the back buffer was warmed when it was drawn). */
void gfx_nightlight_px(u32 *px, u32 n, u32 strength) { nl_tint(px, n, strength); }
static void warm_rows(void *p, i32 y0, i32 y1) { const fill_t *f = p; for (i32 y = y0; y < y1; y++) nl_tint(BACKBUFFER + (u32)y * SCREEN_W + (u32)f->x, (u32)f->w, f->a); }
void gfx_nightlight_pass(u32 strength) {
    if (!BACKBUFFER || gfx_direct_mode) return;
    i32 x0 = fc_on ? fc_x : 0, y0 = fc_on ? fc_y : 0;
    i32 w = fc_on ? fc_w : (i32)SCREEN_W, h = fc_on ? fc_h : (i32)SCREEN_H;
    fill_t f = { x0, w, 0, strength };
    par_rows(y0, y0 + h, w, warm_rows, &f);
    if (!fc_on) dirty_full = true;
}
