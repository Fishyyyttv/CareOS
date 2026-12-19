/* CareOS v9 -- apps/app_netmon.c -- Network Monitor */
#include "apps_common.h"
#include "netrate.h"
#include "ui.h"
#include "tokens.h"

void app_netmon_tick(window_t *w){
    /* Real throughput from the NIC byte counters, sampled per window. It used
     * to plot timer_ms() % 80 -- a fake graph. */
    u32 pos = w->scroll % 60;
    u32 rx, tx, now = timer_ms();
    net_get_counters(&rx, &tx);
    if (w->netmon_ms == 0) { w->netmon_rx = rx; w->netmon_tx = tx; w->netmon_ms = now; }
    u32 dt = now - w->netmon_ms;
    w->text_buf[pos]  = (char)net_rate_cap8(net_rate_kbs(w->netmon_rx, rx, dt));   /* rx_hist */
    w->input_buf[pos] = (char)net_rate_cap8(net_rate_kbs(w->netmon_tx, tx, dt));   /* tx_hist */
    w->netmon_rx = rx; w->netmon_tx = tx; w->netmon_ms = now;
    w->scroll++;
}

static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

/* One throughput card: label, the current and peak rate, and the last minute
 * as a line over a soft fill. hist is a 60-sample ring of KB/s capped at 255. */
static void rate_card(rect_t r, const char *label, const char *hist, u32 head) {
    u32 body = g_theme->window_body;
    ui_group(r, body);
    u32 peak = 0, cur = (u8)hist[(head + 59) % 60];
    for (int i = 0; i < 60; i++) { u32 v = (u8)hist[i]; if (v > peak) peak = v; }
    ui_label(r.x + 14, r.y + 14, label);
    char v[24];
    ksprintf(v, "%u KB/s", cur);
    gfx_str_role(r.x + 14, r.y + 14 + lh(0) + 6, v, g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    ksprintf(v, "Peak %u KB/s", peak);
    gfx_str_role(r.x + r.w - 14 - gfx_str_role_width(v, FONT_ROLE_UI, 0, FONT_W_REGULAR), r.y + 14, v, g_theme->tx3,
                 FONT_ROLE_UI, 0, FONT_W_REGULAR);
    i32 gx = r.x + 14, gw = r.w - 28;
    i32 gy = r.y + 14 + lh(0) + 6 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 10, gh = r.y + r.h - 14 - gy;
    if (gh < 24 || gw < 60) return;
    /* The scale follows the peak, so a quiet link still draws a readable line. */
    u32 top = peak < 8 ? 8 : peak + peak / 4;
    gfx_hline(gx, gy + gh, gw, tk_hair(body));
    gfx_hline(gx, gy + gh / 2, gw, tk_hair(body));
    gfx_set_clip(gx, gy, gw, gh + 1);
    for (int i = 1; i < 60; i++) {
        u32 v1 = (u8)hist[(head + (u32)i - 1) % 60], v2 = (u8)hist[(head + (u32)i) % 60];
        i32 x1 = gx + (i - 1) * gw / 59, x2 = gx + i * gw / 59;
        i32 y1 = gy + gh - (i32)(v1 * (u32)gh / top), y2 = gy + gh - (i32)(v2 * (u32)gh / top);
        i32 ytop = y1 < y2 ? y1 : y2;
        if (gy + gh - ytop > 0) gfx_rect_blend(x1, ytop, x2 - x1, gy + gh - ytop, g_theme->ac, 30);
        gfx_line(x1, y1, x2, y2, g_theme->ac);
        gfx_line(x1, y1 + 1, x2, y2 + 1, g_theme->ac);
    }
    gfx_clear_clip();
}

/* CareOS Next: the link's state in one group, then Download and Upload. All of
 * it comes from the network stack: link, address, the NIC's byte counters. */
void app_netmon_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    u32 body = g_theme->window_body;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, body);
    i32 pad = 14, x = cr.x + pad, cw = cr.w - 2 * pad, y = cr.y + pad;
    if (cw < 160) return;

    bool up = net_is_up();
    char ip_s[24];
    if (up) { u32 ip = net_get_ip(); ksprintf(ip_s, "%u.%u.%u.%u", (ip >> 24) & 0xff, (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff); }
    else kstrcpy(ip_s, "None");
    const char *rows[2][2] = { { "Wired network", up ? "Connected" : "Not connected" }, { "Address", ip_s } };
    ui_group(rect_make(x, y, cw, 2 * 40), body);
    for (i32 i = 0; i < 2; i++) {
        i32 ry = y + i * 40;
        if (i) gfx_hline(x + 1, ry, cw - 2, tk_hair(body));
        gfx_str_role(x + 14, gfx_role_label_y(ry, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), rows[i][0], g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 vw = gfx_str_role_width(rows[i][1], FONT_ROLE_UI, 1, FONT_W_BOLD);
        u32 col = i == 0 ? (up ? g_theme->success : g_theme->error) : g_theme->ink2;
        gfx_str_role(x + cw - 14 - vw, gfx_role_label_y(ry, 40, FONT_ROLE_UI, 1, FONT_W_REGULAR), rows[i][1], col, FONT_ROLE_UI, 1, i == 0 ? FONT_W_BOLD : FONT_W_REGULAR);
        if (i == 0) ui_dot(x + cw - 14 - vw - 10, ry + 20, 3, col);
    }
    y += 80 + 12;
    i32 rem = cr.y + cr.h - pad - y;
    if (rem < 120) return;
    i32 ch = (rem - 12) / 2;
    rate_card(rect_make(x, y, cw, ch), "Download", w->text_buf, w->scroll);
    rate_card(rect_make(x, y + ch + 12, cw, rem - ch - 12), "Upload", w->input_buf, w->scroll);
}
