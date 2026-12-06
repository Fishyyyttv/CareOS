/* apps/cal_model.c -- see cal_model.h (pure; host-tested). */
#include "cal_model.h"

static bool leap(i32 y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

i32 cal_days_in_month(i32 y, i32 m) {
    static const u8 D[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 0;
    return m == 2 && leap(y) ? 29 : D[m - 1];
}

i32 cal_weekday(i32 y, i32 m, i32 d) {             /* Sakamoto */
    static const i32 T[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + T[m - 1] + d) % 7;
}

void cal_add_months(i32 *y, i32 *m, i32 delta) {
    i32 t = *y * 12 + (*m - 1) + delta;
    *y = t / 12; *m = t % 12 + 1;
}

void cal_store_init(cal_store_t *st) { st->nev = 0; st->nal = 0; }

static bool valid_day(i32 y, i32 m, i32 d) { return y >= 1970 && y <= 9999 && d >= 1 && d <= cal_days_in_month(y, m); }

bool cal_add_event(cal_store_t *st, i32 y, i32 m, i32 d, i32 hh, i32 mm, const char *title) {
    if (st->nev >= CAL_EVENTS_MAX || !valid_day(y, m, d) || hh < 0 || hh > 23 || mm < 0 || mm > 59 || !title || !title[0]) return false;
    cal_event_t *e = &st->ev[st->nev++];
    e->y = (u16)y; e->m = (u8)m; e->d = (u8)d; e->hh = (u8)hh; e->mm = (u8)mm; e->fired = false;
    e->len = 60; e->cal = 0; e->rem = true;
    u32 i = 0;
    while (title[i] && i < CAL_TITLE_MAX - 1) { e->title[i] = title[i] == '\n' ? ' ' : title[i]; i++; }
    e->title[i] = 0;
    return true;
}

void cal_remove_event(cal_store_t *st, u32 i) {
    if (i >= st->nev) return;
    for (u32 k = i + 1; k < st->nev; k++) st->ev[k - 1] = st->ev[k];
    st->nev--;
}

bool cal_add_alarm(cal_store_t *st, i32 hh, i32 mm) {
    if (st->nal >= CAL_ALARMS_MAX || hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
    cal_alarm_t *a = &st->al[st->nal++];
    a->hh = (u8)hh; a->mm = (u8)mm; a->on = true; a->fired_y = 0; a->fired_m = 0; a->fired_d = 0;
    return true;
}

void cal_remove_alarm(cal_store_t *st, u32 i) {
    if (i >= st->nal) return;
    for (u32 k = i + 1; k < st->nal; k++) st->al[k - 1] = st->al[k];
    st->nal--;
}

/* ---- parsing ------------------------------------------------------------- */
static bool num(const char **p, const char *end, u32 digits, i32 *out) {
    i32 v = 0;
    for (u32 i = 0; i < digits; i++) {
        if (*p >= end || **p < '0' || **p > '9') return false;
        v = v * 10 + (**p - '0'); (*p)++;
    }
    *out = v; return true;
}
static bool lit(const char **p, const char *end, char c) { if (*p >= end || **p != c) return false; (*p)++; return true; }
static bool word(const char **p, const char *end, const char *w) {
    const char *q = *p;
    while (*w) { if (q >= end || *q != *w) return false; q++; w++; }
    *p = q; return true;
}

static void parse_line(cal_store_t *st, const char *p, const char *end) {
    i32 y, m, d, hh, mm, on;
    if (word(&p, end, "event ")) {
        if (!num(&p, end, 4, &y) || !lit(&p, end, '-') || !num(&p, end, 2, &m) || !lit(&p, end, '-') ||
            !num(&p, end, 2, &d) || !lit(&p, end, ' ') || !num(&p, end, 2, &hh) || !lit(&p, end, ':') ||
            !num(&p, end, 2, &mm) || !lit(&p, end, ' ')) return;
        i32 len = 60, cal = 0, rem = 1;
        {   /* optional "~len/cal/rem " */
            const char *q = p; i32 v = 0, nd = 0;
            if (lit(&q, end, '~')) {
                while (q < end && *q >= '0' && *q <= '9' && nd < 4) { v = v * 10 + (*q++ - '0'); nd++; }
                i32 c, r;
                if (nd && lit(&q, end, '/') && num(&q, end, 1, &c) && lit(&q, end, '/') && num(&q, end, 1, &r) &&
                    lit(&q, end, ' ') && v >= 5 && v <= 24 * 60 && c < CAL_CALS) { len = v; cal = c; rem = r; p = q; }
            }
        }
        char t[CAL_TITLE_MAX]; u32 n = 0;
        while (p < end && n < CAL_TITLE_MAX - 1) t[n++] = *p++;
        t[n] = 0;
        if (cal_add_event(st, y, m, d, hh, mm, t)) {
            cal_event_t *e = &st->ev[st->nev - 1];
            e->len = (u16)len; e->cal = (u8)cal; e->rem = rem != 0;
        }
    } else if (word(&p, end, "alarm ")) {
        if (!num(&p, end, 2, &hh) || !lit(&p, end, ':') || !num(&p, end, 2, &mm) || !lit(&p, end, ' ') ||
            !num(&p, end, 1, &on)) return;
        if (cal_add_alarm(st, hh, mm)) st->al[st->nal - 1].on = on != 0;
    }
}

void cal_parse(cal_store_t *st, const char *text, u32 len) {
    const char *p = text, *end = text + len;
    while (p < end) {
        const char *e = p;
        while (e < end && *e != '\n') e++;
        parse_line(st, p, e);
        p = e < end ? e + 1 : e;
    }
}

static u32 put(char *out, u32 n, u32 cap, const char *s) { while (*s && n + 1 < cap) out[n++] = *s++; out[n] = 0; return n; }
static u32 put2(char *out, u32 n, u32 cap, i32 v, u32 digits) {
    char b[5]; for (i32 i = (i32)digits - 1; i >= 0; i--) { b[i] = (char)('0' + v % 10); v /= 10; }
    b[digits] = 0; return put(out, n, cap, b);
}

u32 cal_serialize(const cal_store_t *st, char *out, u32 cap) {
    u32 n = 0; if (!cap) return 0; out[0] = 0;
    n = put(out, n, cap, "careos-calendar 1\n");
    for (u32 i = 0; i < st->nev; i++) {
        const cal_event_t *e = &st->ev[i];
        if (n + 34 + CAL_TITLE_MAX >= cap) break;
        n = put(out, n, cap, "event "); n = put2(out, n, cap, e->y, 4); n = put(out, n, cap, "-");
        n = put2(out, n, cap, e->m, 2); n = put(out, n, cap, "-"); n = put2(out, n, cap, e->d, 2);
        n = put(out, n, cap, " "); n = put2(out, n, cap, e->hh, 2); n = put(out, n, cap, ":");
        n = put2(out, n, cap, e->mm, 2); n = put(out, n, cap, " ");
        if (e->len != 60 || e->cal != 0 || !e->rem) {
            u32 l = e->len > 1440 ? 1440 : e->len;
            n = put(out, n, cap, "~"); n = put2(out, n, cap, (i32)l, l >= 1000 ? 4u : l >= 100 ? 3u : l >= 10 ? 2u : 1u);
            n = put(out, n, cap, "/"); n = put2(out, n, cap, e->cal % CAL_CALS, 1);
            n = put(out, n, cap, e->rem ? "/1 " : "/0 ");
        }
        n = put(out, n, cap, e->title);
        n = put(out, n, cap, "\n");
    }
    for (u32 i = 0; i < st->nal; i++) {
        const cal_alarm_t *a = &st->al[i];
        if (n + 16 >= cap) break;
        n = put(out, n, cap, "alarm "); n = put2(out, n, cap, a->hh, 2); n = put(out, n, cap, ":");
        n = put2(out, n, cap, a->mm, 2); n = put(out, n, cap, a->on ? " 1\n" : " 0\n");
    }
    return n;
}

/* ---- queries --------------------------------------------------------------- */
u32 cal_day_events(const cal_store_t *st, i32 y, i32 m, i32 d, u32 *idx, u32 max) {
    u32 n = 0;
    for (u32 i = 0; i < st->nev && n < max; i++) {
        const cal_event_t *e = &st->ev[i];
        if (e->y != y || e->m != m || e->d != d) continue;
        u32 k = n++;                                 /* insertion by time */
        while (k && (st->ev[idx[k - 1]].hh * 60 + st->ev[idx[k - 1]].mm) > (e->hh * 60 + e->mm)) { idx[k] = idx[k - 1]; k--; }
        idx[k] = i;
    }
    return n;
}

bool cal_day_has_events(const cal_store_t *st, i32 y, i32 m, i32 d) {
    for (u32 i = 0; i < st->nev; i++) if (st->ev[i].y == y && st->ev[i].m == m && st->ev[i].d == d) return true;
    return false;
}

u32 cal_next_due(cal_store_t *st, const cal_when_t *t, u32 *ev, u32 *al) {
    for (u32 i = 0; i < st->nev; i++) {
        cal_event_t *e = &st->ev[i];
        if (!e->fired && e->rem && e->y == t->y && e->m == t->m && e->d == t->d && e->hh == t->hh && e->mm == t->mm) {
            e->fired = true; *ev = i; return 1;
        }
    }
    for (u32 i = 0; i < st->nal; i++) {
        cal_alarm_t *a = &st->al[i];
        if (!a->on || a->hh != t->hh || a->mm != t->mm) continue;
        if (a->fired_y == t->y && a->fired_m == t->m && a->fired_d == t->d) continue;
        a->fired_y = (u16)t->y; a->fired_m = (u8)t->m; a->fired_d = (u8)t->d;
        *al = i; return 2;
    }
    return 0;
}

void cal_fmt_duration(u32 ms, char *out) {
    u32 s = ms / 1000u, h = s / 3600u, m = s / 60u % 60u; s %= 60u;
    u32 n = 0;
    if (h) { n = put2(out, 0, 16, (i32)h, h >= 10 ? 2u : 1u); n = put(out, n, 16, ":"); }
    else out[0] = 0;
    n = put2(out, n, 16, (i32)m, 2); n = put(out, n, 16, ":"); put2(out, n, 16, (i32)s, 2);
}

void cal_fmt_stopwatch(u32 ms, char *out) {
    u32 cs = ms / 10u % 100u, s = ms / 1000u % 60u, m = ms / 60000u;
    u32 n = put2(out, 0, 16, (i32)(m > 99 ? 99 : m), 2);
    n = put(out, n, 16, ":"); n = put2(out, n, 16, (i32)s, 2); n = put(out, n, 16, "."); put2(out, n, 16, (i32)cs, 2);
}
