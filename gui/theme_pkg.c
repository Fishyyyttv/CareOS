/* gui/theme_pkg.c -- shareable theme packages (pure). See theme_pkg.h. */
#include "theme_pkg.h"
#include "theme_defaults.h"

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, u32 cap, const char *s) {
    u32 i = 0;
    for (; s && s[i] && i + 1 < cap; i++) d[i] = (s[i] == '\n' || s[i] == '\r') ? ' ' : s[i];
    d[i] = '\0';
}

void theme_pkg_default(theme_pkg_t *t, bool dark) {
    for (u32 i = 0; i < sizeof *t; i++) ((char *)t)[i] = 0;
    scopy(t->name, sizeof t->name, "My theme");
    t->dark = dark;
    t->primary = CD_CARE;
    if (dark) { t->bg = CD_NIGHT; t->surface = CD_PANEL; t->text = CD_NIGHT_INK; }
    else      { t->bg = CD_PAPER; t->surface = CD_WHITE; t->text = CD_PAPER_INK; }
    t->dock_pos = 0; t->dock_autohide = false; t->glass_pct = 100; t->widgets = THEME_WIDGET_ALL;
}

bool theme_color_parse(const char *s, u32 *out) {
    if (!s) return false;
    if (*s == '#') s++;
    u32 v = 0, n = 0;
    for (; s[n]; n++) {
        char c = s[n]; u32 d;
        if (c >= '0' && c <= '9') d = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (u32)(c - 'A' + 10);
        else if ((c == ' ' || c == '\r') && s[n + 1] == '\0') break;
        else return false;
        if (n >= 6) return false;
        v = (v << 4) | d;
    }
    if (n != 6) return false;
    *out = v;
    return true;
}

void theme_color_hex(u32 c, char out[7]) {
    static const char H[] = "0123456789abcdef";
    for (u32 i = 0; i < 6; i++) out[i] = H[(c >> (20 - 4 * i)) & 0xF];
    out[6] = '\0';
}

u32 theme_color_mix(u32 a, u32 b, u32 amt) {
    if (amt > 255) amt = 255;
    u32 inv = 255 - amt, o = 0;
    for (u32 sh = 0; sh <= 16; sh += 8) {
        u32 x = (a >> sh) & 0xFF, y = (b >> sh) & 0xFF;
        o |= ((x * inv + y * amt) / 255u) << sh;
    }
    return o;
}

u32 theme_color_luma(u32 c) {
    u32 r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return (r * 54u + g * 183u + b * 19u) >> 8;
}

/* Linearise an 8-bit channel to 0..1000 (sRGB, piecewise-quadratic approximation). */
static u32 lin(u32 v) { u32 x = v * 1000u / 255u; return x * x / 1000u; }   /* gamma 2.0 approximation, 0..1000 */

u32 theme_contrast_x10(u32 a, u32 b) {
    /* luminance from linearised channels; good enough to flag unreadable pairs */
    u32 la = (lin((a >> 16) & 0xFF) * 2126u + lin((a >> 8) & 0xFF) * 7152u + lin(a & 0xFF) * 722u) / 10000u;
    u32 lb = (lin((b >> 16) & 0xFF) * 2126u + lin((b >> 8) & 0xFF) * 7152u + lin(b & 0xFF) * 722u) / 10000u;
    u32 hi = la > lb ? la : lb, lo = la > lb ? lb : la;
    u32 r = (hi + 50u) * 10u / (lo + 50u);    /* both scaled by 1000, +0.05 -> +50 */
    if (r < 10) r = 10;
    if (r > 210) r = 210;
    return r;
}

static bool key_is(const char *s, u32 n, const char *k) {
    u32 i = 0;
    for (; k[i]; i++) if (i >= n || s[i] != k[i]) return false;
    return i == n;
}

static u32 parse_num(const char *v, u32 n) {
    u32 r = 0;
    for (u32 i = 0; i < n && v[i] >= '0' && v[i] <= '9'; i++) r = r * 10u + (u32)(v[i] - '0');
    return r;
}

static bool val_color(const char *v, u32 n, u32 *out) {
    char b[16];
    if (n >= sizeof b) return false;
    for (u32 i = 0; i < n; i++) b[i] = v[i];
    b[n] = '\0';
    return theme_color_parse(b, out);
}

bool theme_pkg_parse(const char *t_, u32 len, theme_pkg_t *t) {
    theme_pkg_default(t, true);
    static const char H[] = "CARETHEME ";
    if (!t_ || len < 10) return false;
    for (u32 i = 0; i < 10; i++) if (t_[i] != H[i]) return false;
    u32 i = 0;
    while (i < len && t_[i] != '\n') i++;
    while (i < len) {
        i++;
        u32 ls = i;
        while (i < len && t_[i] != '\n') i++;
        u32 n = i - ls;
        const char *line = t_ + ls;
        if (n && line[n - 1] == '\r') n--;
        u32 eq = 0;
        while (eq < n && line[eq] != '=') eq++;
        if (eq == n) continue;
        const char *v = line + eq + 1; u32 vn = n - eq - 1;
        if (key_is(line, eq, "name")) { char b[32]; u32 k = vn < 31 ? vn : 31; for (u32 j = 0; j < k; j++) b[j] = v[j]; b[k] = 0; scopy(t->name, sizeof t->name, b); }
        else if (key_is(line, eq, "author")) { char b[32]; u32 k = vn < 31 ? vn : 31; for (u32 j = 0; j < k; j++) b[j] = v[j]; b[k] = 0; scopy(t->author, sizeof t->author, b); }
        else if (key_is(line, eq, "mode")) t->dark = !(vn >= 5 && v[0] == 'l');
        else if (key_is(line, eq, "primary")) val_color(v, vn, &t->primary);
        else if (key_is(line, eq, "bg")) val_color(v, vn, &t->bg);
        else if (key_is(line, eq, "surface")) val_color(v, vn, &t->surface);
        else if (key_is(line, eq, "text")) val_color(v, vn, &t->text);
        else if (key_is(line, eq, "dock")) t->dock_pos = (vn && v[0] == 'l') ? 1u : (vn && v[0] == 'r') ? 2u : 0u;
        else if (key_is(line, eq, "autohide")) t->dock_autohide = vn && v[0] == '1';
        else if (key_is(line, eq, "glass")) { u32 g = parse_num(v, vn); t->glass_pct = g < 40 ? 40 : g > 100 ? 100 : g; }
        else if (key_is(line, eq, "widgets")) t->widgets = parse_num(v, vn) & THEME_WIDGET_ALL;
    }
    return true;
}

