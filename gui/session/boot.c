/* gui/session/boot.c -- the start screen (canvas "Everyday start").
 *
 * The mark draws itself on the left; on the right the computer is listed as it
 * starts. Nothing in the list is written down here: each row shows what that
 * part of the system answers, and is OK only when it is. Most of the hardware
 * is up before there is a screen to say so (kernel.c), so those rows tell the
 * result; the network is looked at and never waited for; the wallpaper, the icons and the Flows are still under
 * way and hold the list until they are done (gui/bootline.h has the timing).
 * At the end the mark's ring grows into the ring of the wallpaper. */
#include "kernel.h"
#include "session/session.h"
#include "bootline.h"
#include "flows.h"
#include "icon.h"
#include "perf.h"
#include "theme.h"
#include "ui_glyph_raster.h"
#include "usb.h"
#include "version.h"

bool ext2_space(u64 *total, u64 *avail);
void term_ip_to_str(u32 ip, char *out);
u8  *arp_lookup(u32 ip);
void arp_request(u32 tgt);

#define FRAME_MS   16u
#define HANDOFF_MS 1000u
#define FADE_MS    260u
/* The network row is on time, answer or not: nothing waits for a server. What
 * comes later still appears in it, as long as the list is there. */
#define NET_MS     (BOOT_FIRST_MS + BOOT_ROW_MS * (BOOT_NET + 1u))
#define ASK_MS     150u          /* asked again this often: the first question is lost while the link comes up */

static struct {
    bootline_t line;
    u8   state[BOOT_ROWS];
    char value[BOOT_ROWS][64];
    u32  mem_kb;
    char ver[16];
    flows_t flows;
    u32  t0, took_ms;
    u32  icons_ms;
    u32  arp_ms;
    bool net_done;
    u32  s;                      /* screen units per artboard unit (1440 x 900), Q8 */
    i32  ox, oy;
} B;

/* ---- What the computer says ---------------------------------------------- */
static void say(u32 row, u8 state, const char *v) { kstrncpy(B.value[row], v, sizeof B.value[row] - 1); B.state[row] = state; }

static void gb(u64 bytes, char *out) {
    u32 tenth = (u32)(bytes * 10u >> 30);
    if (tenth) ksprintf(out, "%u.%u GB", tenth / 10, tenth % 10);
    else ksprintf(out, "%u MB", (u32)(bytes >> 20));
}

static void ask_hardware(void) {
    char v[96], a[24], b[24];
    cpu_brand(v);                    say(BOOT_CPU, BOOT_OK, v);
    B.mem_kb = pmm_ram_mib() * 1024u;
    say(BOOT_MEM, B.mem_kb ? BOOT_OK : BOOT_BAD, B.mem_kb ? "" : "size unknown");
    ksprintf(v, "%u x %u, %s", SCREEN_W, SCREEN_H, gpu_active() ? "graphics adapter" : "plain framebuffer");
    say(BOOT_DISPLAY, BOOT_OK, v);
    u64 total = 0, avail = 0;
    if (ext2_space(&total, &avail) && total) { gb(avail, a); gb(total, b); ksprintf(v, "%s free of %s", a, b); say(BOOT_DISK, BOOT_OK, v); }
    else if (vfs_home_on_disk()) say(BOOT_DISK, BOOT_OK, "home folders are kept on it");
    else say(BOOT_DISK, BOOT_NONE, "none: files last until shutdown");
    u32 usb = usb_available() ? usb_device_count() : 0;
    kstrcpy(v, mouse_present() ? "mouse" : "no mouse");
    if (usb) ksprintf(v + kstrlen(v), ", %u USB device%s", usb, usb == 1 ? "" : "s");
    say(BOOT_INPUT, mouse_present() || usb ? BOOT_OK : BOOT_NONE, v);
    rtc_time_t t; clock_read_local(&t);
    char day[40], time[16];
    session_date_line(day, false); session_time_line(time);
    ksprintf(v, "%s, %s", day, time);
    if (t.year < 2024) say(BOOT_CLOCK, BOOT_BAD, "not set"); else say(BOOT_CLOCK, BOOT_OK, v);
}

/* The address comes from DHCP in a task of its own (net/net.c); here is only
 * looked at what it has so far, and whether the router answers. */
