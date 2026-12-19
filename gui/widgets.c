/* CareOS gui/widgets.c -- movable desktop widgets.
 *
 * Three frosted-glass cards live on the desktop, behind every window: a live
 * Clock, a Calendar for the current month, and a System meter. They are drawn
 * each frame right after the wallpaper and before the windows, and they can be
 * dragged anywhere between the top bar and the dock.
 *
 * Everything here is integer-only (freestanding kernel: no libc, no FPU). Time
 * and date come from the RTC; the system meter reads the same real kernel stats
 * the System Monitor app uses (kmem_used / kheap_size, timer_ms,
 * task_count_active) -- no fabricated "live" numbers.
 */
#include "kernel.h"
#include "gui.h"
#include "widgets.h"
#include "ui.h"
#include "perf.h"
#include "careshell.h"
#include "../kernel/ext2.h"

/* -- Layout constants (all padding is a multiple of CDL_SP = 8) ------------ */
#define WGT_W        300      /* shared card width (Desktop artboard)        */
#define WGT_GAP      14       /* gap between cards                           */
#define WGT_MARGIN   24       /* clearance from the screen edge / menu bar   */

/* -- State ----------------------------------------------------------------- */
static dwidget_t s_widget[WIDGET_KIND_COUNT];
static i32       s_dragging = -1;   /* index of card being dragged, or -1    */
static bool      s_ready    = false;
static u32       s_visible  = 7u;   /* bit per dwidget_kind_t: Theme Studio can hide cards */

void widgets_set_mask(u32 m) { s_visible = m & 7u; s_dragging = -1; }
u32  widgets_get_mask(void)  { return s_visible; }

/* ============================================================================
 * Date / time helpers (integer only)
 * ==========================================================================*/

static const char *k_month_full[] = {
    "January","February","March","April","May","June",
    "July","August","September","October","November","December"
};
static const char *k_weekday_full[] = {
    "Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"
};

