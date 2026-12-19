/* CareOS -- apps/app_clock.c -- Clock: Focus (the timer), Stopwatch, Alarms.
 *
 * CareOS Next "Clock" frame: a 44 px toolbar of three centred tabs, then
 *   Focus      a 232 px ring (5 % stroke) counting the session down, the time in
 *              52 px Bricolage, presets while idle, Start / Pause and Reset;
 *   Stopwatch  68 px digits, Start/Stop and Lap/Reset, a 360 px group of laps;
 *   Alarms     a settings group of 64 px rows: the time, label, delete, switch.
 * The timer, stopwatch and alarms live in apps/clock_tools.c, so they keep
 * going with the window closed. Built with FP_CFLAGS (apps/), so the ring uses
 * float maths. */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "shellext.h"
#include "clock_tools.h"

enum { CT_FOCUS = 0, CT_STOPWATCH, CT_ALARMS, CT_COUNT };
static const char *const CT_LABEL[CT_COUNT] = { "Focus", "Stopwatch", "Alarms" };
static const ui_glyph_t CT_GLYPH[CT_COUNT] = { UI_GLYPH_TIMER, UI_GLYPH_STOPWATCH, UI_GLYPH_ALARM };

typedef struct { u32 tab; } clock_view_t;
static clock_view_t *view_of(window_t *w) {
    if (!w->app_state) {
        w->app_state = kmalloc(sizeof(clock_view_t));
        if (w->app_state) kmemset(w->app_state, 0, sizeof(clock_view_t));
    }
    return (clock_view_t *)w->app_state;
}

/* Hit targets laid out by the last draw (one Clock window at a time). */
enum { CB_NONE = 0, CB_TAB, CB_START, CB_RESET, CB_LAP, CB_ADD, CB_AL_TOGGLE, CB_AL_DEL, CB_PRESET };
typedef struct { rect_t r; u8 kind; u8 arg; } cbtn_t;
static cbtn_t s_btn[40];
static u32 s_nbtn;
static i32 s_mx, s_my;
static void add_hit(rect_t r, u8 kind, u8 arg) { if (s_nbtn < 40) { s_btn[s_nbtn].r = r; s_btn[s_nbtn].kind = kind; s_btn[s_nbtn].arg = arg; s_nbtn++; } }
static bool hov(rect_t r) { return rect_contains(r, s_mx, s_my); }

static bool h24(void) { const careos_settings_t *c = settings_get(); return c && c->clock_24h; }

/* ---- components (.btn / .btn.lg / .btn.sm, .seg, .tbtab) ------------------------------ */
typedef enum { B_SM = 0, B_MD, B_LG } bsize_t;
static i32 b_h(bsize_t s)      { return s == B_LG ? TK_BTN_LG_H : s == B_SM ? TK_BTN_SM_H : TK_BTN_H; }
static i32 b_pad(bsize_t s)    { return s == B_LG ? 20 : s == B_SM ? 10 : 14; }
static u32 b_slot(bsize_t s)   { return s == B_LG ? 2u : 1u; }
static i32 b_gs(bsize_t s)     { return s == B_LG ? 16 : 14; }
static i32 btn_w(bsize_t s, ui_glyph_t g, const char *label) {
    return 2 * b_pad(s) + (g != UI_GLYPH_NONE ? b_gs(s) + 8 : 0) + gfx_str_role_width(label, FONT_ROLE_UI, b_slot(s), FONT_W_BOLD);
}
static void btn(rect_t r, bsize_t s, ui_glyph_t g, const char *label, bool primary, u8 kind, u8 arg) {
    bool h = hov(r);
    i32 rad = s == B_LG ? TK_R_WINDOW : s == B_SM ? TK_R_CONTROL : TK_R_BUTTON;
    u32 fg = g_theme->ink;
    if (primary) {
        gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, g_theme->ac);
        if (h) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, rad, CD_WHITE, 20);
        fg = g_theme->ac_ink;
    } else {
        u32 bg = h ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, bg);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, rad, g_theme->line);
    }
    u32 sl = b_slot(s);
    i32 gs = b_gs(s), tw = gfx_str_role_width(label, FONT_ROLE_UI, sl, FONT_W_BOLD);
    i32 cw = tw + (g != UI_GLYPH_NONE ? gs + 8 : 0), x = r.x + (r.w - cw) / 2;
    if (g != UI_GLYPH_NONE) { ui_glyph(g, x, r.y + (r.h - gs) / 2, gs, fg); x += gs + 8; }
    gfx_str_role(x, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, sl, FONT_W_BOLD), label, fg, FONT_ROLE_UI, sl, FONT_W_BOLD);
    add_hit(r, kind, arg);
}
static void centred(rect_t cr, i32 y, const char *s, u32 fg, font_role_t role, u32 slot, font_weight_t w) {
    gfx_str_role(cr.x + (cr.w - gfx_str_role_width(s, role, slot, w)) / 2, y, s, fg, role, slot, w);
}