static void ask_network(u32 ms, bool quick) {
    if (B.net_done) return;
    u8 pending = quick || ms >= NET_MS ? BOOT_NONE : BOOT_WAIT;
    net_status_t n; net_status(&n);
    if (n.how == NET_NO_ADAPTER) { say(BOOT_NET, BOOT_NONE, "no adapter"); B.net_done = true; return; }
    if (!n.ip) { say(BOOT_NET, pending, n.how == NET_NO_LINK ? "no cable or no link" : "asking for an address"); return; }
    bool there = false;
    if (n.gateway && net_trylock()) {
        net_poll();
        there = arp_lookup(n.gateway) != NULL;
        if (!there && ms - B.arp_ms >= ASK_MS) { arp_request(n.gateway); B.arp_ms = ms; }
        net_unlock();
    }
    char v[64]; term_ip_to_str(n.ip, v);
    if (n.how == NET_FALLBACK) kstrcat(v, ", no DHCP answer");
    kstrcat(v, there ? ", router answers" : n.gateway ? ", no router yet" : ", no router");
    B.net_done = there || !n.gateway;
    say(BOOT_NET, n.how == NET_FALLBACK ? BOOT_BAD : there ? BOOT_OK : n.gateway ? pending : BOOT_NONE, v);
}

/* ---- What is still to be made --------------------------------------------- */
static volatile bool s_wall_done;
static volatile u32  s_wall_ms;

static void wall_task(void) {
    u32 t = timer_ms();
    wallpaper_warm((i32)SCREEN_W, (i32)SCREEN_H);
    s_wall_ms = timer_ms() - t;
    s_wall_done = true;
    task_exit();
}

static const app_id_t APPS[] = { APP_TERMINAL, APP_FILES, APP_BROWSER, APP_NOTES, APP_EDITOR, APP_PKGMGR, APP_SETTINGS };
#define ICON_N (1u + 2u * (u32)(sizeof APPS / sizeof APPS[0]))
static void one_icon(u32 i) {
    static u32 px[80 * 80];
    gfx_buffer_t off = { px, 80, 80, 80 * 4 };
    gfx_buffer_t *prev = g_target;
    gfx_set_target(&off);
    if (!i) ui_app_icon(UI_ICON_LAUNCHER, 0, 0, 52);
    else ui_app_icon(ui_icon_for_app(APPS[(i - 1) / 2]), 0, 0, i & 1 ? 52 : 76);
    gfx_set_target(prev);
}

/* A little of the work each frame, so that the picture keeps moving. */
static void work(u32 ms, bool quick) {
    static u32 icon;
    ask_network(ms, quick);
    do {
        if (icon >= ICON_N) break;
        u32 t = timer_ms();
        one_icon(icon++);
        B.icons_ms += timer_ms() - t;
    } while (quick);
    if (B.state[BOOT_COMP] == BOOT_WAIT) {
        if (!s_wall_done) ksprintf(B.value[BOOT_COMP], "drawing the background");
        else if (icon < ICON_N) ksprintf(B.value[BOOT_COMP], "icons, %u of %u", icon, ICON_N);
        else { char v[64]; ksprintf(v, "background and %u icons in %u ms", ICON_N, s_wall_ms + B.icons_ms); say(BOOT_COMP, BOOT_OK, v); }
    }
}

static void ask_flows(void) {
    char who[32], v[sizeof B.value[0]] = "";
    bool own = user_last_login_name(who, sizeof who) && wm_flows_peek(who, &B.flows);
    if (!own) flows_init(&B.flows);
    for (u32 i = 0; i < B.flows.desks.count; i++) {
        const char *n = desks_name(&B.flows.desks, i);
        if (kstrlen(v) + kstrlen(n) + 8 >= sizeof v) { kstrcat(v, " ..."); break; }
        ksprintf(v + kstrlen(v), "%s%s", i ? ", " : "", n);
    }
    say(BOOT_FLOWS, BOOT_OK, v);
}

/* ---- Drawing ---------------------------------------------------------------- */
static i32 U(i32 v) { return (i32)((i64)v * (i32)B.s / 256); }
static i32 X(i32 v) { return B.ox + U(v); }
static i32 Y(i32 v) { return B.oy + U(v); }
static i32 ease(u32 ms, u32 from, u32 dur) { return ms <= from ? 0 : bootline_bezier(20, 80, 20, 100, (i32)(ms - from >= dur ? 65536u : (u32)((u64)(ms - from) * 65536u / dur))); }
static u32 lerp(u32 a, u32 b, u32 t) { return t >= 256 ? b : ui_mix(a, b, (u8)t); }
static u32 fade(u32 c, i32 a) { return lerp(CD_BOOT_BG, c, (u32)(a >> 8)); }        /* a: 0..65536 over the ground */

