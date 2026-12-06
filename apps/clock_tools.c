/* apps/clock_tools.c -- see clock_tools.h. */
#include "apps_common.h"
#include "clock_tools.h"

cal_store_t   g_cal;
focus_timer_t g_timer = { false, false, false, 25u * 60000u, 0, 25u * 60000u };
stopwatch_t   g_sw;

#define CAL_FILE_MAX 8192

void calendar_load(void) {
    cal_store_init(&g_cal);
    fs_node_t *f = carehub_home_file(".calendar", false);
    if (!f || !f->size || f->size > CAL_FILE_MAX) return;
    cal_parse(&g_cal, vfs_file_str(f), f->size);
    /* Events already past when the file is read do not fire again. */
    rtc_time_t t; clock_read_local(&t);
    for (u32 i = 0; i < g_cal.nev; i++) {
        cal_event_t *e = &g_cal.ev[i];
        u32 ek = (u32)e->y * 100000000u + (u32)e->m * 1000000u + (u32)e->d * 10000u + (u32)e->hh * 100u + e->mm;
        u32 nk = (u32)t.year * 100000000u + (u32)t.month * 1000000u + (u32)t.day * 10000u + (u32)t.hour * 100u + t.minute;
        if (ek < nk) e->fired = true;
    }
}

void calendar_save(void) {
    fs_node_t *f = carehub_home_file(".calendar", true);
    if (!f) return;                                 /* a guest: kept for the session only */
    static char buf[CAL_FILE_MAX];
    u32 n = cal_serialize(&g_cal, buf, sizeof buf);
    vfs_write(f, buf, n);
}

/* ---- focus timer ------------------------------------------------------------ */
void timer_set_minutes(u32 min) {
    if (g_timer.running) return;
    if (min < 1) min = 1;
    if (min > 180) min = 180;
    g_timer.dur_ms = g_timer.left_ms = min * 60000u;
    g_timer.paused = false;
}
void timer_start(void) {
    if (g_timer.running) return;
    g_timer.running = true; g_timer.paused = false;
    g_timer.end_ms = timer_ms() + g_timer.left_ms;
    if (!wm_flow_focus(g_current_desktop)) { wm_flow_set_focus(g_current_desktop, true); g_timer.focus_set = true; }
}
static void timer_release_focus(void) {
    if (g_timer.focus_set) { wm_flow_set_focus(g_current_desktop, false); g_timer.focus_set = false; }
}
void timer_pause(void) {
    if (!g_timer.running) return;
    g_timer.left_ms = timer_left_ms();
    g_timer.running = false; g_timer.paused = true;
    timer_release_focus();
}
void timer_reset(void) {
    g_timer.running = false; g_timer.paused = false;
    g_timer.left_ms = g_timer.dur_ms;
    timer_release_focus();
}
u32 timer_left_ms(void) {
    if (!g_timer.running) return g_timer.left_ms;
    u32 now = timer_ms();
    return (i32)(g_timer.end_ms - now) > 0 ? g_timer.end_ms - now : 0;
}

/* ---- stopwatch ---------------------------------------------------------------- */
u32 sw_elapsed_ms(void) { return g_sw.acc + (g_sw.running ? timer_ms() - g_sw.t0 : 0); }
void sw_toggle(void) {
    if (g_sw.running) { g_sw.acc += timer_ms() - g_sw.t0; g_sw.running = false; }
    else { g_sw.t0 = timer_ms(); g_sw.running = true; }
}
void sw_lap(void) {
    if (!g_sw.running) return;
    if (g_sw.nlap == SW_LAPS) { for (u32 i = 1; i < SW_LAPS; i++) g_sw.lap[i - 1] = g_sw.lap[i]; g_sw.nlap--; }
    g_sw.lap[g_sw.nlap++] = sw_elapsed_ms();
}
void sw_reset(void) { kmemset(&g_sw, 0, sizeof g_sw); }

bool clock_tools_live(void) { return g_timer.running || g_sw.running; }

/* ---- the shell tick ----------------------------------------------------------- */
void clock_tools_tick(void) {
    if (g_timer.running && timer_left_ms() == 0) {
        g_timer.running = false;
        g_timer.left_ms = g_timer.dur_ms;
        timer_release_focus();
        char b[64]; ksprintf(b, "%d minutes of focus are done. Take a short break.", (int)(g_timer.dur_ms / 60000u));
        notify_push_ex(APP_CLOCK, "Focus timer", b, NULL, NULL, NULL);
    }
    static u32 s_last_min = 0xFFFFFFFFu, s_last_ms;
    u32 now = timer_ms();
    if (now - s_last_ms < 1000u && s_last_min != 0xFFFFFFFFu) return;   /* the CMOS read: once a second */
    s_last_ms = now;
    rtc_time_t t; clock_read_local(&t);
    u32 key = (u32)t.hour * 60u + t.minute;
    if (key == s_last_min) return;
    s_last_min = key;
    cal_when_t w = { (i32)t.year, (i32)t.month, (i32)t.day, (i32)t.hour, (i32)t.minute };
    u32 ev, al, kind;
    while ((kind = cal_next_due(&g_cal, &w, &ev, &al)) != 0) {
        char b[80];
        if (kind == 1) {
            ksprintf(b, "Now, %02d:%02d", (int)g_cal.ev[ev].hh, (int)g_cal.ev[ev].mm);
            notify_push_ex(APP_CALENDAR, g_cal.ev[ev].title, b, NULL, NULL, NULL);
        } else {
            ksprintf(b, "It is %02d:%02d.", (int)g_cal.al[al].hh, (int)g_cal.al[al].mm);
            notify_push_ex(APP_CLOCK, "Alarm", b, NULL, NULL, NULL);
        }
    }
}
