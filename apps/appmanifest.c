/* apps/appmanifest.c -- app.toml parser. See appmanifest.h. */
#include "appmanifest.h"

static u32 am_len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool am_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static char am_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool am_ieq(const char *a, const char *b) {
    while (*a && am_lower(*a) == am_lower(*b)) { a++; b++; }
    return am_lower(*a) == am_lower(*b);
}
static void am_set(char *dst, u32 max, const char *src) {
    u32 i = 0;
    while (src[i] && i + 1 < max) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}
static void am_fail(am_error_t *e, u32 line, const char *msg) {
    if (!e) return;
    e->line = line;
    am_set(e->msg, AM_ERR_MAX, msg);
}

static const char *const perm_names[AM_PERM_COUNT] = {
    "gui", "net", "fs.read", "fs.write", "fs.home", "audio",
    "clipboard", "notifications", "background"
};
const char *am_perm_name(u32 i) { return i < AM_PERM_COUNT ? perm_names[i] : ""; }
u32 am_perm_from_name(const char *n) {
    for (u32 i = 0; i < AM_PERM_COUNT; i++) if (am_eq(n, perm_names[i])) return 1u << i;
    return 0;
}
u32 am_perms_string(u32 mask, char *out, u32 max) {
    u32 p = 0;
    if (!max) return 0;
    for (u32 i = 0; i < AM_PERM_COUNT; i++) {
        if (!(mask & (1u << i))) continue;
        u32 l = am_len(perm_names[i]);
        if (p + l + (p ? 1 : 0) + 1 > max) break;
        if (p) out[p++] = ',';
        for (u32 k = 0; k < l; k++) out[p++] = perm_names[i][k];
    }
    out[p] = '\0';
    return p;
}

const char *am_ext_of(const char *f) {
    const char *dot = 0;
    for (const char *p = f; *p; p++) {
        if (*p == '/') dot = 0;
        else if (*p == '.') dot = p;
    }
    return (dot && dot != f && dot[1]) ? dot + 1 : "";
}
bool am_handles_ext(const app_manifest_t *m, const char *ext) {
    if (!ext) return false;
    if (*ext == '.') ext++;
    if (!*ext) return false;
    for (u32 i = 0; i < m->n_file_types; i++) if (am_ieq(m->file_types[i], ext)) return true;
    return false;
}

/* ---- scanning ----------------------------------------------------------- */
typedef struct { const char *p, *end; } cur_t;

static void skip_ws(cur_t *c) { while (c->p < c->end && (*c->p == ' ' || *c->p == '\t')) c->p++; }

/* Parse a string literal at c into buf. False on error (why set). */
static bool parse_string(cur_t *c, char *buf, u32 max, const char **why) {
    char q = *c->p++;
    u32 n = 0;
    for (;;) {
        if (c->p >= c->end || *c->p == '\n' || *c->p == '\r') { *why = "unterminated string"; return false; }
        char ch = *c->p++;
        if (ch == q) break;
        if (q == '"' && ch == '\\') {
            if (c->p >= c->end) { *why = "bad escape"; return false; }
            char e = *c->p++;
            ch = e == 'n' ? '\n' : e == 't' ? '\t' : (e == '"' || e == '\\') ? e : 0;
            if (!ch) { *why = "unknown escape"; return false; }
        }
        if (n + 1 < max) buf[n++] = ch;
        else { *why = "string too long"; return false; }
    }
    buf[n] = '\0';
    return true;
}

typedef enum { V_NONE, V_STR, V_INT, V_BOOL, V_ARR } vkind_t;
#define ARR_MAX (AM_MAX_TYPES + 4)
typedef struct {
    vkind_t kind;
    char    str[AM_EXEC_MAX];
    i32     num;
    bool    b;
    char    arr[ARR_MAX][32];
    u32     n_arr;
    bool    arr_overflow;
} value_t;

/* True if the text still has an unclosed '[' (so the value continues). */
static bool array_open(const char *p, const char *end) {
    int depth = 0; char q = 0;
    for (; p < end; p++) {
        if (q) { if (*p == q) q = 0; else if (q == '"' && *p == '\\') p++; continue; }
        if (*p == '"' || *p == '\'') q = *p;
        else if (*p == '#') { while (p < end && *p != '\n') p++; if (p >= end) break; }
        else if (*p == '[') depth++;
        else if (*p == ']') depth--;
    }
    return depth > 0;
}

