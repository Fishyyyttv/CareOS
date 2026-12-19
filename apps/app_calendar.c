/* CareOS -- apps/app_calendar.c -- Calendar: a week (or a month) of events.
 *
 * CareOS Next "Calendar" frame: a 236 px month sidebar with the calendars, a
 * 44 px toolbar, a week grid of 46 px hours with event blocks coloured by
 * their calendar, and a 248 px editor for the chosen event. The month grid is
 * still there (the Week | Month switch in the toolbar, or M).
 *
 * Events live in ~/.calendar with the alarms (apps/clock_tools.c). With
 * "Remind me" on, an event arrives as a notification at its minute, so Focus
 * and Later hold it like any other. Weeks start on Sunday. */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "font_roles.h"
#include "shellext.h"
#include "clock_tools.h"

static const char *const MONTH[12] = { "January", "February", "March", "April", "May", "June",
                                       "July", "August", "September", "October", "November", "December" };
static const char *const WD3[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *const WDUP[7] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
static const char *const CAL_NAME[CAL_CALS] = { "Develop", "Study", "Create", "Personal" };

/* Design px */
#define C_SIDE_W   236
#define C_PREV_W   248
#define C_TBAR_H   TK_TBAR_H
#define C_HEAD_H   52
#define C_HRS_W    52
#define C_ROW      46

/* ---- dates ------------------------------------------------------------------- */
static i32 dnum(i32 y, i32 m, i32 d) {             /* days since 1970-01-01 */
    y -= m <= 2;
    i32 era = (y >= 0 ? y : y - 399) / 400;
    i32 yoe = y - era * 400;
    i32 doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    i32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil(i32 z, i32 *y, i32 *m, i32 *d) {
    z += 719468;
    i32 era = (z >= 0 ? z : z - 146096) / 146097;
    i32 doe = z - era * 146097;
    i32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i32 mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = yoe + era * 400 + (*m <= 2);
}
static i32 wday_of(i32 n) { i32 w = (n + 4) % 7; return w < 0 ? w + 7 : w; }   /* 1970-01-01 was a Thursday */
static i32 ev_dnum(const cal_event_t *e) { return dnum(e->y, e->m, e->d); }

static i32 today_dnum(rtc_time_t *out) {
    rtc_time_t t; clock_read_local(&t);
    if (out) *out = t;
    return dnum((i32)t.year, (i32)t.month, (i32)t.day);
}

static bool h24(void) { const careos_settings_t *c = settings_get(); return c && c->clock_24h; }

/* "2:00 PM" / "14:00" (ampm false drops the AM/PM in 12-hour time). */
static void fmt_time(i32 hh, i32 mm, bool ampm, char *out) {
    if (h24()) { ksprintf(out, "%02d:%02d", (int)hh, (int)mm); return; }
    i32 h = (hh + 11) % 12 + 1;
    if (ampm) ksprintf(out, "%d:%02d %s", (int)h, (int)mm, hh < 12 ? "AM" : "PM");
    else      ksprintf(out, "%d:%02d", (int)h, (int)mm);
}
static void fmt_hour(i32 hh, char *out) {
    if (h24()) ksprintf(out, "%02d:00", (int)hh);
    else ksprintf(out, "%d %s", (int)((hh + 11) % 12 + 1), hh < 12 ? "AM" : "PM");
}
/* "1.5 h", "2 h", "45 min" */
static void fmt_len(u32 min, char *out) {
    if (min < 60) ksprintf(out, "%u min", min);
    else if (min % 60 == 0) ksprintf(out, "%u h", min / 60);
    else if (min % 30 == 0) ksprintf(out, "%u.5 h", min / 60);
    else ksprintf(out, "%u h %u", min / 60, min % 60);
}

/* ---- text with the two non-ASCII marks the design uses ----------------------
 * '\x01' is a middle dot, '\x02' an en dash (the font tables are ASCII). */
#define RT_DOT  "\x01"
#define RT_DASH "\x02"
static i32 rt_mark_w(font_role_t r, u32 slot) { return (i32)font_role_px((u32)r, slot) * 6 / 10; }
static i32 rt_width(const char *s, font_role_t r, u32 slot, font_weight_t w) {
    i32 n = 0; const char *p = s;
    while (*p) {
        const char *q = p;
        while (*q && *q != 1 && *q != 2) q++;
        if (q > p) n += gfx_str_role_width_n(p, (u32)(q - p), r, slot, w);
        if (!*q) break;
        n += rt_mark_w(r, slot); p = q + 1;
    }
    return n;
}
static void rt_draw(i32 x, i32 y, const char *s, u32 fg, font_role_t r, u32 slot, font_weight_t w) {
    char seg[96]; const char *p = s;
    i32 px = (i32)font_role_px((u32)r, slot);
    i32 mid = y + gfx_role_baseline(r, slot, w) - px * 32 / 100;
    while (*p) {
        const char *q = p;
        while (*q && *q != 1 && *q != 2) q++;
        u32 n = (u32)(q - p); if (n > sizeof seg - 1) n = sizeof seg - 1;
        kmemcpy(seg, p, n); seg[n] = 0;
        if (n) { gfx_str_role(x, y, seg, fg, r, slot, w); x += gfx_str_role_width(seg, r, slot, w); }
        if (!*q) break;
        i32 mw = rt_mark_w(r, slot);
        if (*q == 1) gfx_circle_fill(x + mw / 2, mid, px >= 15 ? 2 : 1, fg);
        else gfx_rect(x + 1, mid, mw - 2, px >= 15 ? 2 : 1, fg);
        x += mw; p = q + 1;
    }
}

/* ---- colours ---------------------------------------------------------------------- */
static u32 cal_color(u32 k) {
    static const u8 AC[CAL_CALS] = { TK_AC_DEVELOP, TK_AC_STUDY, TK_AC_CREATE, TK_AC_FRESH };
    return theme_accent_color(AC[k % CAL_CALS], g_theme->is_dark);
}
static u32 ev_fill(u32 c) { return ui_mix(g_theme->window_body, c, 46); }     /* evc 18 % over --win */
static u32 today_tint(void) { return ui_mix(g_theme->window_body, g_theme->ac, 10); }   /* ac 4 % */

/* The calendar a new event lands in: the current Flow's, else Personal. */
static u8 cal_for_flow(void) {
    switch (wm_flow_accent(g_current_desktop)) {
    case TK_AC_DEVELOP: return 0;
    case TK_AC_STUDY:   return 1;
    case TK_AC_CREATE:  return 2;
    default:            return 3;
    }
}

/* ---- state ------------------------------------------------------------------------ */
typedef struct {
    bool ready, month;          /* month view instead of the week */
    i32  week;                  /* dnum of the Sunday that starts the shown week */
    i32  my, mm;                /* the month shown in month view */
    i32  sel;                   /* chosen event, -1 none */
    bool editing, fresh;        /* the title field has the keyboard; first key replaces */
    u8   hide;                  /* calendars switched off, a bit each */
    char buf[CAL_TITLE_MAX];    /* the title being typed */
} cal_view_t;

static void go_today(cal_view_t *v) {
    rtc_time_t t; i32 n = today_dnum(&t);
    v->week = n - wday_of(n);
    v->my = (i32)t.year; v->mm = (i32)t.month;
}

static cal_view_t *view_of(window_t *w) {
    if (!w->app_state) {
        w->app_state = kmalloc(sizeof(cal_view_t));
        if (!w->app_state) return NULL;
        kmemset(w->app_state, 0, sizeof(cal_view_t));
    }
    cal_view_t *v = (cal_view_t *)w->app_state;
    if (!v->ready) { go_today(v); v->sel = -1; v->ready = true; }
    if (v->sel >= (i32)g_cal.nev) { v->sel = -1; v->editing = false; }
    return v;
}

/* ---- hit targets (one Calendar window at a time) ------------------------------------ */
enum { H_NONE = 0, H_TODAY, H_PREV, H_NEXT, H_SPREV, H_SNEXT, H_ADD, H_VIEW, H_MINI, H_CALVIS, H_SLOT,
       H_EVENT, H_MCELL, H_CLOSE, H_TITLE, H_EARLIER, H_LATER, H_LEN, H_CALSET, H_REM, H_DONE, H_DEL, H_PANEL };
typedef struct { rect_t r; u8 kind; i32 arg; } chit_t;
static chit_t s_hit[320];
static u32 s_nhit;
static i32 s_mx, s_my;
static void hit(rect_t r, u8 kind, i32 arg) {
    if (s_nhit < sizeof s_hit / sizeof s_hit[0]) { s_hit[s_nhit].r = r; s_hit[s_nhit].kind = kind; s_hit[s_nhit].arg = arg; s_nhit++; }
}
static bool hov(rect_t r) { return rect_contains(r, s_mx, s_my); }

/* ---- small components (design .btn.sm, .ib, .seg, .chip) ---------------------------- */
static i32 btn_sm_w(ui_glyph_t g, const char *label) {
    return 10 + (g != UI_GLYPH_NONE ? 14 + 8 : 0) + gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 10;
}
/* kind: 0 neutral, 1 primary, 2 ghost (ghost_fg = its text colour) */
static void btn_draw(rect_t r, ui_glyph_t g, const char *label, int kind, u32 ghost_fg) {
    bool h = hov(r);
    i32 rad = r.h <= TK_BTN_SM_H ? TK_R_CONTROL : TK_R_BUTTON;
    u32 fg = g_theme->ink;
    if (kind == 1) {
        gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, g_theme->ac);
        if (h) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, rad, CD_WHITE, 20);
        fg = g_theme->ac_ink;
    } else if (kind == 2) {
        if (h) gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, g_theme->hover);
        fg = ghost_fg;
    } else {
        u32 bg = h ? g_theme->hover2 : g_theme->card;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, bg);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, rad, g_theme->line);
    }
    i32 tw = gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD);
    i32 cw = tw + (g != UI_GLYPH_NONE ? 14 + 8 : 0);
    i32 x = r.x + (r.w - cw) / 2;
    if (g != UI_GLYPH_NONE) { ui_glyph(g, x, r.y + (r.h - 14) / 2, 14, fg); x += 14 + 8; }
    gfx_str_role(x, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_BOLD), label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
}
static void ib_draw(rect_t r, ui_glyph_t g, i32 gs, u32 under) {
    bool h = hov(r);
    if (h) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(under));
    ui_glyph(g, r.x + (r.w - gs) / 2, r.y + (r.h - gs) / 2, gs, h ? g_theme->ink : g_theme->dim);
}
/* A .seg of content-sized buttons; returns its width. Draws (and adds hits) when draw is set. */
static i32 seg_draw(i32 x, i32 y, const char *const *labels, u32 n, u32 sel, u8 kind, const i32 *args, bool draw) {
    i32 w = 3;
    for (u32 i = 0; i < n; i++) w += 20 + gfx_str_role_width(labels[i], FONT_ROLE_UI, 1, FONT_W_BOLD) + (i + 1 < n ? 2 : 0);
    w += 3;
    if (!draw) return w;
    gfx_rect_rounded(x, y, w, 30, TK_R_BUTTON, g_theme->card);
    i32 bx = x + 3;
    for (u32 i = 0; i < n; i++) {
        i32 bw = 20 + gfx_str_role_width(labels[i], FONT_ROLE_UI, 1, FONT_W_BOLD);
        rect_t b = rect_make(bx, y + 3, bw, 24);
        if (i == sel) {
            gfx_rect_rounded(b.x, b.y + 1, b.w, b.h, TK_R(7), ui_mix(g_theme->card, CD_BLACK, 46));   /* 0 1px 2px rgba(0,0,0,.18) */
            gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R(7), g_theme->window_body);
        }
        gfx_str_role(b.x + 10, gfx_role_label_y(b.y, b.h, FONT_ROLE_UI, 1, FONT_W_BOLD), labels[i],
                     (i == sel || hov(b)) ? g_theme->ink : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_BOLD);
        hit(b, kind, args ? args[i] : (i32)i);
        bx += bw + 2;
    }
    return w;
}
static i32 chip_w(const char *label) { return 10 + 8 + 6 + gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 10; }
static void chip_draw(rect_t r, const char *label, u32 dot, bool on) {
    u32 bg = on ? g_theme->ac_soft : (hov(r) ? g_theme->hover2 : g_theme->card);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, r.h / 2, bg);
    if (!on) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, r.h / 2, g_theme->line);
    gfx_circle_fill(r.x + 10 + 4, r.y + r.h / 2, 4, dot);
    gfx_str_role(r.x + 10 + 8 + 6, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_BOLD), label,
                 on ? g_theme->ac_tx : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