static void ring(i32 cx, i32 cy, i32 r0, i32 r1, u32 color, u32 alpha, i32 turn) {      /* Q8 */
    i32 y0 = (cy - r1) / 256 - 1, y1 = (cy + r1) / 256 + 2;
    if (y0 < 0) y0 = 0;
    if (y1 > (i32)SCREEN_H) y1 = (i32)SCREEN_H;
    for (i32 y = y0; y < y1; y++) bootline_arc(gfx_tpx(0, y), (i32)SCREEN_W, y, cx, cy, r0, r1, color, alpha, turn);
}

static void draw_mark(u32 ms, bool still, i32 a) {
    i32 cx = X(195 + 210), top = Y(300), k = (i32)B.s;                /* k: Q8 pixels per unit */
    i32 cy = top + U(60);
    if (still) ms = 10000;
    i32 turn = ease(ms, 0, 440), disc = ease(ms, 300, 380), heart = ease(ms, 540, 320);
    ring(cx * 256, cy * 256, 48 * k + k / 2, 55 * k + k / 2, fade(CD_CARE_FILL, a), 256, turn);
    if (disc) {
        i32 r = (i32)((i64)(55 * k + k / 2) * (39322 + (i64)disc * 26214 / 65536) / 65536);
        ring(cx * 256, cy * 256, 0, r, fade(CD_CARE_FILL, a), (u32)(disc >> 8), 65536);
    }
    if (heart) {
        i32 full = U(75) < UI_GLYPH_MAX_SIZE ? U(75) : UI_GLYPH_MAX_SIZE;
        i32 hs = (i32)((i64)full * (39322 + (i64)heart * 26214 / 65536) / 65536);
        ui_glyph(UI_GLYPH_HEART, cx - hs / 2, cy + U(4) - hs / 2, hs, lerp(fade(CD_CARE_FILL, a), fade(CD_CARE_FILL_INK, a), (u32)(heart >> 8)));
    }

    /* The name, letter by letter. */
    static const char NAME[] = "CareOS";
    bool big = B.s >= 270;
    i32 tw = 0, x, y = top + U(120 + 24);
    char c[2] = { 0, 0 };
    for (u32 i = 0; NAME[i]; i++) { c[0] = NAME[i]; tw += big ? gfx_str_role_width(c, FONT_ROLE_DISPLAY, 3, FONT_W_BOLD) : gfx_str_head_width(c, 36); }
    x = cx - tw / 2;
    for (u32 i = 0; NAME[i]; i++) {
        i32 in = ease(ms, 700 + 36 * i, 380), dy = (i32)((i64)U(14) * (65536 - in) / 65536);
        c[0] = NAME[i];
        u32 ink = fade(CD_DUSK_INK, (i32)((i64)in * a / 65536));
        if (big) { if (in) gfx_str_role(x, y + dy, c, ink, FONT_ROLE_DISPLAY, 3, FONT_W_BOLD); x += gfx_str_role_width(c, FONT_ROLE_DISPLAY, 3, FONT_W_BOLD); }
        else { if (in) gfx_str_head(x, y + dy, c, ink, 36); x += gfx_str_head_width(c, 36); }
    }
    y += (big ? gfx_role_line_h(FONT_ROLE_DISPLAY, 3) : gfx_head_line_h(36)) + U(10);
    i32 in = ease(ms, 1000, 300);
    if (in) gfx_str_role(cx - gfx_str_role_width(B.ver, FONT_ROLE_MONO, 2, FONT_W_REGULAR) / 2, y, B.ver, fade(CD_BOOT_INK3, (i32)((i64)in * a / 65536)), FONT_ROLE_MONO, 2, FONT_W_REGULAR);
}