static bool parse_value(cur_t *c, value_t *v, const char **why) {
    skip_ws(c);
    v->kind = V_NONE; v->n_arr = 0; v->arr_overflow = false;
    if (c->p >= c->end) { *why = "missing value"; return false; }
    char ch = *c->p;
    if (ch == '"' || ch == '\'') {
        v->kind = V_STR;
        return parse_string(c, v->str, sizeof v->str, why);
    }
    if (ch == '[') {
        c->p++;
        v->kind = V_ARR;
        for (;;) {
            while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r' || *c->p == ',')) c->p++;
            if (c->p < c->end && *c->p == '#') { while (c->p < c->end && *c->p != '\n') c->p++; continue; }
            if (c->p >= c->end) { *why = "unterminated array"; return false; }
            if (*c->p == ']') { c->p++; return true; }
            if (*c->p != '"' && *c->p != '\'') { *why = "arrays hold strings only"; return false; }
            char tmp[32];
            if (!parse_string(c, tmp, sizeof tmp, why)) return false;
            if (v->n_arr < ARR_MAX) am_set(v->arr[v->n_arr++], sizeof v->arr[0], tmp);
            else v->arr_overflow = true;
        }
    }
    char tok[24]; u32 n = 0;
    while (c->p < c->end && *c->p != ' ' && *c->p != '\t' && *c->p != '\n' && *c->p != '\r' && *c->p != '#') {
        if (n + 1 >= sizeof tok) { *why = "bad value"; return false; }
        tok[n++] = *c->p++;
    }
    tok[n] = '\0';
    if (am_eq(tok, "true")) { v->kind = V_BOOL; v->b = true; return true; }
    if (am_eq(tok, "false")) { v->kind = V_BOOL; v->b = false; return true; }
    u32 i = 0; bool neg = false; i32 acc = 0;
    if (tok[0] == '-' || tok[0] == '+') { neg = tok[0] == '-'; i = 1; }
    if (!tok[i]) { *why = "bad value"; return false; }
    for (; tok[i]; i++) {
        if (tok[i] == '_') continue;
        if (tok[i] < '0' || tok[i] > '9') { *why = "bad value"; return false; }
        acc = acc * 10 + (tok[i] - '0');
        if (acc > 100000) { *why = "number out of range"; return false; }
    }
    v->kind = V_INT; v->num = neg ? -acc : acc;
    return true;
}

static bool valid_id(const char *s) {
    u32 n = am_len(s);
    if (!n || n >= AM_ID_MAX) return false;
    for (u32 i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return s[0] != '.' && s[0] != '-';
}
/* Relative path inside the package: no leading '/', no '..' segment. */
static bool valid_relpath(const char *s) {
    if (!*s || *s == '/') return false;
    for (const char *p = s; *p; ) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || !p[2])) return false;
        while (*p && *p != '/') p++;
        if (*p == '/') p++;
    }
    return true;
}
static bool valid_ext(const char *s) {
    u32 n = am_len(s);
    if (!n || n >= AM_TYPE_MAX) return false;
    for (u32 i = 0; i < n; i++) {
        char c = am_lower(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '_')) return false;
    }
    return true;
}

typedef enum { T_ROOT, T_PERMS, T_WINDOW, T_OTHER } table_t;

