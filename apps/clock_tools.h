/* apps/clock_tools.h -- what Clock and Calendar share, and what keeps running
 * when their windows are closed: the calendar store (~/.calendar: events and
 * alarms), the focus timer, the stopwatch, and a once-a-second shell tick that
 * fires reminders and alarms through the normal notifications (so Focus and
 * Later hold them like any other). */
#ifndef CAREOS_CLOCK_TOOLS_H
#define CAREOS_CLOCK_TOOLS_H
#include "cal_model.h"

extern cal_store_t g_cal;
void calendar_load(void);                  /* at sign-in */
void calendar_save(void);                  /* after every change */
void clock_tools_tick(void);               /* gui loop, about once a second */
bool clock_tools_live(void);               /* a timer or stopwatch is running (Clock redraws) */

/* Focus timer: a countdown that turns the current Flow's Focus on while it runs. */
typedef struct { bool running, paused, focus_set; u32 dur_ms, end_ms, left_ms; } focus_timer_t;
extern focus_timer_t g_timer;
void timer_set_minutes(u32 min);
void timer_start(void);
void timer_pause(void);
void timer_reset(void);
u32  timer_left_ms(void);

/* Stopwatch with up to four laps. */
#define SW_LAPS 4
typedef struct { bool running; u32 t0, acc; u32 lap[SW_LAPS]; u32 nlap; } stopwatch_t;
extern stopwatch_t g_sw;
void sw_toggle(void);
void sw_lap(void);
void sw_reset(void);
u32  sw_elapsed_ms(void);

#endif