static void draw_list(u32 ms, bool quick, i32 a) {
    static const char *const NAME[BOOT_ROWS] = { "Processor", "Memory", "Display", "Disk", "Network", "Input", "Clock", "Compositor", "Your Flows" };
    u32 slot = B.s >= 290 ? 3 : 2;
    i32 x = X(705), w = U(540), y = Y(262), rh = U(30);
    i32 grow = quick ? 65536 : ease(ms, 350, 500);
    gfx_rect(X(655), Y(250), 1, (i32)((i64)U(400) * grow / 65536), fade(CD_BOOT_TRACK, a));
    i32 in = quick ? 65536 : ease(ms, 400, 300);
    a = (i32)((i64)a * in / 65536);
    if (!a) return;
    u32 dim = fade(CD_BOOT_INK3, a);

    char v[80];
    i32 hx = x;
    for (const char *p = "STARTING THIS COMPUTER"; *p; p++) {          /* letter-spaced */
        char c[2] = { *p, 0 };
        gfx_str_role(hx, y, c, dim, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        hx += gfx_str_role_width(c, FONT_ROLE_MONO, 1, FONT_W_REGULAR) + 1;
    }
    ksprintf(v, "%u / %u", B.line.ready, BOOT_ROWS);
    gfx_str_role(x + w - gfx_str_role_width(v, FONT_ROLE_MONO, 1, FONT_W_REGULAR), y, v, dim, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    y += U(28);

    i32 name_w = U(112), st_w = U(44);
    for (u32 i = 0; i < B.line.n; i++, y += rh) {
        u32 typed = bootline_typed(&B.line, i, ms, quick);
        typed = typed >= 256 ? 256 : (typed * 3 / 256 + 1) * 256 / 4;                    /* in three steps */
        gfx_set_clip(x, y, (i32)((u32)w * typed / 256), rh);
        i32 ty = gfx_role_label_y(y, rh, FONT_ROLE_MONO, slot, FONT_W_REGULAR);
        gfx_str_role(x, ty, NAME[i], fade(CD_DUSK_INK, a), FONT_ROLE_MONO, slot, FONT_W_REGULAR);
        const char *val = B.value[i];
        if (i == BOOT_MEM && B.mem_kb) { ksprintf(v, "%u KB", (u32)((u64)B.mem_kb * bootline_typed(&B.line, i, ms, quick) / 256)); val = v; }
        gfx_str_role_fit(x + name_w, ty, w - name_w - st_w - U(12), val, dim, FONT_ROLE_MONO, slot, FONT_W_REGULAR);
        static const char *const ST[4] = { "...", "OK", "--", "!!" };
        static const u32 CO[4] = { CD_CARE_FILL, CD_BOOT_OK, CD_BOOT_INK3, CD_CARE_FILL };
        u32 st = B.state[i];
        if (st != BOOT_WAIT || ms / 300 % 2 == 0)
            gfx_str_role(x + w - gfx_str_role_width(ST[st], FONT_ROLE_MONO, slot, FONT_W_REGULAR), ty, ST[st], fade(CO[st], a), FONT_ROLE_MONO, slot, FONT_W_REGULAR);
        gfx_set_clip(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    }
    /* The line under it: rows that are done, nothing else; it only glides there. */
    static i32 at; static u32 last;
    i32 goal = (i32)(B.line.ready * 65536u / BOOT_ROWS);
    u32 dt = ms - last; last = ms;
    at = quick ? goal : at + (i32)((i64)(goal - at) * (dt > 90 ? 90 : dt) / 90);
    y = Y(262) + U(28) + BOOT_ROWS * rh + U(14);
    gfx_rect_rounded(x, y, w, 3, 1, fade(CD_BOOT_TRACK, a));
    i32 fw = (i32)((i64)w * at / 65536);
    if (fw > 2) gfx_rect_rounded(x, y, fw, 3, 1, fade(CD_CARE_FILL, a));
    if (B.line.done_at) {
        ksprintf(v, "All set in %u.%u s, opening your Flows", B.took_ms / 1000, B.took_ms % 1000 / 100);
        gfx_str_role(x, y + U(17), v, fade(CD_DUSK_INK2, a), FONT_ROLE_MONO, slot, FONT_W_REGULAR);
    }
}

/* ---- The end: the mark's ring becomes the wallpaper's ---------------------------- */
static void hand_off(void) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    u32 *wall = session_snapshot(gui_wallpaper_draw);
    if (!wall) { gui_wallpaper_draw(); gfx_flip(); return; }
    /* Where care_wallpaper.c has it (it stretches the artboard, this screen centres it). */
    i32 k = (i32)B.s, sr = (sw * 256 / 1440 + sh * 256 / 900) / 2;
    i32 x0 = X(195 + 210) * 256, y0 = (Y(300) + U(60)) * 256, x1 = 1170 * sw * 8 / 45, y1 = 800 * sh * 64 / 225;
    u32 ground = g_theme->ground, t0 = timer_ms();
    u32 ring_a = g_theme->is_dark ? 9 : 141;
    for (u32 ms = 0; ms < HANDOFF_MS; ms = timer_ms() - t0) {
        i32 t = bootline_bezier(30, 10, 20, 100, (i32)(ms * 65536u / HANDOFF_MS));
        u32 bg = lerp(CD_BOOT_BG, ground, ms >= 900 ? 256 : ms * 256 / 900);
        gfx_clear(bg);
        if (ms < FADE_MS) {                                         /* the list and the name leave */
            i32 a = 65536 - (i32)(ms * 65536u / FADE_MS);
            draw_mark(0, true, a); draw_list(B.line.done_at + BOOT_HOLD_MS, false, a);
        }
        #define AT(a, b) ((a) + (i32)((i64)((b) - (a)) * t / 65536))
        i32 r1 = AT(60 * k, 650 * sr), thick = AT(8 * k, 130 * sr);
        ring(AT(x0, x1), AT(y0, y1), r1 - thick, r1, lerp(CD_CARE_FILL, CD_WHITE, (u32)(t >> 8)), (u32)AT(256, (i32)ring_a), 65536);
        u32 mix = ms < 600 ? 0 : (ms - 600) * 256 / (HANDOFF_MS - 600);
        if (mix) for (i32 y = 0; y < sh; y++) bootline_mix(gfx_tpx(0, y), gfx_tpx(0, y), wall + y * sw, (u32)sw, mix);
        gfx_dirty(0, 0, sw, sh);
        gfx_flip();
        task_sleep_until((timer_ms() / FRAME_MS + 1) * FRAME_MS);
    }
    for (i32 y = 0; y < sh; y++) kmemcpy(gfx_tpx(0, y), wall + y * sw, (size_t)(u32)sw * 4u);
    gfx_dirty(0, 0, sw, sh);
    gfx_flip();
    kfree(wall);
}

void session_boot(bool fast) {
    kmemset(&B, 0, sizeof B);
    u32 sx = SCREEN_W * 256u / 1440u, sy = SCREEN_H * 256u / 900u;
    B.s = sx < sy ? sx : sy;
    B.ox = ((i32)SCREEN_W - U(1440)) / 2; B.oy = ((i32)SCREEN_H - U(900)) / 2;
    if (CAREOS_VERSION_PATCH) ksprintf(B.ver, "v%u.%u.%u", (u32)CAREOS_VERSION_MAJOR, (u32)CAREOS_VERSION_MINOR, (u32)CAREOS_VERSION_PATCH);
    else ksprintf(B.ver, "v%u.%u", (u32)CAREOS_VERSION_MAJOR, (u32)CAREOS_VERSION_MINOR);
    ask_hardware();
    ask_flows();
    bool quick = fast || B.flows.reduce_motion;

    /* The wallpaper is made beside the animation; this task comes first while it moves. */
    s_wall_done = false;
    int me = (int)task_current()->id - 1;
    if (task_create("wallpaper", wall_task) < 0) { wallpaper_warm((i32)SCREEN_W, (i32)SCREEN_H); s_wall_done = true; }
    task_set_high(me, true);

    u32 frames = 0, sum = 0, worst = 0;
    B.t0 = timer_ms();
    for (;;) {
        u32 ms = timer_ms() - B.t0;
        u64 c0 = perf_now_us();
        work(ms, quick);
        bool was = B.line.done_at != 0;
        bootline_tick(&B.line, ms, B.state, quick);
        if (!was && B.line.done_at) B.took_ms = timer_ms();         /* since the clock started, in kernel.c */
        gfx_clear(CD_BOOT_BG);
        draw_mark(ms, quick, 65536);
        draw_list(ms, quick, 65536);
        gfx_flip();
        u32 us = (u32)(perf_now_us() - c0);
        frames++; sum += us; if (us > worst) worst = us;
        if (bootline_over(&B.line, ms, quick)) break;
        task_sleep_until((timer_ms() / FRAME_MS + 1) * FRAME_MS);
    }
    if (!quick) hand_off();
    task_set_high(me, false);

    char b[128];
    for (u32 i = 0; i < BOOT_ROWS; i++) { ksprintf(b, "[start] row %u state %u at %u ms: %s\n", i, B.state[i], B.line.at[i], B.value[i]); serial_write(b); }
    ksprintf(b, "[start] %u frames, mean %u us, worst %u us, background %u ms, up after %u ms\n", frames, sum / frames, worst, s_wall_ms, B.took_ms);
    serial_write(b);
}
