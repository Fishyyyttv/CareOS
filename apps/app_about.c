/* CareOS -- apps/app_about.c -- About this computer (CareOS Next)
 *
 * The mark, the name, and one group of facts read from the running system:
 * who is signed in, the display mode, how the screen is presented, memory,
 * the network link, the sound device and how long the machine has been up.
 * Nothing here is a fixed string about hardware the kernel did not detect. */
#include "apps_common.h"
#include "version.h"
#include "ui.h"
#include "tokens.h"
#include "mixer.h"

void app_about_init(window_t *w) { (void)w; }

static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

void app_about_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    u32 body = g_theme->window_body;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, body);

    i32 pad = 22, x = cr.x + pad, cw = cr.w - 2 * pad, y = cr.y + 22;
    if (cw < 160) return;

    /* Mark, name, version. */
    ui_care_logo(x, y, 52);
    gfx_str_role(x + 52 + 14, y + 2, "CareOS", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    gfx_str_role_fit(x + 52 + 14, y + 2 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 2, cw - 66,
                     "Version " CAREOS_VERSION " \"" CAREOS_CODENAME "\", " CAREOS_ARCH, g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += 52 + 18;

    /* Facts, all read live. */
    char user[40], disp[40], mem[40], net[40], up[32];
    const char *name = user_current_name();
    ksprintf(user, "%s%s", (name && name[0]) ? name : "Guest", user_is_root() ? " (administrator)" : "");
    ksprintf(disp, "%u x %u, 32-bit colour", SCREEN_W, SCREEN_H);
    ksprintf(mem, "%u MB in use of %u MB", (u32)(kmem_used() >> 20), (u32)(kheap_size() >> 20));
    if (net_is_up()) {
        u32 ip = net_get_ip();
        ksprintf(net, "Wired, %u.%u.%u.%u", (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
    } else kstrcpy(net, "Not connected");
    u32 s = timer_ms() / 1000u;
    if (s >= 3600) ksprintf(up, "%u hr %u min", s / 3600u, (s / 60u) % 60u); else ksprintf(up, "%u min %u s", s / 60u, s % 60u);
    const char *present = gfx_vgpu_present && vgpu_active() ? "VirtIO-GPU, host transfers" : gfx_gmr_present ? "VMSVGA, GMR blits" : gfx_gpu_present ? "VMSVGA" : "Linear framebuffer (software)";
    const char *rows[][2] = {
        { "Signed in as", user }, { "Display", disp }, { "Graphics", present }, { "Memory", mem },
        { "Network", net }, { "Sound", mixer_has_backend() ? mixer_backend_name() : "PC speaker only" },
        { "Flows", NULL }, { "Up for", up },
    };
    char flows[24]; ksprintf(flows, "%u, %s in front", wm_desktop_count(), wm_desktop_name(g_current_desktop));
    rows[6][1] = flows;
    i32 nr = (i32)(sizeof rows / sizeof rows[0]), rh = 40;
    i32 fit = (cr.y + cr.h - 14 - y) / rh;
    if (fit < nr) nr = fit;
    if (nr <= 0) return;
    ui_group(rect_make(x, y, cw, nr * rh), body);
    for (i32 i = 0; i < nr; i++) {
        i32 ry = y + i * rh;
        if (i) gfx_hline(x + 1, ry, cw - 2, tk_hair(body));
        gfx_str_role(x + 14, gfx_role_label_y(ry, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), rows[i][0], g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 lw = gfx_str_role_width(rows[i][0], FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 vw = gfx_str_role_width(rows[i][1], FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 room = cw - 28 - lw - 16;
        if (vw > room) vw = room;
        gfx_str_role_fit(x + cw - 14 - vw, gfx_role_label_y(ry, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), room, rows[i][1], g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
}
