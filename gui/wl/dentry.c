/* CareOS gui/wl/dentry.c -- see dentry.h. */
#include "dentry.h"

static bool same(const char *a, u32 n, const char *key) { u32 i = 0; while (i < n && key[i] && a[i] == key[i]) i++; return i == n && !key[i]; }
static bool copy(char *to, u32 cap, const char *s, u32 n) {
    bool all = n < cap;
    if (!all) { n = cap - 1; while (n && ((u8)s[n] & 0xC0) == 0x80) n--; }      /* not in the middle of a letter */
    for (u32 i = 0; i < n; i++) to[i] = s[i];
    to[n] = 0;
    return all;
}
/* Among the actions, "new-window" (or "new-empty-window", "NewWindow"): it opens another window when it is asked to. */
static bool opens_more(const char *s, u32 n) {
    for (u32 i = 0; i < n; i++) {
        u32 a = i, nw = 0; static const char W[] = "window";
        while (i < n && s[i] != ';') i++;
        if (i - a < 9 || (s[a] | 32) != 'n' || (s[a + 1] | 32) != 'e' || (s[a + 2] | 32) != 'w') continue;
        for (u32 k = i - 6; k < i; k++) nw += (s[k] | 32) == W[k - (i - 6)];
        if (nw == 6) return true;
    }
    return false;
}
/* Browsers, editors, file managers and terminals open one each time they are started. */
static bool kind_of_many(const char *s, u32 n) {
    static const char *const K[] = { "WebBrowser", "TextEditor", "FileManager", "TerminalEmulator" };
    for (u32 i = 0, a; i < n; i++) {
        a = i; while (i < n && s[i] != ';') i++;
        for (u32 k = 0; k < 4; k++) if (same(s + a, i - a, K[k])) return true;
    }
    return false;
}
bool dentry_parse(const char *id, const char *t, u32 len, dentry_t *d) {
    bool in = false, app = false, gone = false, one = false;
    u32 n = 0; while (id[n]) n++;
    d->name[0] = d->comment[0] = d->icon[0] = d->exec[0] = d->wmclass[0] = 0; d->shown = true; d->multi = false;
    if (!copy(d->id, sizeof d->id, id, n)) return false;
    for (u32 i = 0; i < len; ) {
        u32 a = i; while (i < len && t[i] != '\n') i++;
        u32 e = i++;
        while (e > a && (t[e - 1] == '\r' || t[e - 1] == ' ' || t[e - 1] == '\t')) e--;
        if (a == e || t[a] == '#') continue;
        if (t[a] == '[') { if (in) break; in = same(t + a, e - a, "[Desktop Entry]"); continue; }
        u32 q = a; while (q < e && t[q] != '=') q++;
        if (!in || q == e) continue;
        u32 k = q; while (k > a && t[k - 1] == ' ') k--;
        u32 v = q + 1; while (v < e && t[v] == ' ') v++;
        const char *key = t + a, *val = t + v; u32 kn = k - a, vn = e - v;
        bool yes = same(val, vn, "true");
        if (same(key, kn, "Name")) copy(d->name, sizeof d->name, val, vn);
        else if (same(key, kn, "Comment")) copy(d->comment, sizeof d->comment, val, vn);
        else if (same(key, kn, "Icon")) { if (!copy(d->icon, sizeof d->icon, val, vn)) d->icon[0] = 0; }
        else if (same(key, kn, "Exec")) { if (!copy(d->exec, sizeof d->exec, val, vn)) return false; }
        else if (same(key, kn, "StartupWMClass")) copy(d->wmclass, sizeof d->wmclass, val, vn);
        else if (same(key, kn, "Type")) app = same(val, vn, "Application");
        else if (same(key, kn, "Hidden")) gone = yes;
        else if (same(key, kn, "Actions")) { if (opens_more(val, vn)) d->multi = true; }
        else if (same(key, kn, "Categories")) { if (kind_of_many(val, vn)) d->multi = true; }
        else if ((same(key, kn, "SingleMainWindow") || same(key, kn, "X-GNOME-SingleWindow")) && yes) one = true;
        else if ((same(key, kn, "NoDisplay") || same(key, kn, "Terminal")) && yes) d->shown = false;
        else if (same(key, kn, "OnlyShowIn")) d->shown = false;                /* made for one other desktop */
    }
    if (one) d->multi = false;
    return app && !gone && d->name[0] && d->exec[0];
}
bool dentry_exec(const char *s, const char *name, char *out, u32 cap) {
    u32 n = 0; bool quoted = false;
#define PUT(c) do { if (n + 1 >= cap) { out[0] = 0; return false; } out[n++] = (c); } while (0)
    for (; *s; s++) {
        if (*s == '"') quoted = !quoted;
        if (quoted && *s == '\\' && s[1]) { PUT(*s); s++; PUT(*s); continue; }
        if (*s == ' ' && !quoted) { if (n && out[n - 1] != ' ') PUT(' '); continue; }
        if (*s != '%') { PUT(*s); continue; }
        if (!*++s) break;
        if (*s == '%') PUT('%');
        else if (*s == 'c' && name[0]) {
            if (!quoted) PUT('"');
            for (const char *c = name; *c; c++) if (*c != '"' && *c != '\\') PUT(*c);
            if (!quoted) PUT('"');
        }
    }
#undef PUT
    while (n && out[n - 1] == ' ') n--;
    if (cap) out[n] = 0;
    return true;
}
static bool alike(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
        if (!x) return true;
    }
}
bool dentry_is(const dentry_t *d, const char *app) { return app[0] && (alike(d->id, app) || alike(d->wmclass, app)); }
