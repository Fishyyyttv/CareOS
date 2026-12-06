/* apps/fpath.c -- path and text helpers for Files (see fpath.h). Pure. */
#include "fpath.h"

static u32 fp_len(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static void fp_cpy(char *d, const char *s, u32 max) {
    u32 i = 0;
    if (!max) return;
    for (; s && s[i] && i + 1 < max; i++) d[i] = s[i];
    d[i] = '\0';
}
static bool fp_prefix_dir(const char *path, const char *dir) {
    u32 n = fp_len(dir);
    if (!n) return false;
    for (u32 i = 0; i < n; i++) if (path[i] != dir[i]) return false;
    return path[n] == '\0' || path[n] == '/';
}
static char fp_low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

u32 fp_crumbs(const char *path, const char *home, fp_crumb_t *out, u32 max) {
    if (!max) return 0;
    fp_crumb_t all[48];
    u32 n = 0;
    const char *rest = path;
    if (home && home[0] && fp_prefix_dir(path, home)) {
        fp_cpy(all[0].label, "Home", sizeof all[0].label);
        fp_cpy(all[0].path, home, FP_MAX);
        rest = path + fp_len(home);
    } else {
        fp_cpy(all[0].label, "CareOS disk", sizeof all[0].label);
        fp_cpy(all[0].path, "/", FP_MAX);
    }
    n = 1;
    while (*rest && n < 48) {
        while (*rest == '/') rest++;
        if (!*rest) break;
        const char *e = rest;
        while (*e && *e != '/') e++;
        u32 plen = (u32)(e - path), llen = (u32)(e - rest);
        if (plen >= FP_MAX) break;
        for (u32 i = 0; i < plen; i++) all[n].path[i] = path[i];
        all[n].path[plen] = '\0';
        if (llen > 63) llen = 63;
        for (u32 i = 0; i < llen; i++) all[n].label[i] = rest[i];
        all[n].label[llen] = '\0';
        n++;
        rest = e;
    }
    if (n <= max) { for (u32 i = 0; i < n; i++) out[i] = all[i]; return n; }
    out[0] = all[0];
    for (u32 i = 1; i < max; i++) out[i] = all[n - (max - i)];
    return max;
}

bool fp_resolve(const char *cur, const char *home, const char *typed, char *out, u32 max) {
    char buf[FP_MAX * 2];
    u32 b = 0;
    const char *t = typed;
    while (*t == ' ') t++;
    if (t[0] == '~' && (t[1] == '\0' || t[1] == '/')) {
        fp_cpy(buf, home, sizeof buf); b = fp_len(buf);
        t++;
    } else if (t[0] != '/') {
        fp_cpy(buf, cur, sizeof buf); b = fp_len(buf);
        if (b + 1 < sizeof buf) buf[b++] = '/';
    }
    for (; *t && b + 1 < sizeof buf; t++) buf[b++] = *t;
    buf[b] = '\0';
    while (b && buf[b - 1] == ' ') buf[--b] = '\0';            /* trailing spaces */
    /* Fold the parts onto out. */
    u32 o = 0;
    if (max < 2) return false;
    out[o++] = '/';
    out[o] = '\0';
    const char *p = buf;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '/') e++;
        u32 n = (u32)(e - p);
        if (n == 1 && p[0] == '.') { /* stay */ }
        else if (n == 2 && p[0] == '.' && p[1] == '.') {
            if (o > 1) { while (o > 1 && out[o - 1] != '/') o--; if (o > 1) o--; }
            out[o] = '\0';
        } else {
            if (o > 1) { if (o + 1 >= max) return false; out[o++] = '/'; }
            if (o + n >= max) return false;
            for (u32 i = 0; i < n; i++) out[o++] = p[i];
            out[o] = '\0';
        }
        p = e;
    }
    return true;
}

