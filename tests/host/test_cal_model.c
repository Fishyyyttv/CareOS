#include "pure.h"
#include "cal_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_month_math(void) {
    assert(cal_days_in_month(2026, 2) == 28);
    assert(cal_days_in_month(2028, 2) == 29);
    assert(cal_days_in_month(2100, 2) == 28);
    assert(cal_days_in_month(2000, 2) == 29);
    assert(cal_days_in_month(2026, 11) == 30 && cal_days_in_month(2026, 12) == 31);
    assert(cal_weekday(2026, 11, 27) == 5);          /* a Friday */
    assert(cal_weekday(2026, 1, 1) == 4);            /* a Thursday */
}
static void test_add_months(void) {
    i32 y = 2026, m = 12; cal_add_months(&y, &m, 1); assert(y == 2027 && m == 1);
    cal_add_months(&y, &m, -2); assert(y == 2026 && m == 11);
}
static void test_parse_roundtrip(void) {
    const char *text = "careos-calendar 1\n"
                       "event 2026-11-27 09:30 Stand-up\n"
                       "event 2026-11-27 14:00 Dentist, bring card\n"
                       "event bad line\n"
                       "event 2026-13-01 10:00 No such month\n"
                       "alarm 07:15 1\n"
                       "alarm 25:00 1\n"
                       "alarm 22:05 0\n";
    cal_store_t st; cal_store_init(&st);
    cal_parse(&st, text, (u32)strlen(text));
    assert(st.nev == 2 && st.nal == 2);
    assert(st.ev[1].hh == 14 && strcmp(st.ev[1].title, "Dentist, bring card") == 0);
    assert(st.al[0].hh == 7 && st.al[0].mm == 15 && st.al[0].on);
    assert(!st.al[1].on);
    char buf[1024];
    u32 n = cal_serialize(&st, buf, sizeof buf);
    cal_store_t back; cal_store_init(&back);
    cal_parse(&back, buf, n);
    assert(back.nev == 2 && back.nal == 2 && strcmp(back.ev[0].title, "Stand-up") == 0);
}
static void test_add_and_day_list_sorted(void) {
    cal_store_t st; cal_store_init(&st);
    assert(cal_add_event(&st, 2026, 11, 27, 15, 0, "Later"));
    assert(cal_add_event(&st, 2026, 11, 27, 8, 45, "Early"));
    assert(cal_add_event(&st, 2026, 11, 28, 9, 0, "Tomorrow"));
    u32 idx[8];
    u32 n = cal_day_events(&st, 2026, 11, 27, idx, 8);
    assert(n == 2 && strcmp(st.ev[idx[0]].title, "Early") == 0 && strcmp(st.ev[idx[1]].title, "Later") == 0);
    assert(cal_day_has_events(&st, 2026, 11, 28) && !cal_day_has_events(&st, 2026, 11, 29));
    cal_remove_event(&st, idx[0]);
    assert(st.nev == 2);
}
static void test_rejects_bad_input(void) {
    cal_store_t st; cal_store_init(&st);
    assert(!cal_add_event(&st, 2026, 2, 30, 9, 0, "x"));     /* no Feb 30 */
    assert(!cal_add_event(&st, 2026, 2, 3, 24, 0, "x"));
    assert(!cal_add_alarm(&st, 7, 60));
    assert(cal_add_alarm(&st, 7, 0));
}
static void test_due(void) {
    cal_store_t st; cal_store_init(&st);
    cal_add_event(&st, 2026, 11, 27, 9, 30, "Stand-up");
    cal_add_alarm(&st, 7, 15);
    cal_when_t t = { 2026, 11, 27, 9, 29 };
    u32 ev, al;
    assert(!cal_next_due(&st, &t, &ev, &al));
    t.mm = 30;
    assert(cal_next_due(&st, &t, &ev, &al) == 1 && ev == 0);   /* the event fires once */
    assert(!cal_next_due(&st, &t, &ev, &al));
    cal_when_t a = { 2026, 11, 28, 7, 15 };
    assert(cal_next_due(&st, &a, &ev, &al) == 2 && al == 0);   /* the alarm fires */
    assert(!cal_next_due(&st, &a, &ev, &al));                  /* once a day */
    cal_when_t b = { 2026, 11, 29, 7, 15 };
    assert(cal_next_due(&st, &b, &ev, &al) == 2);              /* and again the next day */
}
static void test_fmt(void) {
    char b[16];
    cal_fmt_duration(0, b); assert(strcmp(b, "00:00") == 0);
    cal_fmt_duration(65000, b); assert(strcmp(b, "01:05") == 0);
    cal_fmt_duration(3600000 + 61000, b); assert(strcmp(b, "1:01:01") == 0);
    cal_fmt_stopwatch(61234, b); assert(strcmp(b, "01:01.23") == 0);
}
int main(void) {
    test_month_math(); test_add_months(); test_parse_roundtrip(); test_add_and_day_list_sorted();
    test_rejects_bad_input(); test_due(); test_fmt();
    puts("cal_model OK");
    return 0;
}