/* ---- the focus ring --------------------------------------------------------------------- */
#define PI_F 3.14159265f
static float f_abs(float v) { return v < 0 ? -v : v; }
static float f_atan(float z) {                       /* |z| <= 1 */
    return 0.7853982f * z - z * (f_abs(z) - 1.0f) * (0.2447f + 0.0663f * f_abs(z));
}
/* Angle clockwise from 12 o'clock, 0..1 of a turn. */
static float turn_of(float dx, float dy) {
    float x = -dy, y = dx, a;                         /* atan2(y, x) with x up, y right */
    if (x == 0 && y == 0) return 0;
    if (f_abs(x) >= f_abs(y)) { a = f_atan(y / x); if (x < 0) a += y >= 0 ? PI_F : -PI_F; }
    else { a = (y > 0 ? PI_F / 2 : -PI_F / 2) - f_atan(x / y); }
    float t = a / (2 * PI_F);
    return t < 0 ? t + 1.0f : t;
}
static float f_sin(float a) {                        /* any a */
    while (a > PI_F) a -= 2 * PI_F;
    while (a < -PI_F) a += 2 * PI_F;
    float a2 = a * a;
    return a * (1 - a2 / 6 * (1 - a2 / 20 * (1 - a2 / 42 * (1 - a2 / 72))));
}
static float f_dist(float dx, float dy) { return (float)gfx_isqrt((u32)((dx * dx + dy * dy) * 256.0f)) / 16.0f; }
static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* A ring of diameter d, stroke 5 % of d: track in --line, the remaining
 * fraction (0..1) in the accent from 12 o'clock clockwise, round caps. */
static void focus_ring(i32 x, i32 y, i32 d, float frac) {
    float cx = x + d / 2.0f, cy = y + d / 2.0f;
    float R = d * 0.45f, hw = d * 0.025f;
    float ea = frac * 2 * PI_F;
    float ex = cx + R * f_sin(ea), ey = cy - R * f_sin(ea + PI_F / 2);
    float sx = cx, sy = cy - R;
    i32 r0 = (i32)(R + hw + 2);
    for (i32 py = (i32)cy - r0; py <= (i32)cy + r0; py++) {
        for (i32 px = (i32)cx - r0; px <= (i32)cx + r0; px++) {
            float dx = px + 0.5f - cx, dy = py + 0.5f - cy, d2 = dx * dx + dy * dy;
            if (d2 < (R - hw - 1.5f) * (R - hw - 1.5f) || d2 > (R + hw + 1.5f) * (R + hw + 1.5f)) continue;
            float dd = f_dist(dx, dy);
            float ring = clamp01(hw + 0.5f - f_abs(dd - R));
            float pc = 0;
            if (frac > 0.0005f) {
                if (ring > 0 && turn_of(dx, dy) <= frac) pc = ring;
                float c1 = clamp01(hw + 0.5f - f_dist(px + 0.5f - ex, py + 0.5f - ey));
                float c2 = clamp01(hw + 0.5f - f_dist(px + 0.5f - sx, py + 0.5f - sy));
                if (c1 > pc) pc = c1;
                if (c2 > pc) pc = c2;
            }
            if (ring > 0 && pc < 1) gfx_rect_alpha(px, py, 1, 1, g_theme->line, (u8)(ring * 255));
            if (pc > 0) gfx_rect_alpha(px, py, 1, 1, g_theme->ac, (u8)(pc * 255));
        }
    }
}

