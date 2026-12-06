/* CareOS -- apps/app_sysmon.c -- Monitor (CareOS Next)
 *
 * Overview: two cards (Processor with its recent history as bars, Memory with a
 * meter) and the open windows with the Flow each belongs to and an End button.
 * Tasks and Hardware keep the kernel's own lists. Every number is real: the
 * GUI loop's busy share, the kernel heap, the scheduler's task table, PCI.
 * Per-window memory is not tracked by the kernel, so it is not shown. */
#include "apps_common.h"
#include "perf.h"
#include "ui.h"
#include "tokens.h"
#include "../gui/desktops.h"

void shell_launch(app_id_t app, const char *name);

enum { V_OVERVIEW = 0, V_TASKS, V_HARDWARE, V_COUNT };
static const char *const VIEWS[V_COUNT] = { "Overview", "Tasks", "Hardware" };

#define MON_HITS 32
static struct { rect_t r; u32 instance; } s_end[MON_HITS];
static u32 s_nend;
static rect_t s_seg;

void app_sysmon_tick(window_t *w){
    u32 pos = w->sysmon_hist_pos % 64;
    /* Real CPU busy %: the share of wall time the GUI loop did not spend
     * halted (background tasks count as busy). */
    w->sysmon_cpu_hist[pos] = perf_cpu_busy_pct();
    w->sysmon_mem_hist[pos] = (u32)((u64)kmem_used() * 100u / kheap_size());
    w->sysmon_hist_pos++;
}