/* ---- layout ----------------------------------------------------------------------- */
typedef struct { rect_t side, main, prev; bool has_side, has_prev; } cal_layout_t;

static void layout(window_t *w, const cal_view_t *v, cal_layout_t *L) {
    rect_t cr = wm_client_rect(w);
    L->has_prev = v->sel >= 0;
    i32 rest = cr.w - (L->has_prev ? C_PREV_W : 0);
    L->has_side = rest - C_SIDE_W >= 7 * 56 + C_HRS_W;
    L->side = rect_make(cr.x, cr.y, L->has_side ? C_SIDE_W : 0, cr.h);
    L->prev = rect_make(cr.x + cr.w - (L->has_prev ? C_PREV_W : 0), cr.y, L->has_prev ? C_PREV_W : 0, cr.h);
    L->main = rect_make(L->side.x + L->side.w, cr.y, L->prev.x - (L->side.x + L->side.w), cr.h);
}

static bool visible(const cal_view_t *v, const cal_event_t *e) { return !(v->hide & (1u << (e->cal % CAL_CALS))); }

/* ---- sidebar: month, calendars ------------------------------------------------------ */
static void draw_side(const cal_view_t *v, rect_t s) {
    gfx_rect(s.x, s.y, s.w, s.h, g_theme->pane);
    gfx_vline(s.x + s.w - 1, s.y, s.h, g_theme->line);
    i32 x = s.x + 12, w = s.w - 24 - 1, y = s.y + 14;
    i32 tn = today_dnum(NULL);

    /* The month of the shown week's middle (or the shown month). */
    i32 my, mm, md;
    if (v->month) { my = v->my; mm = v->mm; }
    else civil(v->week + 3, &my, &mm, &md);
    char ml[32]; ksprintf(ml, "%s %d", MONTH[mm - 1], (int)my);
    gfx_str_role(x + 2, gfx_role_label_y(y, 26, FONT_ROLE_UI, 2, FONT_W_BOLD), ml, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    rect_t nx = rect_make(x + w - 2 - 26, y, 26, 26), pv = rect_make(nx.x - 2 - 26, y, 26, 26);
    ib_draw(pv, UI_GLYPH_CHEVRON_L, 14, g_theme->pane); hit(pv, H_SPREV, 0);
    ib_draw(nx, UI_GLYPH_CHEVRON_R, 14, g_theme->pane); hit(nx, H_SNEXT, 0);
    y += 26 + 10;

    /* Mini month (.mm): 22 px weekday row, 26 px days, 2 px gaps. */
    static const char *const WL[7] = { "S", "M", "T", "W", "T", "F", "S" };
    for (i32 c = 0; c < 7; c++) {
        i32 cx = x + c * (w + 2) / 7, cw = (w + 2) / 7 - 2;
        i32 tw = gfx_str_role_width(WL[c], FONT_ROLE_UI, 0, FONT_W_BOLD);
        gfx_str_role(cx + (cw - tw) / 2, gfx_role_label_y(y, 22, FONT_ROLE_UI, 0, FONT_W_BOLD), WL[c], g_theme->tx3,
                     FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    y += 22 + 2;
    i32 first = dnum(my, mm, 1), start = first - wday_of(first);
    i32 cells = ((wday_of(first) + cal_days_in_month(my, mm)) + 6) / 7 * 7;
    for (i32 i = 0; i < cells; i++) {
        i32 n = start + i, cy, cm, cd; civil(n, &cy, &cm, &cd);
        i32 c = i % 7, r = i / 7;
        rect_t b = rect_make(x + c * (w + 2) / 7, y + r * 28, (w + 2) / 7 - 2, 26);
        bool today = n == tn, inwk = !v->month && n >= v->week && n < v->week + 7;
        bool has = cal_day_has_events(&g_cal, cy, cm, cd);
        if (today) gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R(7), g_theme->ac);
        else if (inwk || hov(b)) gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R(7), tk_hover(g_theme->pane));
        char t[4]; ksprintf(t, "%d", (int)cd);
        font_weight_t fw = today ? FONT_W_BOLD : FONT_W_REGULAR;
        u32 fg = today ? g_theme->ac_ink : (cm != mm ? g_theme->tx3 : g_theme->ink);
        i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 0, fw);
        gfx_str_role(b.x + (b.w - tw) / 2, gfx_role_label_y(b.y, b.h, FONT_ROLE_UI, 0, fw), t, fg, FONT_ROLE_UI, 0, fw);
        if (has) gfx_circle_fill(b.x + b.w / 2, b.y + b.h - 3 - 2, 2, today ? g_theme->ac_ink : g_theme->ac);
        hit(b, H_MINI, n);
    }
    y += (cells / 7) * 28 - 2 + 10;

    gfx_hline(x, y + 4, w, g_theme->line);
    y += 4 + 1 + 4 + 10;
    ui_label(x + 4, y, "Calendars");
    y += gfx_role_line_h(FONT_ROLE_UI, 0) + 10;

    i32 ws = v->month ? dnum(v->my, v->mm, 1) : v->week;
    i32 we = v->month ? ws + cal_days_in_month(v->my, v->mm) : ws + 7;
    for (u32 k = 0; k < CAL_CALS; k++) {
        rect_t row = rect_make(x, y, w, 30);
        bool h = hov(row), on = !(v->hide & (1u << k));
        u32 under = h ? tk_hover(g_theme->pane) : g_theme->pane;
        if (h) gfx_rect_rounded(row.x, row.y, row.w, row.h, TK_R_CONTROL, under);
        u32 c = cal_color(k);
        rect_t sq = rect_make(row.x + 10, row.y + 8, 14, 14);
        gfx_rect_rounded(sq.x, sq.y, 14, 14, 4, c);
        if (!on) gfx_rect_rounded(sq.x + 2, sq.y + 2, 10, 10, 2, under);
        gfx_str_role(sq.x + 14 + 10, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), CAL_NAME[k],
                     h ? g_theme->ink : g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        u32 cnt = 0;
        for (u32 i = 0; i < g_cal.nev; i++) {
            i32 n = ev_dnum(&g_cal.ev[i]);
            if (g_cal.ev[i].cal == k && n >= ws && n < we) cnt++;
        }
        if (cnt) {
            char t[8]; ksprintf(t, "%u", cnt);
            i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            gfx_str_role(row.x + row.w - 10 - tw, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), t,
                         g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        }
        hit(row, H_CALVIS, (i32)k);
        y += 30 + 10;
    }

    const char *foot = "Kept on this computer. No account needed.";
    i32 fh = gfx_str_role_wrap(x + 4, 0, w - 8, foot, COL_TRANSPARENT, FONT_ROLE_UI, 0, FONT_W_REGULAR, 2);
    i32 fy = s.y + s.h - 14 - fh;
    if (fy > y) gfx_str_role_wrap(x + 4, fy, w - 8, foot, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR, 2);
}

