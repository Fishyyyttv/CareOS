/* apps/cal_model.h -- Calendar events and Clock alarms (pure; host-tested).
 *
 * One text file per user, ~/.calendar:
 *   careos-calendar 1
 *   event 2026-11-27 09:30 Stand-up
 *   alarm 07:15 1
 * A line that does not parse is skipped. */
#ifndef CAREOS_CAL_MODEL_H
#define CAREOS_CAL_MODEL_H
#include "pure.h"

#define CAL_EVENTS_MAX 128
#define CAL_ALARMS_MAX 8
#define CAL_TITLE_MAX  48

/* len: minutes (default 60). cal: which calendar, 0 Develop 1 Study 2 Create
 * 3 Personal (default 0). rem: notify when it starts (default on). Saved as an
 * optional "~len/cal/rem " token before the title, only when not the default:
 *   event 2026-11-27 14:00 ~90/1/1 Paging and address spaces */
#define CAL_CALS 4
typedef struct { u16 y; u8 m, d, hh, mm; bool fired; u16 len; u8 cal; bool rem; char title[CAL_TITLE_MAX]; } cal_event_t;
typedef struct { u8 hh, mm; bool on; u16 fired_y; u8 fired_m, fired_d; } cal_alarm_t;
typedef struct {
    cal_event_t ev[CAL_EVENTS_MAX]; u32 nev;
    cal_alarm_t al[CAL_ALARMS_MAX]; u32 nal;
} cal_store_t;
typedef struct { i32 y, m, d, hh, mm; } cal_when_t;

i32  cal_days_in_month(i32 y, i32 m);
i32  cal_weekday(i32 y, i32 m, i32 d);              /* 0 = Sunday */
void cal_add_months(i32 *y, i32 *m, i32 delta);

void cal_store_init(cal_store_t *st);
void cal_parse(cal_store_t *st, const char *text, u32 len);
u32  cal_serialize(const cal_store_t *st, char *out, u32 cap);

bool cal_add_event(cal_store_t *st, i32 y, i32 m, i32 d, i32 hh, i32 mm, const char *title);
void cal_remove_event(cal_store_t *st, u32 i);
u32  cal_day_events(const cal_store_t *st, i32 y, i32 m, i32 d, u32 *idx, u32 max);   /* sorted by time */
bool cal_day_has_events(const cal_store_t *st, i32 y, i32 m, i32 d);

bool cal_add_alarm(cal_store_t *st, i32 hh, i32 mm);
void cal_remove_alarm(cal_store_t *st, u32 i);

/* What is due at minute `now`: 0 nothing, 1 event *ev, 2 alarm *al. Each fires
 * once (events once ever, alarms once a day); call until it returns 0. */
u32  cal_next_due(cal_store_t *st, const cal_when_t *now, u32 *ev, u32 *al);

void cal_fmt_duration(u32 ms, char *out);          /* "05:00", "1:01:01" */
void cal_fmt_stopwatch(u32 ms, char *out);         /* "01:01.23" */

#endif
