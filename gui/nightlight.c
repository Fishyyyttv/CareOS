/* gui/nightlight.c -- see nightlight.h. */
#include "nightlight.h"

/* At full strength green keeps 78 % and blue 42 %: roughly 3400 K from 6500 K. */
void nl_tint(u32 *px, u32 n, u32 strength) {
    if (!strength) return;
    if (strength > 100) strength = 100;
    u32 gm = 256u - strength * 56u / 100u;      /* Q8 multipliers */
    u32 bm = 256u - strength * 148u / 100u;
    for (u32 i = 0; i < n; i++) {
        u32 c = px[i];
        u32 g = ((c >> 8) & 0xFFu) * gm >> 8, b = (c & 0xFFu) * bm >> 8;
        px[i] = (c & 0xFFFF0000u) | (g << 8) | b;
    }
}

bool nl_scheduled_on(u32 hour) { return hour >= 19u || hour < 7u; }

#ifndef HOST_TEST
#include "kernel.h"
#include "gui.h"

static bool s_on, s_sched = true;
static u32  s_strength = 40;

/* gui/shellprefs.c reads and writes the values. */
void shellprefs_night_changed(void);

bool nightlight_enabled(void)   { return s_on; }
u32  nightlight_strength(void)  { return s_strength; }
bool nightlight_scheduled(void) { return s_sched; }

void nightlight_load(bool on, u32 strength, bool scheduled) {   /* from ~/.shell, no save */
    s_on = on; s_strength = strength < 10 ? 10 : strength > 90 ? 90 : strength; s_sched = scheduled;
}
void nightlight_set(bool on, u32 strength, bool scheduled) {
    nightlight_load(on, strength, scheduled);
    shellprefs_night_changed();
}

bool nightlight_active_now(void) {
    if (!s_on) return false;
    if (!s_sched) return true;
    static u32 s_checked_ms = 0xFFFFFFFFu, s_hour;
    u32 now = timer_ms();
    if (s_checked_ms == 0xFFFFFFFFu || now - s_checked_ms > 15000u) {   /* the CMOS read is slow: once in 15 s */
        rtc_time_t t; clock_read_local(&t);
        s_hour = t.hour; s_checked_ms = now;
    }
    return nl_scheduled_on(s_hour);
}
#endif