/* ---- Focus ----------------------------------------------------------------------------- */
static void draw_focus(rect_t cr) {
    u32 left = timer_left_ms(), tot = g_timer.dur_ms ? g_timer.dur_ms : 1;
    bool run = g_timer.running, idle = !run && left >= tot;
    u32 sec = (left + 999) / 1000;
    char tl[16]; ksprintf(tl, "%u:%02u", sec / 60, sec % 60);
    char st[64];
    const char *flow = wm_desktop_name(g_current_desktop);
    if (run) ksprintf(st, "Focus on in %s", flow && flow[0] ? flow : "this Flow");
    else if (!idle) kstrcpy(st, "Paused");
    else ksprintf(st, "%u-minute session", tot / 60000u);
    char note[128];
    if (run) kstrcpy(note, "Notifications wait in Later until the timer ends.");
    else ksprintf(note, "Starting turns on Focus for %s. It turns off by itself when time is up.", flow && flow[0] ? flow : "this Flow");

    i32 nw = cr.w - 52 < 360 ? cr.w - 52 : 360;
    i32 nh = gfx_str_role_wrap(0, 0, nw, note, COL_TRANSPARENT, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2);
    i32 hgt = 232 + 18 + (idle ? 30 + 18 : 0) + TK_BTN_LG_H + 18 + nh;
    i32 y = cr.y + 22 + (cr.h - 44 - hgt) / 2;
    if (y < cr.y + 22) y = cr.y + 22;

    i32 rx = cr.x + (cr.w - 232) / 2;
    focus_ring(rx, y, 232, (float)left / (float)tot);
    i32 l1 = gfx_role_line_h(FONT_ROLE_DISPLAY, 3), l2 = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 ty = y + (232 - (l1 + 6 + l2)) / 2;
    centred(cr, ty, tl, g_theme->ink, FONT_ROLE_DISPLAY, 3, FONT_W_REGULAR);
    centred(cr, ty + l1 + 6, st, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += 232 + 18;

    if (idle) {   /* presets: a .seg of 15 / 25 / 50 min */
        static const u8 PRE[3] = { 15, 25, 50 };
        char lb[3][8]; i32 bw[3], w = 6 + 4;
        for (u32 i = 0; i < 3; i++) { ksprintf(lb[i], "%d min", (int)PRE[i]); bw[i] = 20 + gfx_str_role_width(lb[i], FONT_ROLE_UI, 1, FONT_W_BOLD); w += bw[i]; }
        i32 x = cr.x + (cr.w - w) / 2;
        gfx_rect_rounded(x, y, w, 30, TK_R_BUTTON, g_theme->card);
        x += 3;
        for (u32 i = 0; i < 3; i++) {
            rect_t b = rect_make(x, y + 3, bw[i], 24);
            bool on = tot == PRE[i] * 60000u;
            if (on) {
                gfx_rect_rounded(b.x, b.y + 1, b.w, b.h, TK_R(7), ui_mix(g_theme->card, CD_BLACK, 46));
                gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R(7), g_theme->window_body);
            }
            gfx_str_role(b.x + 10, gfx_role_label_y(b.y, b.h, FONT_ROLE_UI, 1, FONT_W_BOLD), lb[i],
                         on || hov(b) ? g_theme->ink : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_BOLD);
            add_hit(b, CB_PRESET, PRE[i]);
            x += bw[i] + 2;
        }
        y += 30 + 18;
    }

    const char *ml = run ? "Pause" : (idle ? "Start focus" : "Resume");
    ui_glyph_t mg = run ? UI_GLYPH_PAUSE : UI_GLYPH_PLAY;
    i32 mw = btn_w(B_LG, mg, ml); if (mw < 150) mw = 150;
    i32 rw = idle ? 0 : btn_w(B_LG, UI_GLYPH_NONE, "Reset");
    i32 x = cr.x + (cr.w - (mw + (rw ? 8 + rw : 0))) / 2;
    btn(rect_make(x, y, mw, TK_BTN_LG_H), B_LG, mg, ml, true, CB_START, 0);
    if (rw) btn(rect_make(x + mw + 8, y, rw, TK_BTN_LG_H), B_LG, UI_GLYPH_NONE, "Reset", false, CB_RESET, 0);
    y += TK_BTN_LG_H + 18;

    /* The note, centred line by line. */
    {
        const char *p = note; i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1) + 2;
        while (*p) {
            const char *end = p, *brk = NULL;
            while (*end) {
                if (*end == ' ') { if (gfx_str_role_width_n(p, (u32)(end - p), FONT_ROLE_UI, 1, FONT_W_REGULAR) > nw) break; brk = end; }
                end++;
            }
            if (*end && brk) end = brk;
            else if (!*end && gfx_str_role_width_n(p, (u32)(end - p), FONT_ROLE_UI, 1, FONT_W_REGULAR) > nw && brk) end = brk;
            char line[128]; u32 n = (u32)(end - p); if (n > 127) n = 127;
            kmemcpy(line, p, n); line[n] = 0;
            centred(cr, y, line, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            y += lh;
            p = end; while (*p == ' ') p++;
        }
    }
}