void fp_size(u64 bytes, char *out) {
    char t[24]; u32 n = 0;
    const char *unit; u64 whole, tenth = 0; bool frac = false;
    if (bytes < 1024u) {
        whole = bytes; unit = bytes == 1 ? " byte" : " bytes";
    } else {
        u64 div = 1024u; unit = " KB";
        if (bytes >= 1024ull * 1024u * 1024u) { div = 1024ull * 1024u * 1024u; unit = " GB"; }
        else if (bytes >= 1024ull * 1024u) { div = 1024ull * 1024u; unit = " MB"; }
        whole = bytes / div;
        if (whole < 10) { tenth = (bytes % div) * 10u / div; frac = true; }
    }
    do { t[n++] = (char)('0' + whole % 10u); whole /= 10u; } while (whole && n < 20);
    u32 o = 0;
    while (n) out[o++] = t[--n];
    if (frac && tenth) { out[o++] = '.'; out[o++] = (char)('0' + tenth); }
    for (const char *u = unit; *u; u++) out[o++] = *u;
    out[o] = '\0';
}

i32 fp_find_ci(const char *buf, u32 len, const char *needle) {
    u32 nl = fp_len(needle);
    if (!nl) return 0;
    if (nl > len) return -1;
    char f0 = fp_low(needle[0]);
    for (u32 i = 0; i + nl <= len; i++) {
        if (fp_low(buf[i]) != f0) continue;
        u32 k = 1;
        while (k < nl && fp_low(buf[i + k]) == fp_low(needle[k])) k++;
        if (k == nl) return (i32)i;
    }
    return -1;
}

bool fp_name_has(const char *name, const char *needle) { return fp_find_ci(name, fp_len(name), needle) >= 0; }

void fp_date(u32 t, char *out) {
    if (!t) { out[0] = '\0'; return; }
    u32 days = t / 86400u, rem = t % 86400u;
    u32 hh = rem / 3600u, mm = (rem / 60u) % 60u;
    /* civil-from-days (Howard Hinnant), days since 1970-01-01 */
    i64 z = (i64)days + 719468;
    i64 era = z / 146097;
    u32 doe = (u32)(z - era * 146097);
    u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 y = (i64)yoe + era * 400;
    u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u32 mp = (5 * doy + 2) / 153;
    u32 d = doy - (153 * mp + 2) / 5 + 1;
    u32 m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    u32 yy = (u32)y;
    out[0] = (char)('0' + yy / 1000 % 10); out[1] = (char)('0' + yy / 100 % 10);
    out[2] = (char)('0' + yy / 10 % 10);   out[3] = (char)('0' + yy % 10);
    out[4] = '-'; out[5] = (char)('0' + m / 10); out[6] = (char)('0' + m % 10);
    out[7] = '-'; out[8] = (char)('0' + d / 10); out[9] = (char)('0' + d % 10);
    out[10] = ' '; out[11] = (char)('0' + hh / 10); out[12] = (char)('0' + hh % 10);
    out[13] = ':'; out[14] = (char)('0' + mm / 10); out[15] = (char)('0' + mm % 10);
    out[16] = '\0';
}

void fp_perms(u32 mode, char *out) {
    static const char L[3] = { 'r', 'w', 'x' };
    for (u32 i = 0; i < 9; i++) out[i] = (mode & (0400u >> i)) ? L[i % 3] : '-';
    out[9] = '\0';
}

void fp_snippet(const char *buf, u32 len, i32 at, char *out, u32 max) {
    if (!max) return;
    out[0] = '\0';
    if (at < 0 || (u32)at > len) return;
    u32 s = (u32)at, e = (u32)at;
    while (s > 0 && buf[s - 1] != '\n' && (u32)at - s < 40) s--;
    while (e < len && buf[e] != '\n' && buf[e] != '\r') e++;
    while (s < e && (buf[s] == ' ' || buf[s] == '\t')) s++;
    u32 o = 0;
    for (u32 i = s; i < e && o + 1 < max; i++) {
        char c = buf[i];
        out[o++] = (c == '\t' || (u8)c < 32) ? ' ' : c;
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

u32 fp_unix(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s) {
    if (y < 1970 || mo < 1 || mo > 12 || d < 1) return 0;
    /* days-from-civil (Howard Hinnant) */
    i64 yy = (i64)y - (mo <= 2);
    i64 era = yy / 400;
    u32 yoe = (u32)(yy - era * 400);
    u32 doy = (153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + (i64)doe - 719468;
    return (u32)(days * 86400 + (i64)h * 3600 + (i64)mi * 60 + (i64)s);
}