bool am_parse(const char *text, u32 len, app_manifest_t *m, am_error_t *err) {
    u8 *z = (u8 *)m;
    for (u32 i = 0; i < sizeof *m; i++) z[i] = 0;
    am_set(m->version, AM_VER_MAX, "0.0.0");
    m->window.width = 640; m->window.height = 480;
    m->window.min_width = 200; m->window.min_height = 120;
    m->window.resizable = true; m->window.single_instance = true;
    if (err) { err->line = 0; err->msg[0] = '\0'; }
    if (!text) { am_fail(err, 0, "no manifest"); return false; }

    table_t table = T_ROOT;
    bool have_id = false, have_exec = false, have_name = false;
    bool seen_perms = false, seen_window = false;
    u32 line_no = 0;
    const char *p = text, *end = text + len;
    static value_t val;      /* large; manifests are parsed one at a time */

    while (p < end) {
        const char *ls = p;
        while (p < end && *p != '\n') p++;
        const char *le = p;
        if (p < end) p++;
        line_no++;
        u32 start_line = line_no;
        if (le > ls && le[-1] == '\r') le--;
        while (ls < le && (*ls == ' ' || *ls == '\t')) ls++;
        if (ls == le || *ls == '#') continue;

        if (*ls == '[') {                      /* table header */
            const char *q = ls + 1;
            char name[24]; u32 n = 0;
            while (q < le && *q != ']') {
                if (n + 1 >= sizeof name) { am_fail(err, line_no, "table name too long"); return false; }
                name[n++] = *q++;
            }
            if (q >= le) { am_fail(err, line_no, "unterminated table header"); return false; }
            name[n] = '\0';
            q++;
            while (q < le && (*q == ' ' || *q == '\t')) q++;
            if (q < le && *q != '#') { am_fail(err, line_no, "junk after table header"); return false; }
            if (am_eq(name, "permissions")) {
                if (seen_perms) { am_fail(err, line_no, "duplicate [permissions]"); return false; }
                seen_perms = true; table = T_PERMS;
            } else if (am_eq(name, "window")) {
                if (seen_window) { am_fail(err, line_no, "duplicate [window]"); return false; }
                seen_window = true; table = T_WINDOW;
            } else { table = T_OTHER; }       /* unknown tables skipped */
            continue;
        }

        /* key = value */
        char key[24]; u32 kn = 0;
        const char *q = ls;
        while (q < le && *q != '=' && *q != ' ' && *q != '\t') {
            char c = *q;
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            if (!ok || kn + 1 >= sizeof key) { am_fail(err, line_no, "bad key"); return false; }
            key[kn++] = *q++;
        }
        key[kn] = '\0';
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        if (!kn || q >= le || *q != '=') { am_fail(err, line_no, "expected key = value"); return false; }
        q++;

        /* Arrays may continue over further lines: extend to the closing ']'. */
        const char *vend = le;
        {
            const char *vs = q;
            while (vs < vend && (*vs == ' ' || *vs == '\t')) vs++;
            if (vs < vend && *vs == '[') {
                while (array_open(vs, vend) && p < end) {
                    while (p < end && *p != '\n') p++;
                    vend = p;
                    if (p < end) p++;
                    line_no++;
                }
                if (array_open(vs, vend)) { am_fail(err, start_line, "unterminated array"); return false; }
            }
        }
        cur_t c = { q, vend };
        const char *why = "bad value";
        if (table != T_OTHER) {
            if (!parse_value(&c, &val, &why)) { am_fail(err, start_line, why); return false; }
            while (c.p < c.end && (*c.p == ' ' || *c.p == '\t' || *c.p == '\r')) c.p++;
            if (c.p < c.end && *c.p != '#') { am_fail(err, start_line, "junk after value"); return false; }
        } else continue;

        if (table == T_ROOT) {
            if (am_eq(key, "id") || am_eq(key, "name") || am_eq(key, "version") || am_eq(key, "executable") ||
                am_eq(key, "icon") || am_eq(key, "description") || am_eq(key, "category") || am_eq(key, "author")) {
                if (val.kind != V_STR) { am_fail(err, start_line, "expected a string"); return false; }
                if (am_eq(key, "id")) {
                    if (!valid_id(val.str)) { am_fail(err, start_line, "invalid id (use a-z 0-9 - _ .)"); return false; }
                    am_set(m->id, AM_ID_MAX, val.str); have_id = true;
                } else if (am_eq(key, "name")) {
                    if (!val.str[0] || am_len(val.str) >= AM_NAME_MAX) { am_fail(err, start_line, "invalid name"); return false; }
                    am_set(m->name, AM_NAME_MAX, val.str); have_name = true;
                } else if (am_eq(key, "version")) {
                    if (!val.str[0] || am_len(val.str) >= AM_VER_MAX) { am_fail(err, start_line, "invalid version"); return false; }
                    am_set(m->version, AM_VER_MAX, val.str);
                } else if (am_eq(key, "executable")) {
                    if (!valid_relpath(val.str) || am_len(val.str) >= AM_EXEC_MAX) { am_fail(err, start_line, "executable must be a relative path inside the package"); return false; }
                    am_set(m->executable, AM_EXEC_MAX, val.str); have_exec = true;
                } else if (am_eq(key, "icon")) {
                    if (am_len(val.str) >= AM_ICON_MAX) { am_fail(err, start_line, "icon too long"); return false; }
                    am_set(m->icon, AM_ICON_MAX, val.str);
                } else if (am_eq(key, "description")) am_set(m->description, AM_DESC_MAX, val.str);
                else if (am_eq(key, "category")) am_set(m->category, sizeof m->category, val.str);
                else am_set(m->author, sizeof m->author, val.str);
            } else if (am_eq(key, "file_types")) {
                if (val.kind != V_ARR) { am_fail(err, start_line, "file_types must be an array"); return false; }
                if (val.arr_overflow || val.n_arr > AM_MAX_TYPES) { am_fail(err, start_line, "too many file_types"); return false; }
                for (u32 i = 0; i < val.n_arr; i++) {
                    const char *e = val.arr[i];
                    if (*e == '.') e++;
                    if (!valid_ext(e)) { am_fail(err, start_line, "invalid file type"); return false; }
                    u32 k = 0;
                    for (; e[k]; k++) m->file_types[m->n_file_types][k] = am_lower(e[k]);
                    m->file_types[m->n_file_types][k] = '\0';
                    m->n_file_types++;
                }
            }   /* unknown root keys ignored for forward compatibility */
        } else if (table == T_PERMS) {
            if (am_eq(key, "allow")) {
                if (val.kind != V_ARR) { am_fail(err, start_line, "allow must be an array"); return false; }
                for (u32 i = 0; i < val.n_arr; i++) {
                    u32 bit = am_perm_from_name(val.arr[i]);
                    if (!bit) { am_fail(err, start_line, "unknown permission"); return false; }
                    m->permissions |= bit;
                }
            } else {
                if (val.kind != V_BOOL) { am_fail(err, start_line, "permission must be true or false"); return false; }
                u32 bit = am_perm_from_name(key);
                if (!bit) { am_fail(err, start_line, "unknown permission"); return false; }
                if (val.b) m->permissions |= bit; else m->permissions &= ~bit;
            }
        } else if (table == T_WINDOW) {
            if (am_eq(key, "title")) {
                if (val.kind != V_STR) { am_fail(err, start_line, "title must be a string"); return false; }
                am_set(m->window.title, AM_NAME_MAX, val.str);
            } else if (am_eq(key, "width") || am_eq(key, "height") || am_eq(key, "min_width") || am_eq(key, "min_height")) {
                if (val.kind != V_INT || val.num < 1 || val.num > 8192) { am_fail(err, start_line, "size must be 1..8192"); return false; }
                if (am_eq(key, "width")) m->window.width = val.num;
                else if (am_eq(key, "height")) m->window.height = val.num;
                else if (am_eq(key, "min_width")) m->window.min_width = val.num;
                else m->window.min_height = val.num;
            } else if (am_eq(key, "resizable") || am_eq(key, "single_instance") || am_eq(key, "background")) {
                if (val.kind != V_BOOL) { am_fail(err, start_line, "expected true or false"); return false; }
                if (am_eq(key, "resizable")) m->window.resizable = val.b;
                else if (am_eq(key, "single_instance")) m->window.single_instance = val.b;
                else if (val.b) m->permissions |= AM_PERM_BACKGROUND; else m->permissions &= ~AM_PERM_BACKGROUND;
            }
        }
    }

    if (!have_id) { am_fail(err, 0, "missing required key: id"); return false; }
    if (!have_exec) { am_fail(err, 0, "missing required key: executable"); return false; }
    if (!have_name) am_set(m->name, AM_NAME_MAX, m->id);
    if (!m->window.title[0]) am_set(m->window.title, AM_NAME_MAX, m->name);
    if (m->window.min_width > m->window.width) m->window.min_width = m->window.width;
    if (m->window.min_height > m->window.height) m->window.min_height = m->window.height;
    return true;
}
