/* kernel/store_list.c -- see store_list.h. */
#include "store_list.h"

static bool is_space(char c) { return c == ' ' || c == '\t'; }

bool store_list_next(const char *t, u32 n, u32 *pos, char *name, u32 nmax, char *path, u32 pmax) {
    while (*pos < n) {
        u32 s = *pos, e = s;
        while (e < n && t[e] != '\n') e++;
        *pos = e < n ? e + 1 : e;
        u32 sp = s;
        while (sp < e && !is_space(t[sp])) sp++;
        if (sp == s || sp >= e) continue;                     /* no name, or no path */
        u32 ps = sp;
        while (ps < e && is_space(t[ps])) ps++;
        u32 pe = e;
        while (pe > ps && (t[pe - 1] == '\r' || is_space(t[pe - 1]))) pe--;
        if (pe == ps || sp - s >= nmax || pe - ps >= pmax) continue;
        for (u32 i = 0; i < sp - s; i++) name[i] = t[s + i];
        name[sp - s] = 0;
        for (u32 i = 0; i < pe - ps; i++) path[i] = t[ps + i];
        path[pe - ps] = 0;
        return true;
    }
    return false;
}

static bool same(const char *a, const char *b) { u32 i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }
static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

bool store_list_find(const char *t, u32 n, const char *name, char *path, u32 pmax) {
    char nm[STORE_NAME_MAX], pa[STORE_PATH_MAX]; u32 pos = 0;
    while (store_list_next(t, n, &pos, nm, sizeof nm, pa, sizeof pa))
        if (same(nm, name)) {
            u32 l = slen(pa); if (l >= pmax) return false;
            for (u32 i = 0; i <= l; i++) path[i] = pa[i];
            return true;
        }
    return false;
}

static bool storable(const char *s) {
    if (!s[0]) return false;
    for (u32 i = 0; s[i]; i++) if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') return false;
    return true;
}

u32 store_list_drop(char *buf, u32 len, const char *name) {
    u32 out = 0, pos = 0;
    while (pos < len) {
        u32 s = pos, e = s;
        while (e < len && buf[e] != '\n') e++;
        pos = e < len ? e + 1 : e;
        u32 sp = s;
        while (sp < e && !is_space(buf[sp])) sp++;
        bool drop = sp - s == slen(name);
        for (u32 i = 0; drop && i < sp - s; i++) if (buf[s + i] != name[i]) drop = false;
        if (drop) continue;
        for (u32 i = s; i < pos; i++) buf[out++] = buf[i];
        if (e == len && out && buf[out - 1] != '\n') buf[out++] = '\n';   /* keep one line per line */
    }
    return out;
}

u32 store_list_set(char *buf, u32 len, u32 cap, const char *name, const char *path) {
    if (!storable(name) || !storable(path) || slen(name) >= STORE_NAME_MAX || slen(path) >= STORE_PATH_MAX) return len;
    u32 need = slen(name) + 1 + slen(path) + 1;
    u32 base = store_list_drop(buf, len, name);
    if (base + need > cap) return len;                         /* only reached before any change is committed */
    for (u32 i = 0; name[i]; i++) buf[base++] = name[i];
    buf[base++] = ' ';
    for (u32 i = 0; path[i]; i++) buf[base++] = path[i];
    buf[base++] = '\n';
    return base;
}

static bool line_is(const char *b, u32 n, u32 s, const char *lit) {
    u32 l = slen(lit);
    if (s + l > n) return false;
    for (u32 i = 0; i < l; i++) if (b[s + i] != lit[i]) return false;
    return s + l == n || b[s + l] == '\n' || b[s + l] == '\r';
}

bool store_bundle_next(const char *b, u32 n, u32 *pos, u32 *start, u32 *len, char *name, u32 name_max) {
    u32 p = *pos;
    while (p < n) {                                            /* find the next "CARE 1.0" line */
        u32 e = p; while (e < n && b[e] != '\n') e++;
        if (line_is(b, n, p, "CARE 1.0")) {
            u32 q = p; bool ended = false; name[0] = 0;
            while (q < n) {
                u32 le = q; while (le < n && b[le] != '\n') le++;
                if (!name[0] && le - q > 5 && b[q] == 'n' && b[q + 1] == 'a' && b[q + 2] == 'm' && b[q + 3] == 'e' && b[q + 4] == '=') {
                    u32 k = 0, i = q + 5;
                    while (i < le && b[i] != '\r' && k + 1 < name_max) name[k++] = b[i++];
                    name[k] = 0;
                }
                u32 next = le < n ? le + 1 : le;
                if (line_is(b, n, q, "---END---")) { q = next; ended = true; break; }
                q = next;
            }
            *pos = q;
            if (ended && name[0]) { *start = p; *len = q - p; return true; }
            p = q; continue;                                   /* truncated or nameless: skip it */
        }
        p = e < n ? e + 1 : e;
    }
    *pos = n;
    return false;
}
