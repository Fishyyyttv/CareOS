/* gui/session/boot.c -- the boot splash (CareOS Next).
 *
 * Near-black ground, the beating mark, "CareOS" and one progress line.
 * Progress is real: each step is work the desktop needs before the login
 * screen -- rendering the wallpaper, rasterising the app icons, checking the
 * network -- so the bar moves as that work completes. */
#include "kernel.h"
#include "session/session.h"
#include "glass.h"
#include "spring.h"

#define BOOT_BG  0x07090Fu
#define BOOT_INK 0xE8EAF1u
#define BOOT_AC  0xFF8562u          /* the Care accent: nobody has signed in, so no Flow yet */
#define BOOT_AC_INK 0x2E1108u

/* 0..256 heartbeat: 1.0 -> 1.07 -> 1.0 over 1.6 s, eased in and out. */
static u32 beat(u32 ms) {
    u32 p = ms % 1600u, t = p < 800u ? p * 256u / 800u : (1600u - p) * 256u / 800u;
    return t * t * (768u - 2u * t) / 65536u;        /* smoothstep */
}

static void frame(u32 done, u32 steps, const char *status) {
    (void)status;
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    gfx_clear(BOOT_BG);

    i32 logo = 72, gap = 22;
    i32 title_h = gfx_role_line_h(FONT_ROLE_DISPLAY, 2);
    i32 total = logo + gap + title_h + gap + 3;
    i32 y = (sh - total) / 2;

    /* The mark beats about its centre. */
    i32 size = logo + (i32)(beat(timer_ms()) * 5u / 256u);
    i32 lx = sw / 2 - size / 2, ly = y + logo / 2 - size / 2, r = size / 2, hs = size * 13 / 20;
    gfx_circle_fill(lx + r, ly + r, r, BOOT_AC);
    ui_glyph(UI_GLYPH_HEART, lx + (size - hs) / 2, ly + (size - hs) / 2 + 1, hs, BOOT_AC_INK);
    y += logo + gap;

    i32 tw = gfx_str_role_width("CareOS", FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    gfx_str_role(sw / 2 - tw / 2, y, "CareOS", BOOT_INK, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    y += title_h + gap;

    /* One progress line. It follows the real start-up work. */
    i32 bx = sw / 2 - 90;
    gfx_rect_rounded(bx, y, 180, 3, 1, 0x24272Eu);          /* white 12 % on the ground */
    i32 fill = steps ? (i32)(180u * done / steps) : 180;
    if (fill < 11) fill = 11;
    gfx_rect_rounded(bx, y, fill, 3, 1, BOOT_AC);
    gfx_flip();
}

/* ---- The real start-up work ------------------------------------------------- */
static void with_offscreen(void (*fn)(void)) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    u32 *tmp = (u32 *)kmalloc((size_t)sw * (size_t)sh * 4u);
    if (!tmp) { fn(); return; }
    gfx_buffer_t off = { tmp, (u32)sw, (u32)sh, (u32)sw * 4u };
    gfx_buffer_t *prev = g_target;
    gfx_set_target(&off);
    fn();
    gfx_set_target(prev);
    kfree(tmp);
}

static void work_wallpaper(void) { gui_wallpaper_draw(); }   /* fills the render cache */

static void work_icons(void) {
    static const app_id_t APPS[] = { APP_TERMINAL, APP_FILES, APP_BROWSER, APP_NOTES, APP_EDITOR,
                                     APP_PKGMGR, APP_SETTINGS };
    ui_app_icon(UI_ICON_LAUNCHER, 0, 0, 52);
    for (u32 i = 0; i < sizeof(APPS) / sizeof(APPS[0]); i++) {
        ui_app_icon(ui_icon_for_app(APPS[i]), 0, 0, 52);
        ui_app_icon(ui_icon_for_app(APPS[i]), 0, 0, 76);
    }
}

void session_boot(bool fast) {
    const u32 STEPS = 4;
    frame(0, STEPS, "Preparing your desktop...");
    with_offscreen(work_wallpaper);
    frame(1, STEPS, "Loading your apps...");
    with_offscreen(work_icons);
    frame(2, STEPS, "Checking the network...");
    bool up = net_is_up();
    frame(3, STEPS, up ? "Connected to the network" : "No network yet");
    if (!fast) timer_wait(300);
    /* Done: let the heart beat for a moment so the splash reads, not flashes. */
    u32 t0 = timer_ms();
    do {
        frame(STEPS, STEPS, "Waking things up...");
        __asm__ volatile("sti; hlt");
    } while (!fast && (u32)(timer_ms() - t0) < 900u);
}