static bool is_leap(i32 y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static i32 days_in_month(i32 m, i32 y) {
    static const i32 d[] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (m == 2 && is_leap(y)) return 29;
    if (m < 1 || m > 12) return 30;
    return d[m - 1];
}

/* Sakamoto's algorithm: 0 = Sunday .. 6 = Saturday, for a Gregorian date. */
static i32 day_of_week(i32 y, i32 m, i32 d) {
    static const i32 t[] = { 0,3,2,5,0,3,5,1,4,6,2,4 };
    if (m < 3) y -= 1;
    return (y + y/4 - y/100 + y/400 + t[m - 1] + d) % 7;
}

/* Local time: the RTC runs on UTC; settings hold the zone offset in minutes
 * (onboarding's Region step, default UTC-7 -- what CareOS always showed).
 * The date rolls forward or back across month and year ends. */
static void read_local_time(rtc_time_t *out) {
    rtc_read(out);
    const careos_settings_t *cfg = settings_get();
    i32 off = cfg ? cfg->tz_offset_min : -420;
    i32 mins = (i32)out->hour * 60 + (i32)out->minute + off;
    i32 y = (i32)out->year, m = (i32)out->month, d = (i32)out->day;
    if (m < 1 || m > 12) m = 1;
    while (mins < 0) {
        mins += 1440;
        if (--d < 1) {
            if (--m < 1) { m = 12; y--; }
            d = days_in_month(m, y);
        }
    }
    while (mins >= 1440) {
        mins -= 1440;
        if (++d > days_in_month(m, y)) {
            d = 1;
            if (++m > 12) { m = 1; y++; }
        }
    }
    out->year = (u16)y; out->month = (u8)m; out->day = (u8)d;
    out->hour = (u8)(mins / 60); out->minute = (u8)(mins % 60);
}

/* Public wrappers so apps (e.g. Clock) show exactly the widgets' local time. */
void clock_read_local(rtc_time_t *out) { read_local_time(out); }
i32  clock_day_of_week(i32 y, i32 m, i32 d) { return day_of_week(y, m, d); }

/* ============================================================================
 * The desktop glance (CareOS Next): one small card at the top right with the
 * day, the date and two real meters -- Processor and Memory. A click opens
 * Monitor. Storage joins as a third meter when a disk is mounted. It replaces
 * the v10 clock, calendar and system cards: the clock lives in the Shelf.
 * ==========================================================================*/
#define GL_W     216
#define GL_PAD_X 16
#define GL_PAD_Y 14
#define GL_GAP   10

static bool disk_pct(u32 *pct) { return ext2_usage(pct); }
static bool s_hover = false;

static i32 glance_h(u32 meters) {
    i32 row = gfx_role_line_h(FONT_ROLE_UI, 0) + 5 + TK_METER_H;
    return GL_PAD_Y + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + (i32)meters * (GL_GAP + row) + GL_PAD_Y;
}

static rect_t glance_rect(void) {
    u32 dp;
    rect_t f = shell_free();
    return rect_make(f.x + f.w - 16 - GL_W, f.y + 16, GL_W, glance_h(disk_pct(&dp) ? 3 : 2));
}

void widgets_init(void) {
    s_widget[0].rect = glance_rect();
    s_dragging = -1;
    s_ready    = true;
}

static void meter_row(i32 x, i32 *y, i32 w, const char *label, u32 pct) {
    char v[8];
    if (pct > 100) pct = 100;
    ksprintf(v, "%u%%", pct);
    gfx_str_role(x, *y, label, g_theme->dim, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role(x + w - gfx_str_role_width(v, FONT_ROLE_UI, 0, FONT_W_REGULAR), *y, v, g_theme->dim,
                 FONT_ROLE_UI, 0, FONT_W_REGULAR);
    *y += gfx_role_line_h(FONT_ROLE_UI, 0) + 5;
    ui_progress(rect_make(x, *y, w, TK_METER_H), pct, g_theme->ac);
    *y += TK_METER_H + GL_GAP;
}

void widgets_draw(mouse_t *m) {
    (void)m;
    if (!s_ready) widgets_init();
    if (!(s_visible & 1u)) return;
    rect_t r = glance_rect();
    s_widget[0].rect = r;
    if (s_hover) r.y -= 1;                                  /* hover lifts it 1 px */
    ui_shadow(r, TK_R_POP, false);
    ui_surface(r, TK_R_POP, g_theme->surface);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->line);

    rtc_time_t t;
    read_local_time(&t);
    i32 x = r.x + GL_PAD_X, w = r.w - 2 * GL_PAD_X, y = r.y + GL_PAD_Y;
    const char *day = k_weekday_full[day_of_week((i32)t.year, (i32)t.month, (i32)t.day) % 7];
    char date[24], mon[4] = { 0, 0, 0, 0 };
    if (t.month >= 1 && t.month <= 12) kmemcpy(mon, k_month_full[t.month - 1], 3);
    ksprintf(date, "%s %d", mon, (int)t.day);
    /* The day in the display face at 22 px / 700 (Bricolage's lighter cut), the
     * date 12.5 px --tx2 on the same baseline (align-items: baseline). */
    i32 dh = gfx_role_line_h(FONT_ROLE_DISPLAY, 1);
    i32 base = y + gfx_role_baseline(FONT_ROLE_DISPLAY, 1, FONT_W_REGULAR);
    gfx_str_role(x, y, day, g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_REGULAR);
    gfx_str_role(x + w - gfx_str_role_width(date, FONT_ROLE_UI, 1, FONT_W_REGULAR),
                 base - gfx_role_baseline(FONT_ROLE_UI, 1, FONT_W_REGULAR), date, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    y += dh + GL_GAP;

    u32 cpu = perf_cpu_busy_pct(), disk = 0;
    u32 mem = (u32)((u64)kmem_used() * 100u / (u64)kheap_size());
    meter_row(x, &y, w, "Processor", cpu);
    meter_row(x, &y, w, "Memory", mem);
    if (disk_pct(&disk)) meter_row(x, &y, w, "Storage", disk);
}

void shell_launch(app_id_t app, const char *name);          /* gui/taskbar.c */

bool widgets_handle_mouse(mouse_t *m) {
    if (!s_ready) widgets_init();
    if (!(s_visible & 1u)) { s_hover = false; return false; }
    s_hover = rect_contains(glance_rect(), m->x, m->y);
    if (s_hover && m->left_clicked) { shell_launch(APP_SYSMON, "Monitor"); return true; }
    return s_hover;
}

u32 widgets_layer_key(void) {
    rtc_time_t t;
    read_local_time(&t);
    u32 cpu = perf_cpu_busy_pct() / 5u, mem = (u32)((u64)kmem_used() * 100u / (u64)kheap_size()), disk = 0;
    disk_pct(&disk);
    u32 k = 2166136261u;
    u32 parts[8] = { t.minute, t.hour, t.day, cpu, mem, disk, s_visible, s_hover };
    for (u32 i = 0; i < 8; i++) k = (k ^ parts[i]) * 16777619u;
    return k;
}

bool widgets_dragging(void) { return s_dragging >= 0; }