/* ---- Stopwatch ----------------------------------------------------------------------------- */
static void draw_stopwatch(rect_t cr) {
    char b[16]; cal_fmt_stopwatch(sw_elapsed_ms(), b);
    char main[8]; u32 k = 0;
    while (b[k] && b[k] != '.' && k < 7) { main[k] = b[k]; k++; }
    main[k] = 0;
    const char *frac = b[k] ? b + k : "";
    i32 y = cr.y + 36;
    i32 mw = gfx_str_role_width(main, FONT_ROLE_DISPLAY, 4, FONT_W_REGULAR), fw = gfx_str_role_width(frac, FONT_ROLE_DISPLAY, 2, FONT_W_REGULAR);
    i32 x = cr.x + (cr.w - mw - fw) / 2;
    gfx_str_role(x, y, main, g_theme->ink, FONT_ROLE_DISPLAY, 4, FONT_W_REGULAR);
    i32 base = y + gfx_role_baseline(FONT_ROLE_DISPLAY, 4, FONT_W_REGULAR);
    gfx_str_role(x + mw, base - gfx_role_baseline(FONT_ROLE_DISPLAY, 2, FONT_W_REGULAR), frac, g_theme->tx3, FONT_ROLE_DISPLAY, 2, FONT_W_REGULAR);
    y += gfx_role_line_h(FONT_ROLE_DISPLAY, 4) + 16;

    u32 el = sw_elapsed_ms();
    const char *ml = g_sw.running ? "Stop" : (el ? "Resume" : "Start");
    const char *sl = g_sw.running ? "Lap" : "Reset";
    i32 bw = 120;
    x = cr.x + (cr.w - (2 * bw + 8)) / 2;
    btn(rect_make(x, y, bw, TK_BTN_LG_H), B_LG, UI_GLYPH_NONE, ml, true, CB_START, 0);
    btn(rect_make(x + bw + 8, y, bw, TK_BTN_LG_H), B_LG, UI_GLYPH_NONE, sl, false, g_sw.running ? CB_LAP : CB_RESET, 0);
    y += TK_BTN_LG_H + 16;

    /* Laps, newest first: "Lap n", the split (best green, worst red), the total. */
    i32 gw = cr.w - 52 < 360 ? cr.w - 52 : 360;
    rect_t g = rect_make(cr.x + (cr.w - gw) / 2, y, gw, 0);
    i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1), rh = 7 + lh + 7;
    if (!g_sw.nlap) {
        g.h = 14 + lh + 14;
        ui_group(g, g_theme->window_body);
        centred(g, g.y + 14, "Laps show up here", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    u32 n = g_sw.nlap;
    g.h = (i32)n * rh + (i32)(n - 1);
    if (g.h > 220) g.h = 220;
    ui_group(g, g_theme->window_body);
    u32 best = 0, worst = 0, bv = 0xFFFFFFFFu, wv = 0;
    for (u32 i = 0; i < n; i++) {
        u32 d = g_sw.lap[i] - (i ? g_sw.lap[i - 1] : 0);
        if (d < bv) { bv = d; best = i; }
        if (d > wv) { wv = d; worst = i; }
    }
    i32 ry = g.y;
    for (u32 j = 0; j < n && ry + rh <= g.y + g.h; j++) {
        u32 i = n - 1 - j;
        u32 d = g_sw.lap[i] - (i ? g_sw.lap[i - 1] : 0);
        char l[12], sp[20], tt[16], ds[16];
        ksprintf(l, "Lap %u", i + 1);
        cal_fmt_stopwatch(d, ds); ksprintf(sp, "+%s", ds);
        cal_fmt_stopwatch(g_sw.lap[i], tt);
        u32 sc = n >= 3 && i == best ? g_theme->success : n >= 3 && i == worst ? g_theme->error : g_theme->dim;
        i32 ty = ry + 7;
        gfx_str_role(g.x + 12, ty, l, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 sw = gfx_str_role_width(sp, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(g.x + (g.w - sw) / 2, ty, sp, sc, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 tw = gfx_str_role_width(tt, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(g.x + g.w - 12 - tw, ty, tt, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        ry += rh;
        if (j + 1 < n) { gfx_hline(g.x + 1, ry, g.w - 2, g_theme->line); ry += 1; }
    }
}

/* ---- Alarms ---------------------------------------------------------------------------------- */
static void draw_alarms(rect_t cr) {
    i32 x = cr.x + 26, w = cr.w - 52, y = cr.y + 22;
    i32 hh = gfx_role_line_h(FONT_ROLE_DISPLAY, 1);
    gfx_str_role(x, y, "Alarms", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_REGULAR);
    if (g_cal.nal < CAL_ALARMS_MAX) {
        i32 bw = btn_w(B_SM, UI_GLYPH_PLUS, "Alarm");
        btn(rect_make(x + w - bw, y + (hh - TK_BTN_SM_H) / 2, bw, TK_BTN_SM_H), B_SM, UI_GLYPH_PLUS, "Alarm", false, CB_ADD, 0);
    }
    y += hh + 12;

    rect_t g = rect_make(x, y, w, g_cal.nal ? (i32)g_cal.nal * 64 + (i32)(g_cal.nal - 1) : 14 + gfx_role_line_h(FONT_ROLE_UI, 1) + 14);
    ui_group(g, g_theme->window_body);
    if (!g_cal.nal) centred(g, g.y + 14, "No alarms yet", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    i32 ry = g.y;
    for (u32 i = 0; i < g_cal.nal; i++) {
        cal_alarm_t *a = &g_cal.al[i];
        rect_t row = rect_make(g.x, ry, g.w, 64);
        char t[8], lab[24];
        if (h24()) { ksprintf(t, "%02d:%02d", (int)a->hh, (int)a->mm); kstrcpy(lab, "Alarm"); }
        else { ksprintf(t, "%d:%02d", (int)((a->hh + 11) % 12 + 1), (int)a->mm); ksprintf(lab, "Alarm \x01 %s", a->hh < 12 ? "AM" : "PM"); }
        i32 tx = row.x + 14;
        gfx_str_role(tx, gfx_role_label_y(row.y, row.h, FONT_ROLE_DISPLAY, 2, FONT_W_REGULAR), t,
                     a->on ? g_theme->ink : g_theme->tx3, FONT_ROLE_DISPLAY, 2, FONT_W_REGULAR);
        tx += 116 + 14;
        i32 l1 = gfx_role_line_h(FONT_ROLE_UI, 1), ty = row.y + (row.h - 2 * l1) / 2;
        {   /* the label, with a drawn middle dot */
            const char *dot = lab; while (*dot && *dot != 1) dot++;
            if (!*dot) gfx_str_role(tx, ty, lab, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            else {
                char head[24]; u32 n = (u32)(dot - lab); kmemcpy(head, lab, n); head[n] = 0;
                i32 hw = gfx_str_role_width(head, FONT_ROLE_UI, 1, FONT_W_BOLD);
                gfx_str_role(tx, ty, head, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
                gfx_circle_fill(tx + hw + 1, ty + l1 / 2 + 1, 1, g_theme->ink);
                gfx_str_role(tx + hw + 2, ty, dot + 1, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            }
        }
        gfx_str_role(tx, ty + l1, "Every day", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 sx = row.x + row.w - 14 - TK_SW_W, sy = row.y + (row.h - TK_SW_H) / 2;
        ui_toggle(sx, sy, a->on, UI_NORMAL);
        add_hit(rect_make(sx - 4, sy - 8, TK_SW_W + 8, TK_SW_H + 16), CB_AL_TOGGLE, (u8)i);
        rect_t del = rect_make(sx - 14 - TK_IB, row.y + (row.h - TK_IB) / 2, TK_IB, TK_IB);
        if (hov(del)) gfx_rect_rounded(del.x, del.y, del.w, del.h, TK_R_CONTROL, g_theme->hover);
        ui_glyph(UI_GLYPH_TRASH, del.x + (TK_IB - 15) / 2, del.y + (TK_IB - 15) / 2, 15, hov(del) ? g_theme->ink : g_theme->dim);
        add_hit(del, CB_AL_DEL, (u8)i);
        ry += 64;
        if (i + 1 < g_cal.nal) { gfx_hline(g.x + 1, ry, g.w - 2, g_theme->line); ry += 1; }
    }
    y = g.y + g.h + 12;
    gfx_str_role_wrap(x, y, w, "Alarms go off even with Clock closed.", g_theme->tx3,
                      FONT_ROLE_UI, 1, FONT_W_REGULAR, 2);
}

void app_clock_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    clock_view_t *v = view_of(w);
    u32 tab = v ? v->tab : CT_FOCUS;
    if (tab >= CT_COUNT) tab = CT_FOCUS;
    s_nbtn = 0;
    wm_pointer(&s_mx, &s_my);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);

    /* Toolbar: the three tabs, centred, 4 px apart. */
    i32 tw[CT_COUNT], tot = 0;
    for (u32 i = 0; i < CT_COUNT; i++) { tw[i] = 12 + 15 + 7 + gfx_str_role_width(CT_LABEL[i], FONT_ROLE_UI, 1, FONT_W_BOLD) + 12; tot += tw[i] + (i ? 4 : 0); }
    i32 x = cr.x + (cr.w - tot) / 2;
    for (u32 i = 0; i < CT_COUNT; i++) {
        rect_t t = rect_make(x, cr.y + (TK_TBAR_H - 30) / 2, tw[i], 30);
        bool on = i == tab;
        if (on) gfx_rect_rounded(t.x, t.y, t.w, t.h, TK_R_CONTROL, g_theme->ac_soft);
        else if (hov(t)) gfx_rect_rounded(t.x, t.y, t.w, t.h, TK_R_CONTROL, g_theme->hover);
        u32 fg = on ? g_theme->ac_tx : (hov(t) ? g_theme->ink : g_theme->dim);
        ui_glyph(CT_GLYPH[i], t.x + 12, t.y + (30 - 15) / 2, 15, fg);
        gfx_str_role(t.x + 12 + 15 + 7, gfx_role_label_y(t.y, t.h, FONT_ROLE_UI, 1, FONT_W_BOLD), CT_LABEL[i], fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
        add_hit(t, CB_TAB, (u8)i);
        x += tw[i] + 4;
    }
    gfx_hline(cr.x, cr.y + TK_TBAR_H - 1, cr.w, g_theme->line);

    rect_t body = rect_make(cr.x, cr.y + TK_TBAR_H, cr.w, cr.h - TK_TBAR_H);
    switch (tab) {
    case CT_STOPWATCH: draw_stopwatch(body); break;
    case CT_ALARMS:    draw_alarms(body); break;
    default:           draw_focus(body); break;
    }
}

static bool parse_hhmm(const char *s, i32 *hh, i32 *mm) {
    i32 h = 0, m = 0, n = 0;
    while (*s == ' ') s++;
    while (*s >= '0' && *s <= '9' && n < 2) { h = h * 10 + (*s++ - '0'); n++; }
    if (!n || (*s != ':' && *s != '.')) return false;
    s++; n = 0;
    while (*s >= '0' && *s <= '9' && n < 2) { m = m * 10 + (*s++ - '0'); n++; }
    if (n != 2 || h > 23 || m > 59) return false;
    *hh = h; *mm = m; return true;
}
bool clock_parse_hhmm(const char *s, i32 *hh, i32 *mm) { return parse_hhmm(s, hh, mm); }

void app_clock_click(window_t *w, i32 x, i32 y) {
    clock_view_t *v = view_of(w);
    if (!v) return;
    for (u32 i = 0; i < s_nbtn; i++) {
        if (!rect_contains(s_btn[i].r, x, y)) continue;
        u8 a = s_btn[i].arg;
        switch (s_btn[i].kind) {
        case CB_TAB:    v->tab = a; break;
        case CB_PRESET: timer_set_minutes(a); break;
        case CB_START:
            if (v->tab == CT_FOCUS) { if (g_timer.running) timer_pause(); else timer_start(); }
            else sw_toggle();
            break;
        case CB_RESET:  if (v->tab == CT_FOCUS) timer_reset(); else sw_reset(); break;
        case CB_LAP:    sw_lap(); break;
        case CB_AL_TOGGLE: if (a < g_cal.nal) { g_cal.al[a].on = !g_cal.al[a].on; calendar_save(); } break;
        case CB_AL_DEL:    cal_remove_alarm(&g_cal, a); calendar_save(); break;
        case CB_ADD: {
            char in[16]; i32 hh, mm;
            if (!dialog_prompt("New alarm", "Type the time, like 07:30.", "07:00", in, sizeof in)) break;
            if (parse_hhmm(in, &hh, &mm)) { cal_add_alarm(&g_cal, hh, mm); calendar_save(); }
            else dialog_message("New alarm", "That is not a time. Use hours and minutes, like 07:30.");
            break;
        }
        default: break;
        }
        return;
    }
}