static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static void txt(i32 x, i32 y, const char *s, u32 c, u32 slot, bool bold) {
    gfx_str_role(x, y, s, c, FONT_ROLE_UI, slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}
static i32 txt_w(const char *s, u32 slot, bool bold) {
    return gfx_str_role_width(s, FONT_ROLE_UI, slot, bold ? FONT_W_BOLD : FONT_W_REGULAR);
}

static void big_pct(i32 x, i32 y, u32 pct) {
    char v[8]; ksprintf(v, "%u%%", pct > 100 ? 100 : pct);
    gfx_str_role(x, y, v, g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
}

static void overview(window_t *w, rect_t a, i32 mx, i32 my) {
    u32 body = g_theme->window_body;
    i32 cw = (a.w - 12) / 2, ch = 14 + lh(0) + 8 + gfx_role_line_h(FONT_ROLE_DISPLAY, 2) + 8 + 40 + 14;
    u32 cpu = w->sysmon_cpu_hist[(w->sysmon_hist_pos + 63) % 64];
    u32 mem = (u32)((u64)kmem_used() * 100u / kheap_size());

    /* Processor: the last twelve samples as bars. */
    rect_t c1 = rect_make(a.x, a.y, cw, ch);
    ui_group(c1, body);
    ui_label(c1.x + 14, c1.y + 14, "Processor");
    big_pct(c1.x + 14, c1.y + 14 + lh(0) + 8, cpu);
    {
        i32 by = c1.y + ch - 14 - 40, bw = (cw - 28 - 11 * 3) / 12;
        for (i32 i = 0; i < 12; i++) {
            u32 v = w->sysmon_cpu_hist[(w->sysmon_hist_pos + 64 - 12 + (u32)i) % 64];
            if (v > 100) v = 100;
            i32 h = 2 + (i32)v * 38 / 100;
            gfx_rect_rounded(c1.x + 14 + i * (bw + 3), by + 40 - h, bw, h, 2, ui_mix(body, g_theme->ac, 204));
        }
    }
    /* Memory: the kernel heap. */
    rect_t c2 = rect_make(a.x + cw + 12, a.y, a.w - cw - 12, ch);
    ui_group(c2, body);
    ui_label(c2.x + 14, c2.y + 14, "Memory");
    big_pct(c2.x + 14, c2.y + 14 + lh(0) + 8, mem);
    {
        i32 my0 = c2.y + ch - 14 - lh(0) - 8 - TK_METER_H;
        ui_progress(rect_make(c2.x + 14, my0, c2.w - 28, TK_METER_H), mem, g_theme->ac);
        char line[64];
        ksprintf(line, "%u MB of %u MB", (u32)(kmem_used() >> 20), (u32)(kheap_size() >> 20));
        txt(c2.x + 14, my0 + TK_METER_H + 8, line, g_theme->tx3, 0, false);
    }

    /* Open windows, in every Flow. */
    i32 ty = a.y + ch + 12, th = a.h - ch - 12;
    if (th < 80) return;
    rect_t t = rect_make(a.x, ty, a.w, th);
    ui_group(t, body);
    i32 col_end = 64, col_state = 120, col_flow = 130;
    i32 xe = t.x + t.w - 14 - col_end, xs = xe - col_state, xf = xs - col_flow;
    bool wide = t.w >= 520;
    if (!wide) xf = xe - col_flow;
    ui_label(t.x + 14, t.y + (34 - lh(0)) / 2, "Open windows");
    ui_label(xf, t.y + (34 - lh(0)) / 2, "Flow");
    if (wide) ui_label(xs, t.y + (34 - lh(0)) / 2, "State");
    i32 ry = t.y + 34;
    s_nend = 0;
    u32 shown = 0;
    for (int i = 0; i < MAX_WINDOWS && ry + 42 <= t.y + t.h; i++) {
        window_t *o = wm_get_window(i);
        if (!o || !o->active) continue;
        gfx_hline(t.x + 1, ry, t.w - 2, tk_hair(body));
        ui_app_icon(ui_icon_for_app(o->app), t.x + 14, ry + 10, 22);
        gfx_str_role_fit(t.x + 14 + 22 + 12, ry + (42 - lh(1)) / 2, xf - (t.x + 48) - 12, o->title, g_theme->ink,
                         FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (o->desktop < wm_desktop_count()) {
            ui_dot(xf + 4, ry + 21, 4, theme_accent_color(wm_flow_accent(o->desktop), g_theme->is_dark));
            gfx_str_role_fit(xf + 16, ry + (42 - lh(1)) / 2, col_flow - 20, wm_desktop_name(o->desktop), g_theme->ink2,
                             FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
        if (wide)
            txt(xs, ry + (42 - lh(1)) / 2, o->minimized ? "Tucked away" : (o->focused && wm_on_current_desktop(o)) ? "In front" : "Open",
                g_theme->ink2, 1, false);
        if (o != w && s_nend < MON_HITS) {
            rect_t b = rect_make(xe + col_end - 56, ry + 7, 56, TK_BTN_SM_H);
            ui_button(b, "End", UI_BTN_GHOST, rect_contains(b, mx, my) ? UI_HOVER : UI_NORMAL);
            s_end[s_nend].r = b; s_end[s_nend].instance = o->instance_id; s_nend++;
        }
        ry += 42;
        shown++;
    }
    if (!shown) txt(t.x + 14, ry + 10, "Nothing is open.", g_theme->tx3, 1, false);
}

static void tasks(rect_t a) {
    u32 body = g_theme->window_body;
    static const char *const ST[] = { "Unused", "Ready", "Running", "Blocked", "Sleeping", "Zombie", "Dead" };
    ui_group(a, body);
    ui_label(a.x + 14, a.y + (34 - lh(0)) / 2, "Task");
    ui_label(a.x + a.w - 14 - 190, a.y + (34 - lh(0)) / 2, "State");
    ui_label(a.x + a.w - 14 - 60, a.y + (34 - lh(0)) / 2, "Id");
    i32 ry = a.y + 34;
    for (u32 i = 0; i < MAX_TASKS && ry + 34 <= a.y + a.h; i++) {
        task_t *t = task_get(i + 1);
        if (!t || t->state == TASK_DEAD) continue;
        gfx_hline(a.x + 1, ry, a.w - 2, tk_hair(body));
        gfx_str_role_fit(a.x + 14, ry + (34 - lh(1)) / 2, a.w - 14 - 190 - 28, t->name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        bool run = t->state == TASK_RUNNING;
        txt(a.x + a.w - 14 - 190, ry + (34 - lh(1)) / 2, t->state <= TASK_DEAD ? ST[t->state] : "?",
            run ? g_theme->success : g_theme->ink2, 1, run);
        char n[8]; kutoa(t->id, n, 10);
        gfx_str_role(a.x + a.w - 14 - 60, gfx_role_label_y(ry, 34, FONT_ROLE_MONO, 1, FONT_W_REGULAR), n, g_theme->ink2,
                     FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        ry += 34;
    }
}

static void hardware(rect_t a) {
    u32 body = g_theme->window_body;
    /* Facts first: uptime, tasks, network, file-system nodes. */
    char up[32], tk[12], fn[12];
    u32 s = timer_ms() / 1000u;
    if (s >= 3600) ksprintf(up, "%u hr %u min", s / 3600u, (s / 60u) % 60u); else ksprintf(up, "%u min %u s", s / 60u, s % 60u);
    kutoa(task_count_active(), tk, 10);
    kutoa(vfs_node_count(), fn, 10);
    const char *rows[4][2] = { { "Uptime", up }, { "Tasks running", tk },
                               { "Network", net_is_up() ? "Connected (wired)" : "Not connected" }, { "File-system nodes", fn } };
    rect_t g = rect_make(a.x, a.y, a.w, 4 * 40);
    ui_group(g, body);
    for (i32 i = 0; i < 4; i++) {
        i32 ry = g.y + i * 40;
        if (i) gfx_hline(g.x + 1, ry, g.w - 2, tk_hair(body));
        txt(g.x + 14, ry + (40 - lh(1)) / 2, rows[i][0], g_theme->ink, 1, false);
        txt(g.x + g.w - 14 - txt_w(rows[i][1], 1, false), ry + (40 - lh(1)) / 2, rows[i][1], g_theme->ink2, 1, false);
    }
    /* Then what the PCI scan found. */
    i32 y = g.y + g.h + 14;
    ui_label(a.x + 4, y, "Devices");
    y += lh(0) + 8;
    rect_t d = rect_make(a.x, y, a.w, a.y + a.h - y);
    if (d.h < 40) return;
    ui_group(d, body);
    u32 n = pci_device_count();
    i32 ry = d.y;
    if (!n) txt(d.x + 14, ry + 12, "No PCI devices were found.", g_theme->tx3, 1, false);
    for (u32 i = 0; i < n && ry + 34 <= d.y + d.h; i++) {
        pci_device_t *pd = pci_device_get(i);
        if (i) gfx_hline(d.x + 1, ry, d.w - 2, tk_hair(body));
        char name[72], where[16];
        ksprintf(name, "%s %s", pci_vendor_name(pd->vendor_id), pci_device_name(pd->vendor_id, pd->device_id));
        ksprintf(where, "%u:%u", (u32)pd->bus, (u32)pd->device);
        gfx_str_role_fit(d.x + 14, ry + (34 - lh(1)) / 2, d.w - 28 - 60, name, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(d.x + d.w - 14 - gfx_str_role_width(where, FONT_ROLE_MONO, 0, FONT_W_REGULAR),
                     gfx_role_label_y(ry, 34, FONT_ROLE_MONO, 0, FONT_W_REGULAR), where, g_theme->tx3, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
        ry += 34;
    }
}

void app_sysmon_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    if (w->tab >= V_COUNT) w->tab = V_OVERVIEW;
    i32 mx, my;
    wm_pointer(&mx, &my);

    /* Toolbar: the view switch. */
    i32 segw = 8;
    for (u32 i = 0; i < V_COUNT; i++) segw += txt_w(VIEWS[i], 1, true) + 22;
    s_seg = rect_make(cr.x + 14, cr.y + (TK_TBAR_H - TK_SEG_H) / 2, segw, TK_SEG_H);
    mouse_t m; kmemset(&m, 0, sizeof m); m.x = mx; m.y = my;
    ui_seg(s_seg, VIEWS, V_COUNT, w->tab, &m);
    gfx_hline(cr.x + 1, cr.y + TK_TBAR_H, cr.w - 2, g_theme->line);

    rect_t a = rect_make(cr.x + 14, cr.y + TK_TBAR_H + 14, cr.w - 28, cr.h - TK_TBAR_H - 28);
    s_nend = 0;
    if (a.w < 120 || a.h < 60) return;
    if (w->tab == V_OVERVIEW) overview(w, a, mx, my);
    else if (w->tab == V_TASKS) tasks(a);
    else hardware(a);
}

void app_sysmon_click(window_t *w, i32 x, i32 y){
    i32 v = ui_seg_hit(s_seg, V_COUNT, x, y);
    if (v >= 0) { w->tab = (u32)v; return; }
    if (w->tab != V_OVERVIEW) return;
    for (u32 i = 0; i < s_nend; i++)
        if (rect_contains(s_end[i].r, x, y)) {
            window_t *o = wm_find_instance(s_end[i].instance);
            if (o) wm_close(o);
            return;
        }
}
