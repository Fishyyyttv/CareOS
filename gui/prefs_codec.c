/* gui/prefs_codec.c -- see prefs_codec.h. Pure: no kernel calls. */
#include "prefs_codec.h"

#define UP_MAGIC "careos-prefs 1\n"

u32 uprefs_hash(const char *p, u32 len) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < len; i++) { h ^= (u8)p[i]; h *= 16777619u; }
    return h;
}

void uprefs_defaults(uprefs_t *p) {
    p->accent = 0;
    p->theme_mode = 0;
    p->contrast = 0;
    p->text_pct = 100;
    p->big_pointer = 0;
    p->reduce_transparency = 0;
}

void uprefs_clamp(uprefs_t *p, u32 accent_count) {
    if (accent_count && p->accent >= accent_count) p->accent = 0;
    if (p->theme_mode > 2) p->theme_mode = 0;
    p->contrast = p->contrast ? 1u : 0u;
    p->text_pct = p->text_pct >= 130 ? 130u : p->text_pct >= 115 ? 115u : 100u;
    p->big_pointer = p->big_pointer ? 1u : 0u;
    p->reduce_transparency = p->reduce_transparency ? 1u : 0u;
}

/* Tiny formatting so the codec needs no printf. */
static u32 put_s(char *o, u32 n, u32 cap, const char *s) {
    while (*s) { if (n + 1 >= cap) return cap; o[n++] = *s++; }
    return n;
}
static u32 put_u(char *o, u32 n, u32 cap, u32 v) {
    char t[12]; u32 k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) { if (n + 1 >= cap) return cap; o[n++] = t[--k]; }
    return n;
}
static u32 put_kv(char *o, u32 n, u32 cap, const char *k, u32 v) {
    n = put_s(o, n, cap, k); if (n >= cap) return cap;
    n = put_s(o, n, cap, "="); if (n >= cap) return cap;
    n = put_u(o, n, cap, v); if (n >= cap) return cap;
    return put_s(o, n, cap, "\n");
}

u32 uprefs_serialize(const uprefs_t *p, char *out, u32 cap) {
    u32 n = 0;
    n = put_s(out, n, cap, UP_MAGIC);
    n = n < cap ? put_kv(out, n, cap, "accent", p->accent) : cap;
    n = n < cap ? put_kv(out, n, cap, "theme", p->theme_mode) : cap;
    n = n < cap ? put_kv(out, n, cap, "contrast", p->contrast) : cap;
    n = n < cap ? put_kv(out, n, cap, "text", p->text_pct) : cap;
    n = n < cap ? put_kv(out, n, cap, "pointer", p->big_pointer) : cap;
    n = n < cap ? put_kv(out, n, cap, "transparency", p->reduce_transparency) : cap;
    if (n >= cap || n + 14 >= cap) return 0;
    u32 h = uprefs_hash(out, n);
    n = put_s(out, n, cap, "sum=");
    for (int i = 7; i >= 0; i--) out[n++] = "0123456789abcdef"[(h >> (i * 4)) & 15];
    out[n++] = '\n';
    out[n] = '\0';
    return n;
}

static bool key_is(const char *p, const char *e, const char *k, const char **val) {
    u32 l = 0;
    while (k[l]) l++;
    if ((u32)(e - p) <= l || p[l] != '=') return false;
    for (u32 i = 0; i < l; i++) if (p[i] != k[i]) return false;
    *val = p + l + 1;
    return true;
}
static bool parse_u(const char *v, const char *e, u32 *out) {
    if (v >= e) return false;
    u32 x = 0;
    for (; v < e; v++) {
        if (*v < '0' || *v > '9') return false;
        x = x * 10 + (u32)(*v - '0');
        if (x > 100000) return false;
    }
    *out = x;
    return true;
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

uprefs_status_t uprefs_parse(const char *buf, u32 len, u32 accent_count, uprefs_t *out) {
    uprefs_defaults(out);
    if (!buf || !len) return UP_EMPTY;
    u32 ml = (u32)sizeof(UP_MAGIC) - 1;
    if (len < ml) return UP_BAD_HEADER;
    for (u32 i = 0; i < ml; i++) if (buf[i] != UP_MAGIC[i]) return UP_BAD_HEADER;

    /* Find the sum line: it must be the last line, and it covers everything before it. */
    u32 sum_at = 0; bool have_sum = false;
    for (u32 i = ml; i + 4 <= len; i++) {
        if ((i == 0 || buf[i - 1] == '\n') && buf[i] == 's' && buf[i + 1] == 'u' && buf[i + 2] == 'm' && buf[i + 3] == '=') {
            sum_at = i; have_sum = true;
        }
    }
    if (!have_sum) return UP_BAD_SUM;
    u32 h = 0, nd = 0, i = sum_at + 4;
    for (; i < len && buf[i] != '\n'; i++) {
        int v = hexval(buf[i]);
        if (v < 0 || nd >= 8) return UP_BAD_SUM;
        h = (h << 4) | (u32)v; nd++;
    }
    if (nd != 8) return UP_BAD_SUM;
    if (i < len) i++;                           /* the newline */
    if (i != len) return UP_BAD_SUM;            /* nothing may follow the sum */
    if (uprefs_hash(buf, sum_at) != h) return UP_BAD_SUM;

    uprefs_t p; uprefs_defaults(&p);
    const char *s = buf + ml, *end = buf + sum_at;
    while (s < end) {
        const char *e = s;
        while (e < end && *e != '\n') e++;
        const char *v; u32 x;
        if      (key_is(s, e, "accent", &v)       && parse_u(v, e, &x)) p.accent = x;
        else if (key_is(s, e, "theme", &v)        && parse_u(v, e, &x)) p.theme_mode = x;
        else if (key_is(s, e, "contrast", &v)     && parse_u(v, e, &x)) p.contrast = x;
        else if (key_is(s, e, "text", &v)         && parse_u(v, e, &x)) p.text_pct = x;
        else if (key_is(s, e, "pointer", &v)      && parse_u(v, e, &x)) p.big_pointer = x;
        else if (key_is(s, e, "transparency", &v) && parse_u(v, e, &x)) p.reduce_transparency = x;
        s = e < end ? e + 1 : e;
    }
    uprefs_clamp(&p, accent_count);
    *out = p;
    return UP_OK;
}

const char *uprefs_status_name(uprefs_status_t s) {
    switch (s) {
    case UP_OK: return "ok";
    case UP_EMPTY: return "missing";
    case UP_BAD_HEADER: return "not a prefs file";
    case UP_BAD_SUM: return "damaged (checksum mismatch)";
    default: return "?";
    }
}
