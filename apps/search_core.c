/* apps/search_core.c -- Care Search pure layer (see search_core.h). */
#include "search_core.h"
#include "settings_index.h"

/* ---- small helpers ---------------------------------------------------------------- */
static u32 c_len(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static char c_lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Appends src to dst (bounded). */
static void c_cat(char *dst, u32 cap, const char *src) {
    u32 n = c_len(dst);
    while (src && *src && n + 1 < cap) dst[n++] = *src++;
    if (n < cap) dst[n] = '\0';
}
static void c_num(char *dst, u32 cap, u32 v, u32 width) {
    char t[12]; u32 n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
    while (n < width && n < 11) t[n++] = '0';
    char o[12]; u32 k = 0;
    while (n) o[k++] = t[--n];
    o[k] = '\0';
    c_cat(dst, cap, o);
}
/* The raw query, lower-case, trimmed, single spaces. */
static void c_norm(const char *raw, char *out, u32 cap) {
    u32 o = 0; bool sp = false;
    while (*raw == ' ') raw++;
    for (; *raw && o + 1 < cap; raw++) {
        if (*raw == ' ') { sp = true; continue; }
        if (sp && o) out[o++] = ' ';
        sp = false;
        if (o + 1 < cap) out[o++] = c_lc(*raw);
    }
    out[o] = '\0';
}
static bool c_eq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* True when every word of q appears (case-insensitive) somewhere in s. */
static bool words_in(const char *q, const char *s) {
    u32 sn = c_len(s);
    while (*q) {
        while (*q == ' ') q++;
        if (!*q) break;
        u32 n = 0;
        while (q[n] && q[n] != ' ') n++;
        bool hit = false;
        for (u32 i = 0; i + n <= sn && !hit; i++) {
            u32 k = 0;
            while (k < n && c_lc(s[i + k]) == c_lc(q[k])) k++;
            hit = k == n;
        }
        if (!hit) return false;
        q += n;
    }
    return true;
}

/* A title matches loosely (fuzzy, as apps do); a keyword list only when
 * every typed word is really in it, so "night" does not pull in pages whose
 * long keyword lines happen to contain n..i..g..h..t. */
static i32 title_kw_score(const char *q, const char *title, const char *kw) {
    i32 s = us_match(q, title);
    if (kw && kw[0] && words_in(q, kw)) {
        i32 k = us_match(q, kw) * 3 / 4;
        if (k > s) s = k;
    }
    return s;
}

/* ---- commands ------------------------------------------------------------------------ */
static sc_command_t s_cmd[SC_CMD_MAX];
static bool         s_cmd_used[SC_CMD_MAX];

int search_register_command(const sc_command_t *c) {
    if (!c || !c->title || !c->title[0] || !c->run) return -1;
    for (int i = 0; i < SC_CMD_MAX; i++)
        if (!s_cmd_used[i]) { s_cmd[i] = *c; s_cmd_used[i] = true; return i; }
    return -1;
}
void search_unregister_command(int h) { if (h >= 0 && h < SC_CMD_MAX) s_cmd_used[h] = false; }
void sc_commands_reset(void) { for (int i = 0; i < SC_CMD_MAX; i++) s_cmd_used[i] = false; }
u32 sc_command_count(void) { u32 n = 0; for (int i = 0; i < SC_CMD_MAX; i++) if (s_cmd_used[i]) n++; return n; }
const sc_command_t *sc_command_get(int h) { return (h >= 0 && h < SC_CMD_MAX && s_cmd_used[h]) ? &s_cmd[h] : NULL; }

void sc_commands_search(const us_query_t *q, us_sink_t *out) {
    /* Commands match the words as typed: "open notes" is not a command, but
     * "lock" or "shut down" is. A verb the grammar stripped ("open ...") is
     * put back so "start focus" can still find "Start Focus". */
    const char *text = q->verb_open || q->nl ? q->raw : q->text;
    if (!text[0]) return;
    for (int i = 0; i < SC_CMD_MAX; i++) {
        if (!s_cmd_used[i]) continue;
        const sc_command_t *c = &s_cmd[i];
        if (c->available && !c->available(c->id, c->ctx)) continue;
        i32 sc = title_kw_score(text, c->title, c->keywords);
        if (sc <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, c->title);
        us_set(r.subtitle, sizeof r.subtitle, c->subtitle ? c->subtitle : "Command");
        r.payload[0] = 0;
        c_cat(r.payload, sizeof r.payload, "cmd:");
        c_num(r.payload, sizeof r.payload, (u32)i, 1);
        r.act[0] = "Run";
        r.glyph = c->glyph;
        r.id = (u32)i;
        r.score = sc;
        us_emit(out, &r);
    }
}

static const sc_command_t *cmd_of(const us_result_t *r) {
    if (!r || r->kind != US_K_ACTION || r->payload[0] != 'c' || r->payload[1] != 'm' || r->payload[2] != 'd' || r->payload[3] != ':')
        return NULL;
    const sc_command_t *c = sc_command_get((int)r->id);
    if (!c || !c_eq(c->title, r->title)) return NULL;     /* the slot was reused */
    return c;
}
bool sc_command_needs_confirm(const us_result_t *r) {
    const sc_command_t *c = cmd_of(r);
    return c && (c->flags & SC_F_CONFIRM);
}
bool sc_command_run(const us_result_t *r) {
    const sc_command_t *c = cmd_of(r);
    if (!c) return false;
    c->run(c->id, c->ctx);
    return true;
}

/* ---- settings -------------------------------------------------------------------------- */
void sc_settings_search(const us_query_t *q, us_sink_t *out) {
    if (!q->text[0] && !q->restricted) return;
    for (u32 i = 0; i < SET_COUNT; i++) {
        const settings_section_t *s = &SETTINGS_SECTIONS[i];
        i32 sc = q->text[0] ? title_kw_score(q->text, s->title, s->keywords) : 50;
        if (sc <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_SETTING);
        us_set(r.title, sizeof r.title, s->title);
        us_set(r.subtitle, sizeof r.subtitle, "Settings");
        us_set(r.payload, sizeof r.payload, s->title);
        r.id = i; r.score = sc;
        us_emit(out, &r);
    }
}

/* ---- calculator -------------------------------------------------------------------------- */
void sc_calc_search(const us_query_t *q, us_sink_t *out) {
    char shown[40], plain[40];
    if (!us_calc_str(q->raw, shown, sizeof shown, true)) return;
    us_calc_str(q->raw, plain, sizeof plain, false);
    us_result_t r; us_result_init(&r, US_K_CALC);
    us_set(r.title, sizeof r.title, shown);
    char sub[US_SUB_MAX]; sub[0] = '\0';
    c_cat(sub, sizeof sub, q->raw);                   /* the footer says Enter copies it */
    us_set(r.subtitle, sizeof r.subtitle, sub);
    us_set(r.payload, sizeof r.payload, plain);
    r.act[0] = "Copy";
    r.score = 2000;                       /* an answer is always the top hit */
    us_emit(out, &r);
}

/* ---- calendar ------------------------------------------------------------------------------ */
static i32 day_of(i32 y, i32 m, i32 d) { return (i32)us_day_number((u32)y, (u32)m, (u32)d); }

void sc_event_when(const cal_event_t *e, const cal_when_t *now, char *out, u32 cap) {
    static const char *const WD[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *const MO[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (!cap) return;
    out[0] = '\0';
    i32 dd = day_of(e->y, e->m, e->d) - day_of(now->y, now->m, now->d);
    bool time = true;
    if (dd == 0) c_cat(out, cap, "Today");
    else if (dd == 1) c_cat(out, cap, "Tomorrow");
    else if (dd == -1) c_cat(out, cap, "Yesterday");
    else {
        if (e->y == now->y) { c_cat(out, cap, WD[cal_weekday(e->y, e->m, e->d) % 7]); c_cat(out, cap, " "); }
        c_num(out, cap, e->d, 1);
        c_cat(out, cap, " ");
        c_cat(out, cap, (e->m >= 1 && e->m <= 12) ? MO[e->m - 1] : "?");
        if (e->y != now->y) { c_cat(out, cap, " "); c_num(out, cap, e->y, 4); time = false; }
    }
    if (time) {
        c_cat(out, cap, ", ");
        c_num(out, cap, e->hh, 2); c_cat(out, cap, ":"); c_num(out, cap, e->mm, 2);
    }
}

void sc_calendar_search(const us_query_t *q, us_sink_t *out, const cal_store_t *st, const cal_when_t *now) {
    if (!st || !now) return;
    char raw[US_QUERY_MAX];
    c_norm(q->raw, raw, sizeof raw);
    if (!raw[0]) return;
    /* A day word lists that day's events. */
    i32 list_dd = 99;
    if (c_eq(raw, "today") || c_eq(raw, "agenda") || c_eq(raw, "events") || c_eq(raw, "events today") ||
        c_eq(raw, "today's events") || c_eq(raw, "schedule") || c_eq(raw, "calendar") || c_eq(raw, "what's on"))
        list_dd = 0;
    else if (c_eq(raw, "tomorrow") || c_eq(raw, "events tomorrow")) list_dd = 1;
    i32 today = day_of(now->y, now->m, now->d);
    i32 nowmin = now->hh * 60 + now->mm;
    for (u32 i = 0; i < st->nev; i++) {
        const cal_event_t *e = &st->ev[i];
        i32 dd = day_of(e->y, e->m, e->d) - today;
        i32 sc;
        if (list_dd != 99) {
            if (dd != list_dd) continue;
            sc = 260 - (i32)(e->hh * 60 + e->mm) / 10;          /* the day in time order */
        } else {
            if (!q->text[0]) continue;
            sc = us_match(q->text, e->title);
            if (sc <= 0) continue;
            if (dd == 0) sc += (e->hh * 60 + e->mm >= nowmin) ? 120 : 40;
            else if (dd > 0 && dd <= 7) sc += 80;
            else if (dd > 7) sc += 40;
            else sc -= 60;                                        /* past */
            if (sc < 1) sc = 1;
        }
        us_result_t r; us_result_init(&r, US_K_EVENT);
        us_set(r.title, sizeof r.title, e->title[0] ? e->title : "Event");
        char when[48]; sc_event_when(e, now, when, sizeof when);
        char sub[US_SUB_MAX]; sub[0] = '\0';
        c_cat(sub, sizeof sub, when);
        c_cat(sub, sizeof sub, "  -  Calendar");
        us_set(r.subtitle, sizeof r.subtitle, sub);
        char pl[16]; pl[0] = '\0';
        c_num(pl, sizeof pl, e->y, 4); c_cat(pl, sizeof pl, "-");
        c_num(pl, sizeof pl, e->m, 2); c_cat(pl, sizeof pl, "-");
        c_num(pl, sizeof pl, e->d, 2);
        us_set(r.payload, sizeof r.payload, pl);
        r.act[0] = "Open in Calendar";
        r.id = i;
        r.score = sc;
        us_emit(out, &r);
    }
}

/* ---- recent files ---------------------------------------------------------------------------- */
void sc_recent_search(const us_query_t *q, us_sink_t *out, const char *const *paths, u32 n) {
    bool files_asked = (q->kinds & US_KIND_BIT(US_K_FILE)) && q->restricted;
    if (!q->text[0] && !(files_asked && q->recent)) return;
    if (q->exts || q->day_lo != US_DAY_ANY) return;              /* the index applies those filters */
    for (u32 i = 0; i < n; i++) {
        const char *p = paths[i];
        if (!p || p[0] != '/') continue;
        const char *name = p;
        for (const char *s = p; *s; s++) if (*s == '/' && s[1]) name = s + 1;
        i32 sc = q->text[0] ? us_match(q->text, name) : 60;
        if (sc <= 0) continue;
        sc += 150 - (i32)i * 10;                                  /* opened lately */
        us_result_t r; us_result_init(&r, US_K_FILE);
        us_set(r.title, sizeof r.title, name);
        char sub[US_SUB_MAX]; sub[0] = '\0';
        c_cat(sub, sizeof sub, "Opened recently  -  ");
        c_cat(sub, sizeof sub, p);
        us_set(r.subtitle, sizeof r.subtitle, sub);
        us_set(r.payload, sizeof r.payload, p);
        r.nact = 3; r.act[0] = "Open"; r.act[1] = "Reveal in Files"; r.act[2] = "Copy Path";
        r.score = sc;
        us_emit(out, &r);
    }
}

/* ---- grouping ----------------------------------------------------------------------------------- */
const char *sc_kind_label(u8 kind) {
    switch (kind) {
    case US_K_APP:     return "Apps";
    case US_K_FILE:    return "Files";
    case US_K_SETTING: return "Settings";
    case US_K_COMMAND: return "Terminal";
    case US_K_HISTORY: return "Browser history";
    case US_K_ACTION:  return "Actions";
    case US_K_WEB:     return "Web";
    case US_K_CALC:    return "Answer";
    case US_K_EVENT:   return "Calendar";
    default:           return "Results";
    }
}

u32 sc_group(us_result_t *res, u32 n, sc_group_t *g, u32 maxg) {
    if (!res || !n || !g || !maxg) return 0;
    if (n > US_MAX_RESULTS) n = US_MAX_RESULTS;
    us_result_t tmp[US_MAX_RESULTS];
    u32 ng = 0, o = 0;
    tmp[o++] = res[0];
    g[ng].first = 0; g[ng].count = 1; g[ng].kind = res[0].kind;
    g[ng].label = res[0].kind == US_K_CALC ? "Answer" : "Top hit";
    ng++;
    bool done[US_MAX_RESULTS];
    for (u32 i = 0; i < n; i++) done[i] = i == 0;
    for (u32 i = 1; i < n; i++) {
        if (done[i]) continue;
        u8 k = res[i].kind;
        u32 first = o;
        for (u32 j = i; j < n; j++)
            if (!done[j] && res[j].kind == k) { tmp[o++] = res[j]; done[j] = true; }
        if (ng < maxg) {
            g[ng].first = (u8)first; g[ng].count = (u8)(o - first); g[ng].kind = k; g[ng].label = sc_kind_label(k);
            ng++;
        } else {
            g[ng - 1].count = (u8)(g[ng - 1].count + (o - first));   /* out of headers: fold into the last */
        }
    }
    for (u32 i = 0; i < n; i++) res[i] = tmp[i];
    return ng;
}