/* ---- toolbar ------------------------------------------------------------------------ */
static void draw_tbar(const cal_view_t *v, rect_t m) {
    i32 y = m.y, h = C_TBAR_H;
    gfx_hline(m.x, y + h - 1, m.w, g_theme->line);
    i32 x = m.x + 10;
    rect_t today = rect_make(x, y + (h - 28) / 2, btn_sm_w(UI_GLYPH_NONE, "Today"), 28);
    btn_draw(today, UI_GLYPH_NONE, "Today", 0, 0); hit(today, H_TODAY, 0);
    x += today.w + 6;
    rect_t pv = rect_make(x, y + (h - 30) / 2, 30, 30);
    ib_draw(pv, UI_GLYPH_CHEVRON_L, 16, g_theme->window_body); hit(pv, H_PREV, 0);
    x += 30 + 6;
    rect_t nx = rect_make(x, y + (h - 30) / 2, 30, 30);
    ib_draw(nx, UI_GLYPH_CHEVRON_R, 16, g_theme->window_body); hit(nx, H_NEXT, 0);
    x += 30 + 6 + 4;

    char lab[48];
    if (v->month) ksprintf(lab, "%s %d", MONTH[v->mm - 1], (int)v->my);
    else {
        i32 ay, am, ad, by, bm, bd;
        civil(v->week, &ay, &am, &ad); civil(v->week + 6, &by, &bm, &bd);
        char a3[4] = { MONTH[am - 1][0], MONTH[am - 1][1], MONTH[am - 1][2], 0 };
        char b3[4] = { MONTH[bm - 1][0], MONTH[bm - 1][1], MONTH[bm - 1][2], 0 };
        if (bm != am) ksprintf(lab, "%s %d " RT_DASH " %s %d, %d", a3, (int)ad, b3, (int)bd, (int)by);
        else          ksprintf(lab, "%s %d " RT_DASH " %d, %d", a3, (int)ad, (int)bd, (int)by);
    }

    /* Right, right to left: + Event, Week | Month, the hint. */
    i32 rx = m.x + m.w - 10;
    i32 ew = btn_sm_w(UI_GLYPH_PLUS, "Event");
    rect_t add = rect_make(rx - ew, y + (h - 28) / 2, ew, 28);
    btn_draw(add, UI_GLYPH_PLUS, "Event", 1, 0); hit(add, H_ADD, 0);
    rx = add.x - 6;
    static const char *const VL[2] = { "Week", "Month" };
    i32 sw = seg_draw(0, 0, VL, 2, 0, H_VIEW, NULL, false);
    i32 lw = rt_width(lab, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
    if (rx - sw - 12 > x + lw) {
        seg_draw(rx - sw, y + (h - 30) / 2, VL, 2, v->month ? 1u : 0u, H_VIEW, NULL, true);
        rx -= sw + 12;
    }
    const char *hint = v->month ? "Click a day to see its week" : "Click an empty hour to add";
    i32 hw = gfx_str_role_width(hint, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (rx - hw - 12 > x + lw)
        gfx_str_role(rx - hw, gfx_role_label_y(y, h, FONT_ROLE_UI, 1, FONT_W_REGULAR), hint, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    rt_draw(x, gfx_role_label_y(y, h, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR), lab, g_theme->ink, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
}

/* ---- an event block (.ev) --------------------------------------------------------------- */
static void ev_block(rect_t r, const cal_event_t *e, bool on) {
    u32 c = cal_color(e->cal);
    bool h = hov(r);
    if (on || h) ui_shadow(r, 8, false);
    if (on) gfx_rect_rounded(r.x - 2, r.y - 2, r.w + 4, r.h + 4, TK_R(10), c);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(8), ev_fill(c));
    for (i32 k = 0; k < r.h; k++) {                    /* 3 px left border inside the rounded shape */
        i32 dy = k < 8 ? 7 - k : (k >= r.h - 8 ? k - (r.h - 8) : -1);
        i32 in = dy >= 0 ? 8 - (i32)gfx_isqrt((u32)(64 - dy * dy)) : 0;
        if (in < 3) gfx_hline(r.x + in, r.y + k, 3 - in, c);
    }
    i32 tx = r.x + 3 + 8, tw = r.w - 3 - 16;
    if (tw < 8) return;
    i32 y = r.y + 5;
    gfx_str_role_fit(tx, y, tw, e->title, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    y += gfx_role_line_h(FONT_ROLE_UI, 1) + 1;
    if (y + gfx_role_line_h(FONT_ROLE_UI, 0) > r.y + r.h - 2) return;
    char t[40], tm[16]; fmt_time(e->hh, e->mm, true, tm);
    if (e->len >= 90) { char l[16]; fmt_len(e->len, l); ksprintf(t, "%s " RT_DOT " %s", tm, l); }
    else kstrcpy(t, tm);
    if (rt_width(t, FONT_ROLE_UI, 0, FONT_W_REGULAR) > tw) kstrcpy(t, tm);
    if (rt_width(t, FONT_ROLE_UI, 0, FONT_W_REGULAR) > tw) gfx_str_role_fit(tx, y, tw, t, g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    else rt_draw(tx, y, t, g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* ---- week ----------------------------------------------------------------------------- */
static i32 col_x(rect_t g, i32 i) { return g.x + C_HRS_W + i * (g.w - C_HRS_W) / 7; }

static void draw_week(const cal_view_t *v, rect_t m) {
    rtc_time_t now; i32 tn = today_dnum(&now);
    i32 y0 = m.y + C_TBAR_H;
    /* Head: weekday and date, today in the accent. */
    for (i32 i = 0; i < 7; i++) {
        i32 n = v->week + i, yy, mo, dd; civil(n, &yy, &mo, &dd);
        i32 cx = col_x(m, i), cw = col_x(m, i + 1) - cx;
        bool today = n == tn;
        i32 tw = gfx_str_role_width(WDUP[i], FONT_ROLE_UI, 0, FONT_W_BOLD);
        gfx_str_role(cx + (cw - tw) / 2, gfx_role_label_y(y0 + 1, 14, FONT_ROLE_UI, 0, FONT_W_BOLD), WDUP[i],
                     today ? g_theme->ac_tx : g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
        rect_t b = rect_make(cx + (cw - 32) / 2, y0 + 18, 32, 32);
        if (today) gfx_circle_fill(b.x + 16, b.y + 16, 16, g_theme->ac);
        char t[4]; ksprintf(t, "%d", (int)dd);
        i32 nw = gfx_str_role_width(t, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
        gfx_str_role(b.x + (32 - nw) / 2, gfx_role_label_y(b.y, 32, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR), t,
                     today ? g_theme->ac_ink : g_theme->ink, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
    }
    gfx_hline(m.x, y0 + C_HEAD_H, m.w, g_theme->line);

    rect_t g = rect_make(m.x, y0 + C_HEAD_H + 1, m.w, m.y + m.h - (y0 + C_HEAD_H + 1));
    if (g.h <= 0) return;
    i32 nfull = g.h / C_ROW; if (nfull < 1) nfull = 1;
    i32 nrows = (g.h + C_ROW - 1) / C_ROW;

    /* First hour: 8, earlier when the week has an earlier event, later when one ends past the view. */
    i32 emin = 24 * 60, emax = 0;
    for (u32 i = 0; i < g_cal.nev; i++) {
        const cal_event_t *e = &g_cal.ev[i];
        i32 n = ev_dnum(e);
        if (n < v->week || n >= v->week + 7 || !visible(v, e)) continue;
        i32 a = e->hh * 60 + e->mm, b = a + e->len;
        if (a < emin) emin = a;
        if (b > emax) emax = b;
    }
    i32 fh = 8;
    if (emax > 0) {
        if (emin / 60 < fh) fh = emin / 60;
        i32 endh = (emax + 59) / 60;
        if (endh > fh + nfull) fh = endh - nfull;
        if (fh > emin / 60) fh = emin / 60;
    }
    if (fh + nfull > 24) fh = 24 - nfull;
    if (fh < 0) fh = 0;

    /* Today's column tint, column rules, hour rules. */
    gfx_set_clip(g.x, g.y, g.w, g.h);
    for (i32 i = 0; i < 7; i++) {
        i32 cx = col_x(g, i), cw = col_x(g, i + 1) - cx;
        if (v->week + i == tn) gfx_rect(cx, g.y, cw, g.h, today_tint());
        gfx_vline(cx, g.y, g.h, g_theme->line);
        for (i32 r = 0; r < nrows; r++) gfx_hline(cx + 1, g.y + r * C_ROW + C_ROW - 1, cw - 1, g_theme->line);
    }
    /* Empty hours: hover, click to add. */
    for (i32 i = 0; i < 7; i++) {
        i32 cx = col_x(g, i), cw = col_x(g, i + 1) - cx;
        u32 under = v->week + i == tn ? today_tint() : g_theme->window_body;
        for (i32 r = 0; r < nrows && fh + r < 24; r++) {
            rect_t s = rect_make(cx + 1, g.y + r * C_ROW, cw - 1, C_ROW);
            if (hov(s)) gfx_rect_rounded(s.x, s.y, s.w, s.h, TK_R(6), tk_hover(under));
            hit(s, H_SLOT, i * 100 + fh + r);
        }
    }
    gfx_clear_clip();
    /* Hour labels sit on their rule (the first one on the head's rule). */
    gfx_set_clip(g.x, g.y - 8, C_HRS_W, g.h + 8);
    for (i32 r = 0; r < nrows && fh + r < 24; r++) {
        char t[8]; fmt_hour(fh + r, t);
        i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(g.x + C_HRS_W - 8 - tw, gfx_role_label_y(g.y + r * C_ROW - 7, 14, FONT_ROLE_UI, 0, FONT_W_REGULAR), t,
                     g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
    /* Events, side by side where they overlap. */
    gfx_set_clip(g.x, g.y, g.w, g.h);
    for (i32 i = 0; i < 7; i++) {
        i32 yy, mo, dd; civil(v->week + i, &yy, &mo, &dd);
        u32 idx[24]; u32 n = cal_day_events(&g_cal, yy, mo, dd, idx, 24);
        i32 cx = col_x(g, i) + 1, cw = col_x(g, i + 1) - col_x(g, i) - 1;
        for (u32 a = 0; a < n; a++) {
            const cal_event_t *e = &g_cal.ev[idx[a]];
            if (!visible(v, e)) continue;
            i32 s0 = e->hh * 60 + e->mm, s1 = s0 + e->len;
            u32 lane = 0, lanes = 1;
            for (u32 b = 0; b < n; b++) {
                if (b == a || !visible(v, &g_cal.ev[idx[b]])) continue;
                const cal_event_t *o = &g_cal.ev[idx[b]];
                i32 o0 = o->hh * 60 + o->mm, o1 = o0 + o->len;
                if (o0 < s1 && s0 < o1) { lanes++; if (b < a) lane++; }
            }
            i32 top = (s0 - fh * 60) * C_ROW / 60; if (top < 0) top = 0;
            i32 hgt = e->len * C_ROW / 60 - 3; if (hgt < 22) hgt = 22;
            i32 lw = (cw - 8) / (i32)lanes;
            rect_t r = rect_make(cx + 4 + (i32)lane * lw, g.y + top + 1, lw - (lane + 1 < lanes ? 2 : 0), hgt);
            ev_block(r, e, (i32)idx[a] == v->sel);
            hit(r, H_EVENT, (i32)idx[a]);
        }
    }
    /* Now. */
    i32 nmin = (i32)now.hour * 60 + (i32)now.minute;
    if (tn >= v->week && tn < v->week + 7 && nmin >= fh * 60 && nmin < (fh + nrows) * 60) {
        i32 i = tn - v->week, cx = col_x(g, i), cw = col_x(g, i + 1) - cx;
        i32 ny = g.y + (nmin - fh * 60) * C_ROW / 60;
        gfx_rect(cx - 4, ny, cw + 4, 2, g_theme->error);
        gfx_circle_fill(cx, ny + 1, 5, g_theme->error);
    }
    gfx_clear_clip();
}

/* ---- month ---------------------------------------------------------------------------- */
static void draw_month(const cal_view_t *v, rect_t m) {
    i32 tn = today_dnum(NULL);
    i32 y0 = m.y + C_TBAR_H;
    i32 first = dnum(v->my, v->mm, 1), start = first - wday_of(first);
    i32 rows = ((wday_of(first) + cal_days_in_month(v->my, v->mm)) + 6) / 7;
    for (i32 c = 0; c < 7; c++) {
        i32 cx = m.x + c * m.w / 7, cw = m.x + (c + 1) * m.w / 7 - cx;
        i32 tw = gfx_str_role_width(WDUP[c], FONT_ROLE_UI, 0, FONT_W_BOLD);
        gfx_str_role(cx + (cw - tw) / 2, gfx_role_label_y(y0, 32, FONT_ROLE_UI, 0, FONT_W_BOLD), WDUP[c], g_theme->tx3,
                     FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    gfx_hline(m.x, y0 + 32, m.w, g_theme->line);
    i32 gy = y0 + 33, gh = m.y + m.h - gy;
    if (gh <= 0) return;
    gfx_set_clip(m.x, gy, m.w, gh);
    i32 lh0 = gfx_role_line_h(FONT_ROLE_UI, 0);
    for (i32 i = 0; i < rows * 7; i++) {
        i32 c = i % 7, r = i / 7, n = start + i, yy, mo, dd; civil(n, &yy, &mo, &dd);
        i32 cx = m.x + c * m.w / 7, cw = m.x + (c + 1) * m.w / 7 - cx;
        i32 cy = gy + r * gh / rows, ch = gy + (r + 1) * gh / rows - cy;
        rect_t cell = rect_make(cx, cy, cw, ch);
        if (n == tn) gfx_rect(cx, cy, cw, ch, today_tint());
        else if (hov(cell)) gfx_rect(cx, cy, cw, ch, g_theme->hover);
        if (c) gfx_vline(cx, cy, ch, g_theme->line);
        if (r + 1 < rows) gfx_hline(cx, cy + ch - 1, cw, g_theme->line);
        hit(cell, H_MCELL, n);
        char t[4]; ksprintf(t, "%d", (int)dd);
        rect_t nb = rect_make(cx + 6, cy + 6, 24, 24);
        if (n == tn) gfx_circle_fill(nb.x + 12, nb.y + 12, 12, g_theme->ac);
        i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(nb.x + (24 - tw) / 2, gfx_role_label_y(nb.y, 24, FONT_ROLE_UI, 1, FONT_W_BOLD), t,
                     n == tn ? g_theme->ac_ink : (mo != v->mm ? g_theme->tx3 : g_theme->ink), FONT_ROLE_UI, 1, FONT_W_BOLD);
        /* Event chips. */
        u32 idx[24]; u32 ne = cal_day_events(&g_cal, yy, mo, dd, idx, 24);
        i32 ey = cy + 6 + 24 + 4, chh = lh0 + 6;
        u32 shown = 0, vis = 0;
        for (u32 k = 0; k < ne; k++) if (visible(v, &g_cal.ev[idx[k]])) vis++;
        for (u32 k = 0; k < ne; k++) {
            const cal_event_t *e = &g_cal.ev[idx[k]];
            if (!visible(v, e)) continue;
            bool last_room = ey + 2 * (chh + 2) > cy + ch;
            if (ey + chh > cy + ch - 2 || (last_room && vis - shown > 1)) {
                char more[16]; ksprintf(more, "+%u more", vis - shown);
                if (ey + lh0 <= cy + ch) gfx_str_role(cx + 8, ey + 2, more, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
                break;
            }
            rect_t rr = rect_make(cx + 4, ey, cw - 8, chh);
            u32 col = cal_color(e->cal);
            if ((i32)idx[k] == v->sel) gfx_rect_rounded(rr.x - 2, rr.y - 2, rr.w + 4, rr.h + 4, TK_R(7), col);
            gfx_rect_rounded(rr.x, rr.y, rr.w, rr.h, TK_R(5), hov(rr) ? ui_mix(g_theme->window_body, col, 70) : ev_fill(col));
            gfx_rect(rr.x, rr.y + 2, 3, rr.h - 4, col);
            gfx_str_role_fit(rr.x + 8, rr.y + 3, rr.w - 12, e->title, g_theme->ink, FONT_ROLE_UI, 0, FONT_W_BOLD);
            hit(rr, H_EVENT, (i32)idx[k]);
            ey += chh + 2; shown++;
        }
    }
    gfx_clear_clip();
}

/* ---- the event editor (.prev) ------------------------------------------------------------ */
static void draw_editor(const cal_view_t *v, rect_t p) {
    gfx_rect(p.x, p.y, p.w, p.h, g_theme->pane);
    gfx_vline(p.x, p.y, p.h, g_theme->line);
    hit(p, H_PANEL, 0);
    const cal_event_t *e = &g_cal.ev[v->sel];
    i32 x = p.x + 16, w = p.w - 32, y = p.y + 16;

    ui_label(x, gfx_role_label_y(y, 26, FONT_ROLE_UI, 0, FONT_W_BOLD), "Event");
    rect_t cl = rect_make(x + w - 26, y, 26, 26);
    ib_draw(cl, UI_GLYPH_CLOSE, 13, g_theme->pane); hit(cl, H_CLOSE, 0);
    y += 26 + 12;

    /* Title field. */
    rect_t f = rect_make(x, y, w, TK_FIELD_H);
    ui_field_frame(f, TK_R_BUTTON, v->editing);
    const char *t = v->editing ? v->buf : e->title;
    i32 ty = gfx_role_label_y(f.y, f.h, FONT_ROLE_UI, 1, FONT_W_BOLD);
    if (t[0]) {
        i32 tw = gfx_str_role_width(t, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (tw > f.w - 24) tw = f.w - 24;
        if (v->editing && v->fresh) gfx_rect_rounded(f.x + 11, f.y + 7, tw + 2, f.h - 14, 3, g_theme->ac_soft);   /* selected */
        gfx_str_role_fit(f.x + 12, ty, f.w - 24, t, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (v->editing && !v->fresh) gfx_rect(f.x + 12 + tw + 1, f.y + 8, 2, f.h - 16, g_theme->ac);
    } else {
        gfx_str_role(f.x + 12, ty, "Title", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (v->editing) gfx_rect(f.x + 12, f.y + 8, 2, f.h - 16, g_theme->ac);
    }
    hit(f, H_TITLE, 0);
    y += f.h + 12;

    /* When: "Fri, Nov 27 · 2:00 – 3:30 PM". */
    {
        i32 n = ev_dnum(e), yy, mo, dd; civil(n, &yy, &mo, &dd);
        i32 a = e->hh * 60 + e->mm, b = a + e->len;
        char ta[16], tb[16], s[64];
        bool same = (a / 60 < 12) == ((b / 60) % 24 < 12);
        fmt_time(a / 60, a % 60, !same, ta);
        fmt_time((b / 60) % 24, b % 60, true, tb);
        char m3[4] = { MONTH[mo - 1][0], MONTH[mo - 1][1], MONTH[mo - 1][2], 0 };
        ksprintf(s, "%s, %s %d " RT_DOT " %s " RT_DASH " %s", WD3[wday_of(n)], m3, (int)dd, ta, tb);
        i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1);
        ui_glyph(UI_GLYPH_CLOCK, x, y + (lh - 15) / 2, 15, g_theme->ink);
        rt_draw(x + 15 + 8, y, s, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += lh + 12;
    }

    /* Earlier / Later. */
    rect_t ea = rect_make(x, y, btn_sm_w(UI_GLYPH_NONE, "Earlier"), 28);
    btn_draw(ea, UI_GLYPH_NONE, "Earlier", 0, 0); hit(ea, H_EARLIER, 0);
    rect_t la = rect_make(ea.x + ea.w + 6, y, btn_sm_w(UI_GLYPH_NONE, "Later"), 28);
    btn_draw(la, UI_GLYPH_NONE, "Later", 0, 0); hit(la, H_LATER, 0);
    y += 28 + 12;

    /* Length. */
    static const char *const LL[4] = { "30 min", "1 h", "1.5 h", "2 h" };
    static const i32 LV[4] = { 30, 60, 90, 120 };
    u32 ls = 4;
    for (u32 i = 0; i < 4; i++) if (e->len == LV[i]) ls = i;
    seg_draw(x, y, LL, 4, ls, H_LEN, LV, true);
    y += 30 + 12 + 4;

    ui_label(x, y, "Calendar");
    y += gfx_role_line_h(FONT_ROLE_UI, 0) + 12;
    i32 cx = x;
    for (u32 k = 0; k < CAL_CALS; k++) {
        i32 cw = chip_w(CAL_NAME[k]);
        if (cx + cw > x + w && cx > x) { cx = x; y += TK_CHIP_H + 6; }
        rect_t c = rect_make(cx, y, cw, TK_CHIP_H);
        chip_draw(c, CAL_NAME[k], cal_color(k), e->cal == k);
        hit(c, H_CALSET, (i32)k);
        cx += cw + 6;
    }
    y += TK_CHIP_H + 12;

    /* Remind me. */
    {
        rect_t row = rect_make(x, y, w, 40);
        i32 l1 = gfx_role_line_h(FONT_ROLE_UI, 1);
        i32 ty0 = row.y + (row.h - 2 * l1) / 2;
        gfx_str_role(x, ty0, "Remind me", g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(x, ty0 + l1, "When it starts", g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        ui_toggle(x + w - TK_SW_W, row.y + (row.h - TK_SW_H) / 2, e->rem, hov(row) ? UI_HOVER : UI_NORMAL);
        hit(row, H_REM, 0);
        y += 40;
    }

    /* Done, Delete event. */
    rect_t del = rect_make(x, p.y + p.h - 16 - TK_BTN_H, w, TK_BTN_H);
    rect_t done = rect_make(x, del.y - 12 - TK_BTN_H, w, TK_BTN_H);
    if (done.y > y + 4) {
        btn_draw(done, UI_GLYPH_NONE, "Done", 1, 0); hit(done, H_DONE, 0);
        btn_draw(del, UI_GLYPH_TRASH, "Delete event", 2, g_theme->error); hit(del, H_DEL, 0);
    }
}

/* Care Search: show event idx, its week (or month) in view and the event chosen. */
void app_calendar_show_event(window_t *w, u32 idx) {
    cal_view_t *v = w ? view_of(w) : NULL;
    if (!v || idx >= g_cal.nev) return;
    const cal_event_t *e = &g_cal.ev[idx];
    i32 n = ev_dnum(e);
    v->week = n - wday_of(n);
    v->my = e->y; v->mm = e->m;
    v->sel = (i32)idx;
    v->editing = false;
}

void app_calendar_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    cal_view_t *v = view_of(w);
    if (!v) return;
    cal_layout_t L; layout(w, v, &L);
    wm_pointer(&s_mx, &s_my);
    s_nhit = 0;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    if (L.has_side) draw_side(v, L.side);
    draw_tbar(v, L.main);
    if (v->month) draw_month(v, L.main); else draw_week(v, L.main);
    if (L.has_prev) draw_editor(v, L.prev);
}

/* ---- actions ---------------------------------------------------------------------------- */
static void commit_title(cal_view_t *v) {
    if (v->sel < 0 || v->sel >= (i32)g_cal.nev || !v->editing) return;
    cal_event_t *e = &g_cal.ev[v->sel];
    const char *s = v->buf;
    while (*s == ' ') s++;
    if (!*s) s = "Untitled event";
    kstrncpy(e->title, s, CAL_TITLE_MAX - 1);
    e->title[CAL_TITLE_MAX - 1] = 0;
    v->editing = false; v->fresh = false;
    calendar_save();
}
static void select_event(cal_view_t *v, i32 i) {
    commit_title(v);
    v->sel = i;
    v->editing = false; v->fresh = false;
    if (i >= 0) { kstrncpy(v->buf, g_cal.ev[i].title, CAL_TITLE_MAX - 1); v->buf[CAL_TITLE_MAX - 1] = 0; }
}
static void new_event(cal_view_t *v, i32 n, i32 hh) {
    i32 yy, mo, dd; civil(n, &yy, &mo, &dd);
    commit_title(v);
    if (!cal_add_event(&g_cal, yy, mo, dd, hh, 0, "New event")) { dialog_message("Calendar", "The calendar is full."); return; }
    g_cal.ev[g_cal.nev - 1].cal = cal_for_flow();
    calendar_save();
    select_event(v, (i32)g_cal.nev - 1);
    v->editing = true; v->fresh = true;
}
/* Move the chosen event by delta minutes, across days if it has to. */
static void shift_event(cal_view_t *v, i32 delta) {
    cal_event_t *e = &g_cal.ev[v->sel];
    i32 t = ev_dnum(e) * 1440 + e->hh * 60 + e->mm + delta;
    i32 n = t >= 0 ? t / 1440 : (t - 1439) / 1440, mins = t - n * 1440, yy, mo, dd;
    civil(n, &yy, &mo, &dd);
    if (yy < 1970 || yy > 9999) return;
    e->y = (u16)yy; e->m = (u8)mo; e->d = (u8)dd; e->hh = (u8)(mins / 60); e->mm = (u8)(mins % 60);
    e->fired = false;
    calendar_save();
}
static void step(cal_view_t *v, i32 dir) {
    if (v->month) cal_add_months(&v->my, &v->mm, dir);
    else v->week += 7 * dir;
}
static void show_week_of(cal_view_t *v, i32 n) {
    i32 yy, mo, dd; civil(n, &yy, &mo, &dd);
    v->week = n - wday_of(n); v->my = yy; v->mm = mo; v->month = false;
}
static void show_month(cal_view_t *v) {
    i32 yy, mo, dd; civil(v->week + 3, &yy, &mo, &dd);
    v->my = yy; v->mm = mo; v->month = true;
}
static void add_now(cal_view_t *v) {
    rtc_time_t t; i32 tn = today_dnum(&t);
    i32 hh = (i32)t.hour + 1; if (hh < 8) hh = 8; if (hh > 17) hh = 17;
    show_week_of(v, tn);
    new_event(v, tn, hh);
}

void app_calendar_click(window_t *w, i32 x, i32 y) {
    cal_view_t *v = view_of(w);
    if (!v) return;
    for (i32 i = (i32)s_nhit - 1; i >= 0; i--) {
        const chit_t *h = &s_hit[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->kind != H_TITLE && v->editing) commit_title(v);
        bool have = v->sel >= 0 && v->sel < (i32)g_cal.nev;
        cal_event_t *e = have ? &g_cal.ev[v->sel] : NULL;
        switch (h->kind) {
        case H_TODAY:  go_today(v); break;
        case H_PREV:   step(v, -1); break;
        case H_NEXT:   step(v, 1); break;
        case H_SPREV:  step(v, -1); break;
        case H_SNEXT:  step(v, 1); break;
        case H_VIEW:
            if (h->arg == 1 && !v->month) show_month(v);
            else if (h->arg == 0 && v->month) {
                rtc_time_t t; i32 tn = today_dnum(&t);
                show_week_of(v, ((i32)t.year == v->my && (i32)t.month == v->mm) ? tn : dnum(v->my, v->mm, 1));
            }
            break;
        case H_ADD:    add_now(v); break;
        case H_MINI:   show_week_of(v, h->arg); break;
        case H_MCELL:  show_week_of(v, h->arg); break;
        case H_CALVIS: v->hide ^= (u8)(1u << h->arg); break;
        case H_SLOT:   new_event(v, v->week + h->arg / 100, h->arg % 100); break;
        case H_EVENT:  select_event(v, h->arg == v->sel ? -1 : h->arg); break;
        case H_CLOSE: case H_DONE: select_event(v, -1); break;
        case H_TITLE:  if (have && !v->editing) { kstrcpy(v->buf, e->title); v->editing = true; v->fresh = false; } break;
        case H_EARLIER: if (e) shift_event(v, -30); break;
        case H_LATER:   if (e) shift_event(v, 30); break;
        case H_LEN:     if (e) { e->len = (u16)h->arg; calendar_save(); } break;
        case H_CALSET:  if (e) { e->cal = (u8)h->arg; calendar_save(); } break;
        case H_REM:     if (e) { e->rem = !e->rem; e->fired = false; calendar_save(); } break;
        case H_DEL:
            if (have) { cal_remove_event(&g_cal, (u32)v->sel); calendar_save(); }
            v->sel = -1; v->editing = false;
            break;
        default: break;
        }
        return;
    }
}

void app_calendar_key(window_t *w, char c) {
    cal_view_t *v = view_of(w);
    if (!v) return;
    if (v->editing && v->sel >= 0) {
        u32 l = (u32)kstrlen(v->buf);
        if (c == '\n' || c == '\r' || c == 27) { select_event(v, -1); return; }
        if (c == '\b') { if (v->fresh) { v->buf[0] = 0; v->fresh = false; } else if (l) v->buf[l - 1] = 0; return; }
        if (c >= 32 && c <= 126) {
            if (v->fresh) { l = 0; v->fresh = false; }
            if (l + 1 < CAL_TITLE_MAX) { v->buf[l] = c; v->buf[l + 1] = 0; }
        }
        return;
    }
    if (v->sel >= 0 && (c == 27 || c == '\n')) { select_event(v, -1); return; }
    if (v->sel >= 0 && c == (char)KEY_NAV_DELETE) { cal_remove_event(&g_cal, (u32)v->sel); calendar_save(); v->sel = -1; return; }
    if (c == (char)KEY_NAV_LEFT)       step(v, -1);
    else if (c == (char)KEY_NAV_RIGHT) step(v, 1);
    else if (c == 't' || c == 'T')     go_today(v);
    else if (c == 'm' || c == 'M')     { if (!v->month) show_month(v); else show_week_of(v, dnum(v->my, v->mm, 1)); }
    else if (c == 'n' || c == 'N')     add_now(v);
}