static u32 put(char *b, u32 cap, u32 p, const char *s) {
    while (*s && p + 1 < cap) b[p++] = *s++;
    return p;
}
static u32 put_num(char *b, u32 cap, u32 p, u32 v) {
    char r[11]; u32 n = 0;
    do { r[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n && p + 1 < cap) b[p++] = r[--n];
    return p;
}
static u32 put_color(char *b, u32 cap, u32 p, const char *k, u32 c) {
    char h[7]; theme_color_hex(c, h);
    p = put(b, cap, p, k); p = put(b, cap, p, h);
    return put(b, cap, p, "\n");
}

u32 theme_pkg_serialize(const theme_pkg_t *t, char *buf, u32 cap) {
    if (!cap) return 0;
    u32 p = 0;
    p = put(buf, cap, p, "CARETHEME 1\nname="); p = put(buf, cap, p, t->name);
    p = put(buf, cap, p, "\nauthor="); p = put(buf, cap, p, t->author);
    p = put(buf, cap, p, t->dark ? "\nmode=dark\n" : "\nmode=light\n");
    p = put_color(buf, cap, p, "primary=", t->primary);
    p = put_color(buf, cap, p, "bg=", t->bg);
    p = put_color(buf, cap, p, "surface=", t->surface);
    p = put_color(buf, cap, p, "text=", t->text);
    p = put(buf, cap, p, t->dock_pos == 1 ? "dock=left\n" : t->dock_pos == 2 ? "dock=right\n" : "dock=bottom\n");
    p = put(buf, cap, p, t->dock_autohide ? "autohide=1\n" : "autohide=0\n");
    p = put(buf, cap, p, "glass="); p = put_num(buf, cap, p, t->glass_pct); p = put(buf, cap, p, "\n");
    p = put(buf, cap, p, "widgets="); p = put_num(buf, cap, p, t->widgets); p = put(buf, cap, p, "\n");
    buf[p] = '\0';
    return p;
}

void theme_pkg_id(const char *name, char *out, u32 cap) {
    u32 o = 0; bool dash = false;
    for (u32 i = 0; name && name[i] && o + 1 < cap; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) { out[o++] = c; dash = false; }
        else if (!dash && o) { out[o++] = '-'; dash = true; }
    }
    while (o && out[o - 1] == '-') o--;
    if (!o) { const char *d = "theme"; while (*d && o + 1 < cap) out[o++] = *d++; }
    out[o] = '\0';
}

u32 theme_pkg_make_care(const theme_pkg_t *t, const char *version, char *buf, u32 cap) {
    if (!cap) return 0;
    char id[32], payload[512];
    theme_pkg_id(t->name, id, sizeof id);
    theme_pkg_serialize(t, payload, sizeof payload);
    u32 p = 0;
    p = put(buf, cap, p, "CARE 1.0\nname="); p = put(buf, cap, p, id);
    p = put(buf, cap, p, "\nversion="); p = put(buf, cap, p, version && version[0] ? version : "1.0.0");
    p = put(buf, cap, p, "\ndescription=Theme: "); p = put(buf, cap, p, t->name);
    p = put(buf, cap, p, "\nauthor="); p = put(buf, cap, p, t->author[0] ? t->author : "CareOS user");
    p = put(buf, cap, p, "\nicon=generic\ncategory=Themes\nkind=theme\ntags=theme,");
    p = put(buf, cap, p, t->dark ? "dark" : "light");
    p = put(buf, cap, p, "\npermissions=gui\n---FILES---\nFILE theme.ctheme\n");
    p = put(buf, cap, p, payload);
    p = put(buf, cap, p, "---ENDFILE---\n---END---\n");
    buf[p] = '\0';
    return p;
}

bool theme_pkg_from_care(const char *text, u32 len, theme_pkg_t *t) {
    static const char M[] = "FILE theme.ctheme\n";
    u32 ml = (u32)sizeof M - 1;
    for (u32 i = 0; i + ml <= len; i++) {
        if ((i == 0 || text[i - 1] == '\n')) {
            u32 k = 0;
            while (k < ml && text[i + k] == M[k]) k++;
            if (k == ml) {
                u32 s = i + ml, e = s;
                while (e < len) {
                    if ((e == s || text[e - 1] == '\n') && e + 11 <= len && text[e] == '-' && text[e + 1] == '-' && text[e + 2] == '-' && text[e + 3] == 'E') break;
                    e++;
                }
                return theme_pkg_parse(text + s, e - s, t);
            }
        }
    }
    (void)slen;
    return false;
}
