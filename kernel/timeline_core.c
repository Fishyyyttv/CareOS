/* kernel/timeline_core.c -- Activity Timeline model (pure). See timeline_core.h. */
#include "timeline_core.h"

static void zero(void *p, u32 n) { for (u32 i = 0; i < n; i++) ((char *)p)[i] = 0; }

static int memcmp_(const char *a, const char *b, u32 n) {
    for (u32 i = 0; i < n; i++) if (a[i] != b[i]) return 1;
    return 0;
}

static void scopy(char *dst, u32 cap, const char *s) {
    u32 i = 0;
    if (!s) s = "";
    for (; s[i] && i + 1 < cap; i++) {
        char c = s[i];
        dst[i] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    dst[i] = '\0';
}

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (lc(*a) != lc(*b)) return false;
    return *a == *b;
}

static bool contains_ci(const char *hay, const char *needle, u32 nlen) {
    if (!nlen) return true;
    for (; *hay; hay++) {
        u32 i = 0;
        while (i < nlen && hay[i] && lc(hay[i]) == lc(needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

void tl_init(tl_t *t) {
    zero(t, sizeof *t);
    t->cfg.recording = false;
    t->cfg.paused = false;
    t->cfg.log_paths = false;
    t->cfg.retention_days = 7;
    t->cfg.kind_mask = TL_MASK_ALL;
}

u32 tl_epoch(u32 y, u32 m, u32 d, u32 hh, u32 mm, u32 ss) {
    static const u16 cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    if (y < 2000) y = 2000;
    if (m < 1 || m > 12) m = 1;
    if (d < 1) d = 1;
    u32 days = (y - 2000) * 365u + (y - 2000 + 3) / 4;      /* leap days before y (2000 is leap) */
    days += cum[m - 1] + (d - 1);
    if (m > 2 && (y % 4 == 0)) days++;                      /* 2000..2099: every 4th year */
    return days * 86400u + hh * 3600u + mm * 60u + ss;
}

bool tl_active(const tl_t *t, u32 kind) {
    return t->cfg.recording && !t->cfg.paused && kind < TL_KIND_COUNT && (t->cfg.kind_mask & (1u << kind));
}

static bool path_under(const char *path, const char *dir) {
    u32 n = slen(dir);
    while (n > 1 && dir[n - 1] == '/') n--;
    for (u32 i = 0; i < n; i++) if (path[i] != dir[i]) return false;
    return path[n] == '\0' || path[n] == '/' || n == 1;
}

bool tl_excluded(const tl_t *t, const char *app, const char *path) {
    for (u32 i = 0; i < t->cfg.nexcl; i++) {
        const char *e = t->cfg.excl[i];
        if (e[0] == '/') { if (path && path[0] == '/' && path_under(path, e)) return true; }
        else if (app && app[0] && ieq(app, e)) return true;
    }
    return false;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

bool tl_record(tl_t *t, u32 now, u32 kind, const char *app, const char *text) {
    if (!t || !tl_active(t, kind)) return false;
    if (!app) app = "";
    if (!text) text = "";
    if (tl_excluded(t, app, kind == TL_FILE ? text : 0)) return false;
    const char *shown = (kind == TL_FILE && !t->cfg.log_paths) ? base_name(text) : text;
    tl_event_t e;
    zero(&e, sizeof e);
    e.ts = now; e.kind = (u8)kind;
    scopy(e.app, sizeof e.app, app);
    scopy(e.text, sizeof e.text, shown);
    if (t->count) {                                          /* collapse repeats */
        const tl_event_t *l = &t->ev[t->count - 1];
        if (l->kind == e.kind && ieq(l->app, e.app) && ieq(l->text, e.text) && now >= l->ts && now - l->ts < 60u) return false;
    }
    if (t->count == TL_MAX) {
        for (u32 i = 1; i < TL_MAX; i++) t->ev[i - 1] = t->ev[i];
        t->count--;
    }
    t->ev[t->count++] = e;
    return true;
}

u32 tl_prune(tl_t *t, u32 now) {
    u32 keep_s = t->cfg.retention_days * 86400u, w = 0;
    for (u32 i = 0; i < t->count; i++) {
        if (now >= t->ev[i].ts && now - t->ev[i].ts > keep_s) continue;
        if (w != i) t->ev[w] = t->ev[i];
        w++;
    }
    u32 removed = t->count - w;
    t->count = w;
    return removed;
}

void tl_clear(tl_t *t) { zero(t->ev, sizeof t->ev); t->count = 0; }

u32 tl_search(const tl_t *t, const char *query, u32 kind_mask, u32 *out, u32 max) {
    u32 n = 0;
    for (u32 i = t->count; i-- > 0 && n < max;) {
        const tl_event_t *e = &t->ev[i];
        if (!(kind_mask & (1u << e->kind))) continue;
        bool ok = true;
        const char *q = query ? query : "";
        while (*q && ok) {
            while (*q == ' ') q++;
            const char *w = q;
            while (*q && *q != ' ') q++;
            u32 wl = (u32)(q - w);
            if (wl && !contains_ci(e->app, w, wl) && !contains_ci(e->text, w, wl)) ok = false;
        }
        if (ok) out[n++] = i;
    }
    return n;
}

bool tl_add_exclusion(tl_t *t, const char *pattern) {
    if (!pattern || !pattern[0] || t->cfg.nexcl >= TL_EXCL_MAX) return false;
    char tmp[TL_EXCL_LEN];
    scopy(tmp, sizeof tmp, pattern);
    if (!tmp[0]) return false;
    for (u32 i = 0; i < t->cfg.nexcl; i++) if (ieq(t->cfg.excl[i], tmp)) return false;
    for (u32 i = 0; i < sizeof tmp; i++) t->cfg.excl[t->cfg.nexcl][i] = tmp[i];
    t->cfg.nexcl++;
    return true;
}

bool tl_remove_exclusion(tl_t *t, u32 idx) {
    if (idx >= t->cfg.nexcl) return false;
    for (u32 i = idx + 1; i < t->cfg.nexcl; i++)
        for (u32 k = 0; k < TL_EXCL_LEN; k++) t->cfg.excl[i - 1][k] = t->cfg.excl[i][k];
    t->cfg.nexcl--;
    zero(t->cfg.excl[t->cfg.nexcl], TL_EXCL_LEN);
    return true;
}

void tl_cycle_retention(tl_t *t) {
    u32 d = t->cfg.retention_days;
    t->cfg.retention_days = d < 7 ? 7 : d < 30 ? 30 : d < 90 ? 90 : 1;
}

static u32 put_u32(char *o, u32 v) {
    char r[11]; u32 n = 0, k = 0;
    do { r[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) o[k++] = r[--n];
    o[k] = '\0';
    return k;
}

void tl_format_age(u32 now, u32 ts, char *out, u32 cap) {
    char b[24]; u32 k;
    u32 d = now >= ts ? now - ts : 0;
    if (d < 60u) { scopy(out, cap, "just now"); return; }
    u32 v; const char *unit;
    if (d < 3600u) { v = d / 60u; unit = " min ago"; }
    else if (d < 86400u) { v = d / 3600u; unit = " h ago"; }
    else { v = d / 86400u; unit = " d ago"; }
    k = put_u32(b, v);
    for (u32 i = 0; unit[i]; i++) b[k++] = unit[i];
    b[k] = '\0';
    scopy(out, cap, b);
}

/* -- Persistence ------------------------------------------------------------------ */
static u32 app_str(char *buf, u32 cap, u32 pos, const char *s) {
    while (*s && pos + 1 < cap) buf[pos++] = *s++;
    return pos;
}
static u32 app_num(char *buf, u32 cap, u32 pos, u32 v) {
    char n[12]; put_u32(n, v);
    return app_str(buf, cap, pos, n);
}

u32 tl_serialize(const tl_t *t, char *buf, u32 cap) {
    if (!cap) return 0;
    u32 p = 0;
    p = app_str(buf, cap, p, "TIMELINE 1\n");
    p = app_str(buf, cap, p, t->cfg.recording ? "recording=1\n" : "recording=0\n");
    p = app_str(buf, cap, p, t->cfg.paused ? "paused=1\n" : "paused=0\n");
    p = app_str(buf, cap, p, t->cfg.log_paths ? "paths=1\n" : "paths=0\n");
    p = app_str(buf, cap, p, "retention="); p = app_num(buf, cap, p, t->cfg.retention_days); p = app_str(buf, cap, p, "\n");
    p = app_str(buf, cap, p, "kinds=");     p = app_num(buf, cap, p, t->cfg.kind_mask);       p = app_str(buf, cap, p, "\n");
    for (u32 i = 0; i < t->cfg.nexcl; i++) {
        p = app_str(buf, cap, p, "exclude="); p = app_str(buf, cap, p, t->cfg.excl[i]); p = app_str(buf, cap, p, "\n");
    }
    for (u32 i = 0; i < t->count; i++) {
        const tl_event_t *e = &t->ev[i];
        p = app_str(buf, cap, p, "E\t"); p = app_num(buf, cap, p, e->ts);
        p = app_str(buf, cap, p, "\t");  p = app_num(buf, cap, p, e->kind);
        p = app_str(buf, cap, p, "\t");  p = app_str(buf, cap, p, e->app);
        p = app_str(buf, cap, p, "\t");  p = app_str(buf, cap, p, e->text);
        p = app_str(buf, cap, p, "\n");
    }
    buf[p] = '\0';
    return p;
}

static u32 parse_u32(const char **s, const char *end) {
    u32 v = 0;
    while (*s < end && **s >= '0' && **s <= '9') { v = v * 10u + (u32)(**s - '0'); (*s)++; }
    return v;
}

#define KEY(k) (kl == sizeof(k) - 1 && !memcmp_(ls, k, kl))

bool tl_parse(tl_t *t, const char *text, u32 len) {
    tl_init(t);
    static const char hdr[] = "TIMELINE ";
    if (len < 9) return false;
    for (u32 i = 0; i < 9; i++) if (text[i] != hdr[i]) return false;
    const char *p = text, *end = text + len;
    while (p < end && *p != '\n') p++;
    while (p < end) {
        p++;
        const char *ls = p;
        while (p < end && *p != '\n') p++;
        const char *le = p;
        if (le == ls) continue;
        if (ls[0] == 'E' && ls + 1 < le && ls[1] == '\t') {
            const char *q = ls + 2;
            u32 ts = parse_u32(&q, le);
            if (q >= le || *q != '\t') continue;
            q++;
            u32 kind = parse_u32(&q, le);
            if (q >= le || *q != '\t' || kind >= TL_KIND_COUNT || t->count >= TL_MAX) continue;
            q++;
            tl_event_t *e = &t->ev[t->count];
            zero(e, sizeof *e);
            e->ts = ts; e->kind = (u8)kind;
            u32 i = 0;
            while (q < le && *q != '\t' && i + 1 < TL_APP_LEN) e->app[i++] = *q++;
            while (q < le && *q != '\t') q++;
            if (q < le) q++;
            i = 0;
            while (q < le && i + 1 < TL_TEXT_LEN) e->text[i++] = *q++;
            t->count++;
            continue;
        }
        const char *eq = ls;
        while (eq < le && *eq != '=') eq++;
        if (eq == le) continue;
        u32 kl = (u32)(eq - ls);
        const char *v = eq + 1;
        if (KEY("recording")) t->cfg.recording = (v < le && *v == '1');
        else if (KEY("paused")) t->cfg.paused = (v < le && *v == '1');
        else if (KEY("paths")) t->cfg.log_paths = (v < le && *v == '1');
        else if (KEY("retention")) { u32 d = parse_u32(&v, le); if (d == 1 || d == 7 || d == 30 || d == 90) t->cfg.retention_days = d; }
        else if (KEY("kinds")) t->cfg.kind_mask = parse_u32(&v, le) & TL_MASK_ALL;
        else if (KEY("exclude")) {
            char tmp[TL_EXCL_LEN]; u32 i = 0;
            while (v < le && i + 1 < sizeof tmp) tmp[i++] = *v++;
            tmp[i] = '\0';
            tl_add_exclusion(t, tmp);
        }
    }
    return true;
}
