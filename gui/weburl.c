/* CareOS gui/weburl.c -- see weburl.h. Pure: no kernel calls. */
#include "weburl.h"

static bool alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static bool blank(char c) { return c == ' ' || (c >= 9 && c <= 13); }
typedef struct { char *o; u32 n, cap; bool full; } to_t;
static void put(to_t *t, char c) { if (t->n + 1 < t->cap) t->o[t->n++] = c; else t->full = true; }
static void puts_(to_t *t, const char *s) { while (*s) put(t, *s++); }
static void hex(to_t *t, char c) { put(t, '%'); put(t, "0123456789ABCDEF"[(u8)c >> 4]); put(t, "0123456789ABCDEF"[(u8)c & 15]); }
static bool done(to_t *t) { if (!t->cap) return false; t->o[t->n] = 0; return !t->full; }
static bool plain(char c) { return alnum(c) || c == '-' || c == '.' || c == '_' || c == '~'; }

/* s[0..n) begins with w, in any case. */
static bool starts(const char *s, u32 n, const char *w) {
    u32 i = 0;
    for (; w[i]; i++) if (i >= n || (s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]) != w[i]) return false;
    return true;
}
/* host[:port], then nothing or "/...", "?..." or "#...". *scheme: what it needs in front: this machine
 * has no https, and before a port "careos.org" could pass for a scheme itself. */
static bool is_host(const char *s, u32 n, const char **scheme) {
    u32 h = 0, dots = 0;
    for (; h < n && (alnum(s[h]) || s[h] == '-' || s[h] == '.' || (u8)s[h] >= 0x80); h++) {
        if (s[h] != '.') continue;
        if (!h || s[h - 1] == '.') return false;
        dots++;
    }
    if (!h || s[0] == '-' || s[h - 1] == '.') return false;
    bool local = h == 9 && starts(s, n, "localhost");
    u32 e = h;
    if (e < n && s[e] == ':') { u32 p = ++e; while (e < n && s[e] >= '0' && s[e] <= '9') e++; if (e == p) return false; *scheme = e == p + 3 && starts(s + p, 3, "443") ? "https://" : "http://"; }
    else if (local) *scheme = "http://";
    if (e < n && s[e] != '/' && s[e] != '?' && s[e] != '#') return false;
    return dots || (local && n > h);
}
bool weburl_from_text(const char *in, char *out, u32 cap) {
    to_t t = { out, 0, cap, false };
    while (blank(*in)) in++;
    u32 n = 0; while (in[n]) n++;
    while (n && blank(in[n - 1])) n--;
    if (!n) return false;
    bool spaces = false; const char *front = "";
    for (u32 i = 0; i < n; i++) spaces |= blank(in[i]);
    u32 scheme = starts(in, n, "https://") ? 8 : starts(in, n, "http://") ? 7 : 0;
    if (scheme == n) return false;
    if (scheme || (!spaces && is_host(in, n, &front))) {
        puts_(&t, scheme ? "" : front);
        for (u32 i = 0; i < n; i++) if ((u8)in[i] <= 32 || in[i] == 127 || in[i] == '"') hex(&t, in[i]); else put(&t, in[i]);
        return done(&t);
    }
    puts_(&t, "https://duckduckgo.com/?q=");
    for (u32 i = 0; i < n; i++) if (plain(in[i])) put(&t, in[i]); else hex(&t, in[i]);
    return done(&t);
}
bool weburl_from_path(const char *path, char *out, u32 cap) {
    to_t t = { out, 0, cap, false };
    if (path[0] != '/') return false;
    puts_(&t, "file:///careos");
    for (; *path; path++) if (plain(*path) || *path == '/') put(&t, *path); else hex(&t, *path);
    return done(&t);
}
