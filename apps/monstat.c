/* apps/monstat.c -- Monitor arithmetic (see monstat.h). Pure. */
#include "monstat.h"

u32 ms_pct(u64 part, u64 whole) {
    if (!whole) return 0;
    if (part >= whole) return 100;
    return (u32)((part * 100u + whole / 2u) / whole);
}

u32 ms_rate(u32 prev, u32 cur, u32 dt_ms) {
    u64 d = (u32)(cur - prev);
    return (u32)(d * 1000u / (dt_ms ? dt_ms : 1u));
}

static u32 put_u(char *o, u32 v) {
    char t[12]; u32 n = 0, k = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) o[k++] = t[--n];
    return k;
}
static u32 put_s(char *o, const char *s) { u32 k = 0; while (s[k]) { o[k] = s[k]; k++; } return k; }

void ms_rate_str(u32 b, char *out) {
    u32 o = 0;
    if (b < 1024u) { o += put_u(out, b); o += put_s(out + o, " B/s"); }
    else {
        u32 div = b >= 1024u * 1024u ? 1024u * 1024u : 1024u;
        u32 whole = b / div, tenth = (u32)((u64)(b % div) * 10u / div);
        o += put_u(out, whole);
        if (whole < 100) { out[o++] = '.'; out[o++] = (char)('0' + tenth); }
        o += put_s(out + o, div == 1024u ? " KB/s" : " MB/s");
    }
    out[o] = '\0';
}

void ms_uptime_str(u32 s, char *out) {
    u32 o = 0;
    if (s < 60) { o += put_u(out, s); o += put_s(out + o, " s"); }
    else if (s < 3600) { o += put_u(out, s / 60); o += put_s(out + o, " min "); o += put_u(out + o, s % 60); o += put_s(out + o, " s"); }
    else if (s < 86400) {
        u32 m = (s / 60) % 60;
        o += put_u(out, s / 3600); o += put_s(out + o, " h ");
        out[o++] = (char)('0' + m / 10); out[o++] = (char)('0' + m % 10);
        o += put_s(out + o, " min");
    } else { o += put_u(out, s / 86400); o += put_s(out + o, " d "); o += put_u(out + o, (s / 3600) % 24); o += put_s(out + o, " h"); }
    out[o] = '\0';
}

void ms_hist_push(ms_hist_t *h, u32 v) {
    h->v[h->pos] = v;
    h->pos = (h->pos + 1) % MS_HIST;
    if (h->n < MS_HIST) h->n++;
}
u32 ms_hist_at(const ms_hist_t *h, u32 i) {
    if (i >= h->n) return 0;
    return h->v[(h->pos + MS_HIST - h->n + i) % MS_HIST];
}
u32 ms_hist_last(const ms_hist_t *h) { return h->n ? h->v[(h->pos + MS_HIST - 1) % MS_HIST] : 0; }
u32 ms_hist_max(const ms_hist_t *h) {
    u32 m = 0;
    for (u32 i = 0; i < h->n; i++) { u32 v = ms_hist_at(h, i); if (v > m) m = v; }
    return m;
}

static char lowc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int name_cmp(const char *a, const char *b) {
    while (*a && lowc(*a) == lowc(*b)) { a++; b++; }
    return (int)(u8)lowc(*a) - (int)(u8)lowc(*b);
}
static int row_cmp(const ms_proc_t *a, const ms_proc_t *b, u32 key) {
    long d = 0;
    switch (key) {
    case MS_SORT_NAME:  d = name_cmp(a->name, b->name); break;
    case MS_SORT_CPU:   d = (long)a->cpu_x10 - (long)b->cpu_x10; break;
    case MS_SORT_MEM:   d = (long)a->mem_kb - (long)b->mem_kb; break;
    case MS_SORT_STATE: d = (long)a->state - (long)b->state; break;
    default: break;
    }
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}

void ms_sort(ms_proc_t *rows, u32 n, u32 key, bool desc) {
    /* insertion sort: stable, n is small (tasks + windows) */
    for (u32 i = 1; i < n; i++) {
        ms_proc_t t = rows[i];
        u32 k = i;
        while (k > 0) {
            int c = row_cmp(&rows[k - 1], &t, key);
            if (desc) c = -c;
            if (c == 0) c = rows[k - 1].id > t.id ? 1 : rows[k - 1].id < t.id ? -1 : 0;
            if (c <= 0) break;
            rows[k] = rows[k - 1];
            k--;
        }
        rows[k] = t;
    }
}

u32 ms_share_x10(u32 prev, u32 cur, u32 elapsed) {
    u32 used = cur - prev;
    if (!elapsed) return 0;
    if (used >= elapsed) return 1000;
    return (u32)(((u64)used * 1000u + elapsed / 2u) / elapsed);
}
