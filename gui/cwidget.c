/* gui/cwidget.c -- see cwidget.h. */
#include "cwidget.h"

enum { X_NUM, X_STR, X_NAME, X_ROW, X_EVENT, X_CAT, X_NEG, X_NOT, X_IF, X_OR, X_AND, X_EQ, X_NE, X_LT, X_LE, X_GT, X_GE,
       X_ADD, X_SUB, X_MUL, X_DIV, X_MOD, X_MAX, X_MIN, X_PAD, X_UPPER, X_LOWER, X_LEN };
#define MAX_TREE 24                       /* how deep an expression may nest: cw_eval recurses */

static const char *const KIND[CK_COUNT] = { "row", "column", "stack", "text", "image", "rect", "progress", "bars", "button", "slider", "list", "input" };
static const char *const PROP[CP_COUNT] = {
    "layer", "anchor", "margin", "width", "height", "padding", "gap", "align", "grow", "visible",
    "value", "size", "font", "weight", "color", "wrap", "background", "opacity", "radius", "border", "track",
    "src", "icon", "shape", "for", "max", "placeholder", "on_click", "on_change", "on_submit", "on_tick" };

typedef struct {
    cw_t *w; const char *s; u32 n, i, line; bool bad;
    const char *list; bool in_list;       /* the source of the list being read */
    u32 script_at, script_n;
    u8 deep[CW_EXPRS];
} P;

static bool same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static i32 clamp(i64 v, i32 lo, i32 hi) { return v < lo ? lo : v > hi ? hi : (i32)v; }
static bool container(u8 k) { return k == CK_ROW || k == CK_COLUMN || k == CK_STACK || k == CK_LIST; }

/* msg may hold one %s. */
static void fail(P *p, const char *msg, const char *what) {
    if (p->bad) return;
    p->bad = true; p->w->err_line = p->line;
    u32 k = 0, cap = sizeof p->w->err - 1; char *o = p->w->err;
    for (; *msg && k < cap; msg++) {
        if (msg[0] == '%' && msg[1] == 's') { for (u32 j = 0; what && what[j] && j < 32 && k < cap; j++) o[k++] = what[j]; msg++; }
        else o[k++] = *msg;
    }
    o[k] = 0;
}
static char at(const P *p, u32 k) { return p->i + k < p->n ? p->s[p->i + k] : 0; }
static void skip(P *p) {                  /* blanks, line ends, comments */
    while (p->i < p->n) {
        char c = p->s[p->i];
        if (c == '\n') { p->line++; p->i++; }
        else if (space(c)) p->i++;
        else if (c == '#' || (c == '/' && at(p, 1) == '/')) while (p->i < p->n && p->s[p->i] != '\n') p->i++;
        else break;
    }
}
static u32 word(const P *p, u32 from, char *out, u32 cap) {          /* characters read */
    u32 k = 0, m = 0;
    while (from + k < p->n && (letter(p->s[from + k]) || (k && digit(p->s[from + k])))) {
        if (m + 1 < cap) out[m++] = p->s[from + k];
        k++;
    }
    out[m] = 0;
    return k;
}
static int find(const char *const *t, int n, const char *s) { for (int i = 0; i < n; i++) if (same(t[i], s)) return i; return -1; }

static u32 keep(P *p, const char *s, u32 n) {
    cw_t *w = p->w;
    if (w->np + n + 1 > CW_POOL) { fail(p, "the file holds too much text", NULL); return 0; }
    u32 r = w->np;
    kmemcpy(w->pool + r, s, n); w->pool[r + n] = 0; w->np += n + 1;
    return r;
}
static i16 node_x(P *p, u8 op, i16 a, i16 b, i16 c) {
    cw_t *w = p->w;
    if (p->bad) return 0;
    if (w->ne == CW_EXPRS) { fail(p, "too many values in one file", NULL); return 0; }
    u32 d = 0; const i16 k[3] = { a, b, c };
    for (int i = 0; i < 3; i++) if (k[i] >= 0 && p->deep[k[i]] > d) d = p->deep[k[i]];
    if (d + 1 > MAX_TREE) { fail(p, "this value is too long", NULL); return 0; }
    p->deep[w->ne] = (u8)(d + 1);
    w->e[w->ne] = (cw_expr_t){ .op = op, .a = a, .b = b, .c = c };
    return (i16)w->ne++;
}
static i16 text_x(P *p, const char *s, u32 n) {
    u32 where = keep(p, s, n);
    i16 e = node_x(p, X_STR, -1, -1, -1);
    if (!p->bad) p->w->e[e].str = (u16)where;
    return e;
}

/* ---- ${ ... } ------------------------------------------------------------------ */
static i16 expr(P *p, int lvl, u32 deep);
static bool take(P *p, const char *t) {
    while (space(at(p, 0))) p->i++;
    u32 n = (u32)kstrlen(t);
    for (u32 k = 0; k < n; k++) if (at(p, k) != t[k]) return false;
    p->i += n;
    return true;
}
static i16 call(P *p, const char *nm, u32 deep) {                    /* at the ( */
    static const struct { const char *n; u8 op, args; } F[] = {
        { "max", X_MAX, 2 }, { "min", X_MIN, 2 }, { "pad", X_PAD, 1 }, { "upper", X_UPPER, 1 }, { "lower", X_LOWER, 1 }, { "len", X_LEN, 1 } };
    for (u32 f = 0; f < sizeof F / sizeof F[0]; f++) {
        if (!same(F[f].n, nm)) continue;
        p->i++;
        i16 a = expr(p, 0, deep + 1), b = -1;
        if (F[f].args == 2) {
            if (!p->bad && !take(p, ",")) fail(p, "%s needs two values", nm);
            b = expr(p, 0, deep + 1);
        }
        if (!p->bad && !take(p, ")")) fail(p, "a ) is missing after %s", nm);
        return node_x(p, F[f].op, a, b, -1);
    }
    fail(p, "there is no function %s", nm);
    return 0;
}
static i16 name(P *p, u32 deep) {
    char nm[64], part[32], fb[32]; u32 n = 0;
    for (;;) {
        u32 k = word(p, p->i, part, sizeof part);
        if (!k) { fail(p, "a name ends with a dot", NULL); return 0; }
        p->i += k;
        for (u32 j = 0; part[j]; j++) if (n + 2 < sizeof nm) nm[n++] = part[j];
        nm[n] = 0;
        if (at(p, 0) != '.') break;
        p->i++;
        if (n + 2 < sizeof nm) nm[n++] = '.';
    }
    if (at(p, 0) == '(') return call(p, nm, deep);
    if (same(nm, "index")) return node_x(p, X_ROW, -1, -1, -1);
    const char *field = ""; i16 ix = -1;
    if (!kstrncmp(nm, "item", 4) && (!nm[4] || nm[4] == '.')) {
        if (!p->in_list) { fail(p, "item only works inside a list", NULL); return 0; }
        kstrncpy(fb, nm[4] ? nm + 5 : "", sizeof fb - 1); fb[sizeof fb - 1] = 0; field = fb;
        kstrncpy(nm, p->list, sizeof nm - 1); nm[sizeof nm - 1] = 0;
        ix = node_x(p, X_ROW, -1, -1, -1);
    } else if (at(p, 0) == '[') {
        p->i++; ix = expr(p, 0, deep + 1);
        if (!p->bad && !take(p, "]")) { fail(p, "a ] is missing", NULL); return 0; }
        if (at(p, 0) == '.') {
            p->i++;
            u32 k = word(p, p->i, fb, sizeof fb);
            if (!k) { fail(p, "a name ends with a dot", NULL); return 0; }
            p->i += k; field = fb;
        }
    }
    u32 sn = keep(p, nm, (u32)kstrlen(nm)), sf = keep(p, field, (u32)kstrlen(field));
    i16 e = node_x(p, X_NAME, ix, -1, -1);
    if (!p->bad) { p->w->e[e].str = (u16)sn; p->w->e[e].field = (u16)sf; p->w->e[e].num = (i32)p->line; }
    return e;
}
static i16 atom(P *p, u32 deep) {
    if (p->bad) return 0;
    if (deep > MAX_TREE) { fail(p, "too many brackets", NULL); return 0; }
    while (space(at(p, 0))) p->i++;
    char c = at(p, 0);
    if (c == '(') {
        p->i++;
        i16 e = expr(p, 0, deep + 1);
        if (!p->bad && !take(p, ")")) fail(p, "a ) is missing", NULL);
        return e;
    }
    if (c == '-' || c == '!') { p->i++; i16 e = atom(p, deep + 1); return node_x(p, c == '-' ? X_NEG : X_NOT, e, -1, -1); }
    if (digit(c)) {
        i64 v = 0;
        while (digit(at(p, 0))) { if (v < 0x7FFFFFFF) v = v * 10 + (at(p, 0) - '0'); p->i++; }
        i16 e = node_x(p, X_NUM, -1, -1, -1);
        if (!p->bad) p->w->e[e].num = v > 0x7FFFFFFF ? 0x7FFFFFFF : (i32)v;
        return e;
    }
    if (c == '\'' || c == '"') {
        u32 from = ++p->i;
        while (p->i < p->n && p->s[p->i] != c && p->s[p->i] != '\n') p->i++;
        if (at(p, 0) != c) { fail(p, "a quote is not closed", NULL); return 0; }
        i16 e = text_x(p, p->s + from, p->i - from); p->i++;
        return e;
    }
    if (letter(c)) return name(p, deep);
    if (c == '}') fail(p, "something is missing before the }", NULL);
    else if (!c || c == '\n') fail(p, "a } is missing after ${", NULL);
    else { char t[2] = { c, 0 }; fail(p, "%s does not belong here", t); }
    return 0;
}
/* The longer sign first. */
static const struct { const char *t; u8 op, lvl; } OPS[] = {
    { "||", X_OR, 1 }, { "&&", X_AND, 2 }, { "==", X_EQ, 3 }, { "!=", X_NE, 3 }, { "<=", X_LE, 4 }, { ">=", X_GE, 4 }, { "<", X_LT, 4 }, { ">", X_GT, 4 },
    { "+", X_ADD, 5 }, { "-", X_SUB, 5 }, { "*", X_MUL, 6 }, { "/", X_DIV, 6 }, { "%", X_MOD, 6 } };
static i16 expr(P *p, int lvl, u32 deep) {
    if (p->bad) return 0;
    if (deep > MAX_TREE) { fail(p, "too many brackets", NULL); return 0; }
    if (lvl == 0) {
        i16 c = expr(p, 1, deep);
        if (p->bad || !take(p, "?")) return c;
        i16 a = expr(p, 0, deep + 1);
        if (!p->bad && !take(p, ":")) fail(p, "a : is missing after the ?", NULL);
        i16 b = expr(p, 0, deep + 1);
        return node_x(p, X_IF, c, a, b);
    }
    if (lvl == 7) return atom(p, deep);
    i16 a = expr(p, lvl + 1, deep);
    while (!p->bad) {
        u32 k = 0, n = sizeof OPS / sizeof OPS[0];
        for (; k < n; k++) if (OPS[k].lvl == lvl && take(p, OPS[k].t)) break;
        if (k == n) break;
        i16 b = expr(p, lvl + 1, deep);
        a = node_x(p, OPS[k].op, a, b, -1);
    }
    return a;
}

/* ---- Values --------------------------------------------------------------------- */
/* Does something new begin here: "name: ", or an element? */
static bool next_begins(const P *p, u32 from) {
    char t[24]; u32 k = word(p, from, t, sizeof t);
    if (!k) return false;
    char c = from + k < p->n ? p->s[from + k] : 0, d = from + k + 1 < p->n ? p->s[from + k + 1] : '\n';
    if (c == ':' && (space(d) || d == '\n') && find(PROP, CP_COUNT, t) >= 0) return true;
    if (find(KIND, CK_COUNT, t) < 0 && !same(t, "script")) return false;
    u32 j = from + k;
    while (j < p->n && space(p->s[j])) j++;
    return j < p->n && p->s[j] == '{';
}
static void join(P *p, i16 *e, i16 add) { *e = *e < 0 ? add : node_x(p, X_CAT, *e, add, -1); }

static i16 value(P *p) {
    char lit[256]; u32 n = 0; i16 e = -1;
    while (space(at(p, 0))) p->i++;
    bool quoted = at(p, 0) == '"';
    if (quoted) p->i++;
    for (;;) {
        char c = at(p, 0);
        if (p->bad) return 0;
        if (quoted ? c == '"' : (c == '}' || c == '\n' || !c)) break;
        if (quoted && (!c || c == '\n')) { fail(p, "a quote is not closed", NULL); return 0; }
        if (!quoted && space(c) && next_begins(p, p->i + 1)) break;
        if (c == '$' && at(p, 1) == '{') {
            if (n) { join(p, &e, text_x(p, lit, n)); n = 0; }
            p->i += 2;
            i16 x = expr(p, 0, 0);
            if (!p->bad && !take(p, "}")) fail(p, "a } is missing after ${", NULL);
            join(p, &e, x);
            continue;
        }
        if (quoted && c == '\\' && at(p, 1) && at(p, 1) != '\n') { p->i++; c = at(p, 0); if (c == 'n') c = '\n'; }
        if (n == sizeof lit) { fail(p, "this text is too long", NULL); return 0; }
        lit[n++] = c; p->i++;
    }
    if (quoted) p->i++;
    else while (n && space(lit[n - 1])) n--;
    if (n || e < 0) join(p, &e, text_x(p, lit, n));
    return e;
}
/* What an event does: Care statements, up to the end of the line. */
static i16 event(P *p) {
    u32 round = 0; char q = 0;
    while (space(at(p, 0))) p->i++;
    u32 from = p->i;
    for (; p->i < p->n; p->i++) {
        char c = p->s[p->i];
        if (c == '\n') break;
        if (q) { if (c == q) q = 0; continue; }
        if (c == '"' || c == '\'') q = c;
        else if (c == '(') round++;
        else if (c == ')' && round) round--;
        else if (!round && (c == '}' || (space(c) && next_begins(p, p->i + 1)))) break;
    }
    i16 e = text_x(p, p->s + from, p->i - from);
    if (!p->bad) p->w->e[e].op = X_EVENT;
    return e;
}
static void script(P *p) {                /* at the { */
    if (p->script_at) { fail(p, "there are two script parts", NULL); return; }
    u32 from = ++p->i, deep = 1; char q = 0;
    p->w->script_line = (u16)p->line;
    for (; p->i < p->n; p->i++) {
        char c = p->s[p->i];
        if (c == '\n') { p->line++; q = 0; continue; }
        if (q) { if (c == '\\' && at(p, 1) != '\n') p->i++; else if (c == q) q = 0; continue; }
        if (c == '#' || (c == '/' && at(p, 1) == '/')) { while (p->i + 1 < p->n && p->s[p->i + 1] != '\n') p->i++; continue; }
        if (c == '"') q = c;
        else if (c == '{') deep++;
        else if (c == '}' && !--deep) { p->script_at = from; p->script_n = p->i - from; p->i++; return; }
    }
    fail(p, "the script is not closed with }", NULL);
}

static void body(P *p, u32 me, u32 deep) {            /* after the { */
    cw_t *w = p->w; cw_node_t *N = &w->n[me]; i16 last = -1;
    while (!p->bad) {
        skip(p);
        if (at(p, 0) == '}') { p->i++; break; }
        if (p->i >= p->n) { fail(p, "a } is missing at the end", NULL); return; }
        char t[32]; u32 k = word(p, p->i, t, sizeof t);
        if (!k) { char c[2] = { at(p, 0), 0 }; fail(p, "%s does not belong here", c); return; }
        u32 j = p->i + k;
        while (j < p->n && space(p->s[j])) j++;
        char c = j < p->n ? p->s[j] : 0;
        if (c == ':') {
            int pr = find(PROP, CP_COUNT, t);
            if (pr < 0) { fail(p, "there is no property %s", t); return; }
            if (N->prop[pr] >= 0) { fail(p, "%s is given twice", t); return; }
            p->i = j + 1;
            i16 e = pr >= CP_ON_CLICK ? event(p) : value(p);
            if (p->bad) return;
            N->prop[pr] = e;
            if (pr == CP_FOR) {
                if (w->e[e].op != X_STR && w->e[e].op != X_NAME) { fail(p, "for needs the name of a list", NULL); return; }
                w->e[e].op = X_STR;
                if (N->kind == CK_LIST) p->list = w->pool + w->e[e].str;
            }
            continue;
        }
        if (c != '{') { fail(p, "after %s comes a : or a {", t); return; }
        p->i = j;
        if (same(t, "script")) {
            if (me) { fail(p, "the script goes directly into the widget", NULL); return; }
            script(p);
            continue;
        }
        int kd = find(KIND, CK_COUNT, t);
        if (kd < 0) { fail(p, "there is no element %s", t); return; }
        if (!container(N->kind)) { fail(p, "%s cannot have elements inside", KIND[N->kind]); return; }
        if (N->kind == CK_LIST && N->prop[CP_FOR] < 0) { fail(p, "a list starts with for: and the name of one", NULL); return; }
        if (kd == CK_LIST && p->in_list) { fail(p, "a list cannot be inside a list", NULL); return; }
        if (deep + 1 >= CW_DEPTH) { fail(p, "the elements are nested too deep", NULL); return; }
        if (w->nn == CW_NODES) { fail(p, "there are too many elements", NULL); return; }
        u32 id = w->nn++;
        cw_node_t *K = &w->n[id];
        K->kind = (u8)kd; K->parent = (i16)me; K->child = K->next = -1; K->line = (u16)p->line;
        for (int q = 0; q < CP_COUNT; q++) K->prop[q] = -1;
        if (last < 0) N->child = (i16)id; else w->n[last].next = (i16)id;
        last = (i16)id;
        p->i++;
        if (kd == CK_LIST) p->in_list = true;
        body(p, id, deep + 1);
        if (kd == CK_LIST) {
            p->in_list = false;
            if (!p->bad && K->prop[CP_FOR] < 0) { p->line = K->line; fail(p, "a list needs for: and the name of one", NULL); }
        }
    }
}

static void put(P *p, const char *s, u32 n) {
    cw_t *w = p->w;
    if (w->np + n + 1 > CW_POOL) { fail(p, "the script is too long", NULL); return; }
    kmemcpy(w->pool + w->np, s, n); w->np += n; w->pool[w->np] = 0;
}
static void scripts(P *p) {
    cw_t *w = p->w; bool any = p->script_at != 0;
    for (u32 i = 0; i < w->nn; i++) for (int e = CP_ON_CLICK; e <= CP_ON_TICK; e++) any |= w->n[i].prop[e] >= 0;
    if (!any || p->bad) return;
    w->script = (u16)w->np;
    put(p, p->s + p->script_at, p->script_n);
    for (u32 i = 0; i < w->nn; i++) for (int e = CP_ON_CLICK; e <= CP_ON_TICK; e++) {
        if (w->n[i].prop[e] < 0) continue;
        char b[64]; ksprintf(b, "\nfunc on_%d_%d(value, index) { ", (int)i, e);
        const char *t = w->pool + w->e[w->n[i].prop[e]].str;
        put(p, b, (u32)kstrlen(b)); put(p, t, (u32)kstrlen(t)); put(p, "; }", 3);
    }
    w->np++;
}

bool cw_parse(cw_t *w, const char *src, u32 len) {
    static P p;
    kmemset(w, 0, sizeof *w); kmemset(&p, 0, sizeof p);
    p.w = w; p.s = src; p.n = len; p.line = 1; w->np = 1;
    if (len > CW_FILE_MAX) { fail(&p, "the file is too large", NULL); return false; }
    skip(&p);
    char t[16]; u32 k = word(&p, p.i, t, sizeof t);
    if (!same(t, "widget")) { fail(&p, "the file has to start with widget \"name\" {", NULL); return false; }
    p.i += k;
    if (!take(&p, "\"")) { fail(&p, "the widget needs a name in quotes", NULL); return false; }
    for (k = 0; at(&p, 0) && at(&p, 0) != '"' && at(&p, 0) != '\n'; p.i++) if (k < sizeof w->name - 1) w->name[k++] = at(&p, 0);
    if (!k || !take(&p, "\"")) { fail(&p, "the widget needs a name in quotes", NULL); return false; }
    skip(&p);
    if (at(&p, 0) != '{') { fail(&p, "a { is missing after the name", NULL); return false; }
    p.i++;
    w->nn = 1; w->n[0].kind = CK_STACK; w->n[0].parent = w->n[0].child = w->n[0].next = -1; w->n[0].line = (u16)p.line;
    for (int q = 0; q < CP_COUNT; q++) w->n[0].prop[q] = -1;
    body(&p, 0, 0);
    if (!p.bad) { skip(&p); if (p.i < p.n) fail(&p, "there is something after the widget's last }", NULL); }
    scripts(&p);
    return !p.bad;
}

u32 cw_names(const cw_t *w, bool (*fn)(void *, const char *, const char *), void *u) {
    for (u32 i = 0; i < w->nn; i++) {
        i16 f = w->n[i].prop[CP_FOR];
        if (f >= 0 && !fn(u, w->pool + w->e[f].str, "count")) return w->n[i].line;
    }
    for (u32 i = 0; i < w->ne; i++)
        if (w->e[i].op == X_NAME && !fn(u, w->pool + w->e[i].str, w->pool + w->e[i].field)) return (u32)w->e[i].num;
    return 0;
}

/* ---- Working values out ----------------------------------------------------------- */
void cw_set_num(cw_val *v, i32 n) { v->text = false; v->num = n; v->s[0] = 0; }
void cw_set_text(cw_val *v, const char *s) {
    u32 i = 0;
    v->text = true; v->num = 0;
    for (; s[i] && i < CW_STR - 1; i++) v->s[i] = s[i];
    v->s[i] = 0;
}
i32 cw_num(const cw_val *v) {
    if (!v->text) return v->num;
    const char *s = v->s;
    while (space(*s)) s++;
    bool neg = *s == '-';
    if (neg) s++;
    i64 n = 0;
    for (; digit(*s); s++) if (n < 0x7FFFFFFF) n = n * 10 + (*s - '0');
    if (n > 0x7FFFFFFF) n = 0x7FFFFFFF;
    return (i32)(neg ? -n : n);
}
bool cw_true(const cw_val *v) { return v->text ? v->s[0] && !same(v->s, "no") && !same(v->s, "false") && !same(v->s, "0") : v->num != 0; }
static void as_text(cw_val *v) { if (v->text) return; char b[16]; ksprintf(b, "%d", v->num); cw_set_text(v, b); }
static void append(cw_val *a, cw_val *b) {
    as_text(a); as_text(b);
    u32 n = (u32)kstrlen(a->s);
    for (u32 i = 0; b->s[i] && n < CW_STR - 1; i++) a->s[n++] = b->s[i];
    a->s[n] = 0;
}

void cw_eval(const cw_t *w, i32 ei, i32 row, cw_get_fn get, void *u, cw_val *o) {
    if (ei < 0 || (u32)ei >= w->ne) { cw_set_text(o, ""); return; }
    const cw_expr_t *e = &w->e[ei];
    switch (e->op) {
    case X_NUM: cw_set_num(o, e->num); return;
    case X_STR: cw_set_text(o, w->pool + e->str); return;
    case X_ROW: cw_set_num(o, row < 0 ? 0 : row); return;
    case X_EVENT: cw_set_text(o, ""); return;
    case X_NAME: {
        i32 ix = -1;
        if (e->a >= 0) { cw_eval(w, e->a, row, get, u, o); ix = cw_num(o); if (ix < 0) { cw_set_text(o, ""); return; } }
        if (!get || !get(u, w->pool + e->str, ix, w->pool + e->field, o)) cw_set_text(o, "");
        return; }
    case X_IF:
        cw_eval(w, e->a, row, get, u, o);
        cw_eval(w, cw_true(o) ? e->b : e->c, row, get, u, o);
        return;
    case X_OR: case X_AND:
        cw_eval(w, e->a, row, get, u, o);
        if (cw_true(o) == (e->op == X_OR)) { cw_set_num(o, e->op == X_OR); return; }
        cw_eval(w, e->b, row, get, u, o); cw_set_num(o, cw_true(o));
        return;
    default: break;
    }
    cw_eval(w, e->a, row, get, u, o);
    switch (e->op) {
    case X_NEG: cw_set_num(o, (i32)-(i64)cw_num(o)); return;
    case X_NOT: cw_set_num(o, !cw_true(o)); return;
    case X_PAD: { i32 n = cw_num(o); char b[16]; ksprintf(b, n >= 0 && n < 10 ? "0%d" : "%d", n); cw_set_text(o, b); return; }
    case X_LEN: as_text(o); cw_set_num(o, (i32)kstrlen(o->s)); return;
    case X_UPPER: as_text(o); for (char *c = o->s; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32); return;
    case X_LOWER: as_text(o); for (char *c = o->s; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32); return;
    default: break;
    }
    cw_val b; cw_eval(w, e->b, row, get, u, &b);
    if (e->op == X_CAT || (e->op == X_ADD && (o->text || b.text))) { append(o, &b); return; }
    if ((e->op == X_EQ || e->op == X_NE) && (o->text || b.text)) {
        as_text(o); as_text(&b);
        bool q = same(o->s, b.s);
        cw_set_num(o, q == (e->op == X_EQ));
        return;
    }
    i64 l = cw_num(o), r = cw_num(&b), v = 0;
    switch (e->op) {
    case X_EQ: v = l == r; break;
    case X_NE: v = l != r; break;
    case X_LT: v = l < r; break;
    case X_LE: v = l <= r; break;
    case X_GT: v = l > r; break;
    case X_GE: v = l >= r; break;
    case X_ADD: v = l + r; break;
    case X_SUB: v = l - r; break;
    case X_MUL: v = l * r; break;
    case X_DIV: v = r ? l / r : 0; break;
    case X_MOD: v = r ? l % r : 0; break;
    case X_MAX: v = l > r ? l : r; break;
    case X_MIN: v = l < r ? l : r; break;
    default: break;
    }
    cw_set_num(o, (i32)v);
}

/* ---- Layout ------------------------------------------------------------------------- */
typedef struct {
    const cw_t *w; cw_scene_t *s; cw_get_fn get; cw_measure_fn measure; void *u;
    struct { i32 pt, pr, pb, pl, gap, grow; bool fw, fh, anchored; u8 at; } x[CW_ITEMS];    /* only while placing */
} L;
enum { AT_T = 1, AT_B = 2, AT_L = 4, AT_R = 8 };

static bool has_word(const char *s, const char *t) {
    u32 n = (u32)kstrlen(t);
    while (*s) {
        while (*s == ' ') s++;
        u32 k = 0;
        while (s[k] && s[k] != ' ') k++;
        if (k == n && !kstrncmp(s, t, n)) return true;
        s += k;
    }
    return false;
}
static bool val(L *l, u32 node, cw_prop_t pr, i32 row, cw_val *v) {
    i16 e = l->w->n[node].prop[pr];
    if (e < 0) return false;
    cw_eval(l->w, e, row, l->get, l->u, v);
    return true;
}
static i32 num(L *l, u32 node, cw_prop_t pr, i32 row, i32 def, i32 lo, i32 hi) {
    cw_val v;
    return val(l, node, pr, row, &v) && !(v.text && !v.s[0]) ? clamp(cw_num(&v), lo, hi) : def;
}
static u32 colour(L *l, u32 node, cw_prop_t pr, i32 row) {
    cw_val v;
    if (!val(l, node, pr, row, &v)) return CW_NONE;
    if (!v.text) return (u32)v.num & 0xFFFFFFu;                       /* not a colour: keeps the top byte free */
    if (v.s[0] != '#') return CW_NONE;
    u32 c = 0;
    for (u32 i = 1; i < 7; i++) {
        char h = v.s[i];
        u32 d = digit(h) ? (u32)(h - '0') : h >= 'a' && h <= 'f' ? (u32)(h - 'a' + 10) : h >= 'A' && h <= 'F' ? (u32)(h - 'A' + 10) : 99;
        if (d > 15) return CW_NONE;
        c = c << 4 | d;
    }
    return c;
}
static u16 store(L *l, const char *t) {
    cw_scene_t *s = l->s; u32 n = (u32)kstrlen(t) + 1;
    if (s->np + n > CW_ITEM_POOL) { s->full = true; return 0; }
    kmemcpy(s->pool + s->np, t, n); s->np += n;
    return (u16)(s->np - n);
}
static void sides(L *l, u32 node, u32 me, i32 row, i32 def_v, i32 def_h) {
    cw_val v, one; i32 n[4]; u32 k = 0;
    i32 *t = &l->x[me].pt, *r = &l->x[me].pr, *b = &l->x[me].pb, *lf = &l->x[me].pl;
    *t = *b = def_v; *r = *lf = def_h;
    if (!val(l, node, CP_PADDING, row, &v)) return;
    as_text(&v);
    for (const char *s = v.s; k < 4;) {
        while (*s == ' ') s++;
        if (!*s) break;
        cw_set_text(&one, s); n[k++] = clamp(cw_num(&one), 0, 512);
        while (*s && *s != ' ') s++;
    }
    if (k == 1) *t = *r = *b = *lf = n[0];
    else if (k == 2 || k == 3) { *t = *b = n[0]; *r = *lf = n[1]; }
    else if (k == 4) { *t = n[0]; *r = n[1]; *b = n[2]; *lf = n[3]; }
}
#define EACH_CHILD(s, i, k) for (u32 k = (i) + 1; k < (s)->n && (s)->it[k].parent >= (i16)(i); k++) if ((s)->it[k].parent == (i16)(i))

static void natural(L *l, u32 node, cw_item_t *t, i32 row, i32 inner, i32 *w, i32 *h) {
    cw_val v; const cw_node_t *N = &l->w->n[node];
    switch (N->kind) {
    case CK_TEXT: case CK_BUTTON:
        if (val(l, node, CP_VALUE, row, &v)) as_text(&v); else cw_set_text(&v, "");
        t->text = store(l, v.s);
        l->measure(l->u, v.s[0] ? v.s : " ", t->font, t->size, t->bold, t->wrap ? inner : 0, w, h);
        if (!v.s[0]) *w = 0;
        if (val(l, node, CP_ICON, row, &v) && v.s[0]) {
            i32 ic = t->size * 5 / 4;
            t->src = store(l, v.s); *w += ic + (*w ? 6 : 0);
            if (*h < ic) *h = ic;
        }
        break;
    case CK_INPUT:
        if (val(l, node, CP_PLACEHOLDER, row, &v)) { as_text(&v); t->text = store(l, v.s); }
        l->measure(l->u, "Ag", t->font, t->size, t->bold, 0, w, h);
        *w = 200; *h += 16;
        break;
    case CK_IMAGE:                                                    /* "@name" is an icon */
        if (val(l, node, CP_SRC, row, &v) && v.s[0]) t->src = store(l, v.s);
        else if (val(l, node, CP_ICON, row, &v) && v.s[0]) {
            char b[CW_STR + 1]; b[0] = '@';
            kstrncpy(b + 1, v.s, CW_STR - 1); b[CW_STR] = 0;
            t->src = store(l, b);
        }
        *w = *h = 48;
        break;
    case CK_PROGRESS: case CK_SLIDER:
        t->max = num(l, node, CP_MAX, row, 100, 1, 0x7FFFFFFF); t->num = num(l, node, CP_VALUE, row, 0, 0, t->max);
        *w = 120; *h = N->kind == CK_SLIDER ? 16 : 6;
        break;
    case CK_BARS: {
        char b[CW_BARS + 1]; i32 have = 0, want = num(l, node, CP_MAX, row, 32, 1, CW_BARS);
        const char *src = N->prop[CP_FOR] >= 0 ? l->w->pool + l->w->e[N->prop[CP_FOR]].str : "audio.spectrum";
        if (l->get(l->u, src, -1, "count", &v)) have = clamp(cw_num(&v), 0, 256);
        if (want > have) want = have;
        for (i32 i = 0; i < want; i++) {                              /* the highest of each group */
            i32 top = 0;
            for (i32 k = i * have / want; k < (i + 1) * have / want; k++)
                if (l->get(l->u, src, k, "", &v) && cw_num(&v) > top) top = cw_num(&v);
            b[i] = (char)(1 + clamp(top, 0, 100));
        }
        b[want] = 0; t->text = store(l, b); t->num = want;
        *w = t->ring == 1 ? 120 : 128; *h = t->ring == 1 ? 120 : 48;
        break; }
    default: break;
    }
}

/* Adds the element (and what is inside) with its natural size. avail: the width it can have. */
static void build(L *l, u32 node, i32 parent, i32 row, i32 avail) {
    cw_scene_t *s = l->s; const cw_node_t *N = &l->w->n[node]; cw_val v;
    if (val(l, node, CP_VISIBLE, row, &v) && !cw_true(&v)) return;
    if (s->n == CW_ITEMS) { s->full = true; return; }
    u32 me = s->n++;
    cw_item_t *t = &s->it[me];
    kmemset(t, 0, sizeof *t); kmemset(&l->x[me], 0, sizeof l->x[me]);
    t->node = (i16)node; t->parent = (i16)parent; t->row = (i16)row; t->kind = N->kind;
    t->size = num(l, node, CP_SIZE, row, 13, 6, 200);
    t->radius = num(l, node, CP_RADIUS, row, N->kind == CK_BUTTON || N->kind == CK_INPUT ? 8 : 0, 0, 999);
    t->opacity = num(l, node, CP_OPACITY, row, 100, 0, 100);
    t->color = colour(l, node, CP_COLOR, row); t->back = colour(l, node, CP_BACKGROUND, row);
    t->border = colour(l, node, CP_BORDER, row); t->track = colour(l, node, CP_TRACK, row);
    if (val(l, node, CP_FONT, row, &v)) t->font = has_word(v.s, "mono") || has_word(v.s, "Mono") ? CW_FONT_MONO : has_word(v.s, "display") ? CW_FONT_DISPLAY : CW_FONT_UI;
    if (val(l, node, CP_WEIGHT, row, &v)) t->bold = same(v.s, "bold") || cw_num(&v) >= 600;
    if (val(l, node, CP_ALIGN, row, &v)) t->align = same(v.s, "center") ? CW_CENTER : same(v.s, "end") || same(v.s, "right") ? CW_END : same(v.s, "fill") ? CW_FILL : CW_START;
    if (val(l, node, CP_WRAP, row, &v)) t->wrap = cw_true(&v);
    if (val(l, node, CP_SHAPE, row, &v)) t->ring = same(v.s, "ring") ? 1 : same(v.s, "row") ? 2 : 0;
    if (me && val(l, node, CP_ANCHOR, row, &v)) {
        l->x[me].anchored = true;
        l->x[me].at = (u8)((has_word(v.s, "top") ? AT_T : 0) | (has_word(v.s, "bottom") ? AT_B : 0) | (has_word(v.s, "left") ? AT_L : 0) | (has_word(v.s, "right") ? AT_R : 0));
    }
    i32 gw = num(l, node, CP_WIDTH, row, -1, 0, 4096), gh = num(l, node, CP_HEIGHT, row, -1, 0, 4096);
    l->x[me].fw = gw >= 0; l->x[me].fh = gh >= 0;
    l->x[me].gap = num(l, node, CP_GAP, row, 0, 0, 512); l->x[me].grow = num(l, node, CP_GROW, row, 0, 0, 100);
    sides(l, node, me, row, N->kind == CK_BUTTON ? 8 : 0, N->kind == CK_BUTTON ? 14 : N->kind == CK_INPUT ? 10 : 0);
    i32 pw = l->x[me].pl + l->x[me].pr, ph = l->x[me].pt + l->x[me].pb, w = 0, h = 0;
    i32 inner = (gw >= 0 ? gw : avail) - pw;
    if (inner < 0) inner = 0;

    natural(l, node, t, row, inner, &w, &h);
    if (container(N->kind)) {
        u32 kids = 0; i32 rows = 1; bool across = N->kind == CK_ROW || (N->kind == CK_LIST && t->ring == 2);
        if (N->kind == CK_LIST) {
            rows = l->get(l->u, l->w->pool + l->w->e[N->prop[CP_FOR]].str, -1, "count", &v) ? cw_num(&v) : 0;
            rows = clamp(rows, 0, num(l, node, CP_MAX, row, CW_ROWS, 0, CW_ROWS));
        }
        for (i32 r = 0; r < rows; r++)
            for (i16 c = N->child; c >= 0; c = l->w->n[c].next) build(l, (u32)c, (i32)me, N->kind == CK_LIST ? r : row, inner);
        EACH_CHILD(s, me, k) {
            i32 kw = s->it[k].w, kh = s->it[k].h;
            kids++;
            if (N->kind != CK_STACK && across) w += kw; else if (kw > w) w = kw;
            if (N->kind != CK_STACK && !across) h += kh; else if (kh > h) h = kh;
        }
        if (kids && N->kind != CK_STACK) *(across ? &w : &h) += (i32)(kids - 1) * l->x[me].gap;
    }
    t->w = gw >= 0 ? gw : clamp((i64)w + pw, 0, 4096);
    t->h = gh >= 0 ? gh : clamp((i64)h + ph, 0, 4096);
}

/* Takes the room it is given without asking for it. */
static bool stretches(const cw_item_t *t) {
    return container(t->kind) || t->kind == CK_RECT || t->kind == CK_PROGRESS || t->kind == CK_SLIDER || t->kind == CK_INPUT || (t->kind == CK_BARS && t->ring != 1);
}
static i32 aligned(u8 how, i32 room, i32 size) { return how == CW_CENTER ? (room - size) / 2 : how == CW_END ? room - size : 0; }

static void place(L *l, u32 me, i32 x, i32 y, i32 w, i32 h) {
    cw_scene_t *s = l->s; cw_item_t *t = &s->it[me];
    t->x = x; t->y = y; t->w = w < 0 ? 0 : w; t->h = h < 0 ? 0 : h;
    if (!container(t->kind)) return;
    i32 ix = x + l->x[me].pl, iy = y + l->x[me].pt, iw = t->w - l->x[me].pl - l->x[me].pr, ih = t->h - l->x[me].pt - l->x[me].pb;
    if (iw < 0) iw = 0;
    if (ih < 0) ih = 0;
    if (t->kind == CK_STACK) {
        EACH_CHILD(s, me, k) {
            cw_item_t *c = &s->it[k]; i32 cw = c->w, ch = c->h; u8 a = l->x[k].at; bool mid = l->x[k].anchored;
            if (!mid && stretches(c)) {
                if (!l->x[k].fw) cw = iw;
                if (!l->x[k].fh && (container(c->kind) || c->kind == CK_RECT)) ch = ih;
            }
            if (cw > iw) cw = iw;
            if (ch > ih) ch = ih;
            i32 dx = a & AT_L ? 0 : a & AT_R ? iw - cw : mid ? (iw - cw) / 2 : aligned(container(c->kind) ? CW_START : c->align, iw, cw);
            i32 dy = a & AT_T ? 0 : a & AT_B ? ih - ch : mid ? (ih - ch) / 2 : 0;
            place(l, k, ix + dx, iy + dy, cw, ch);
        }
        return;
    }
    bool across = t->kind == CK_ROW || (t->kind == CK_LIST && t->ring == 2);
    i32 room = across ? iw : ih, cross = across ? ih : iw, grow = 0, pos = 0, kids = 0, g = 0;
    i64 used = 0, given = 0;
    EACH_CHILD(s, me, k) { used += across ? s->it[k].w : s->it[k].h; grow += l->x[k].grow; kids++; }
    if (kids) used += (i64)(kids - 1) * l->x[me].gap;
    i64 spare = room > used ? room - used : 0;
    EACH_CHILD(s, me, k) {
        cw_item_t *c = &s->it[k]; i32 len = across ? c->w : c->h, wide = across ? c->h : c->w;
        if (l->x[k].grow) { g += l->x[k].grow; i64 upto = spare * g / grow; len += (i32)(upto - given); given = upto; }
        if (len > room - pos) len = room > pos ? room - pos : 0;
        u8 how = l->w->n[c->node].prop[CP_ALIGN] >= 0 && !container(c->kind) ? c->align : t->align;
        bool fixed = across ? l->x[k].fh : l->x[k].fw;
        if (!fixed && (how == CW_FILL || (!across && how == CW_START && stretches(c)))) wide = cross;
        if (wide > cross) wide = cross;
        i32 off = aligned(how, cross, wide);
        if (across) place(l, k, ix + pos, iy + off, len, wide); else place(l, k, ix + off, iy + pos, wide, len);
        pos += len + l->x[me].gap;
    }
}

void cw_layout(const cw_t *w, cw_scene_t *s, i32 max_w, i32 max_h, cw_get_fn get, cw_measure_fn measure, void *u) {
    static L l;
    s->n = 0; s->w = s->h = 0; s->full = false; s->np = 1; s->pool[0] = 0;       /* text 0 is "" */
    l.w = w; l.s = s; l.get = get; l.measure = measure; l.u = u;
    if (!w->nn) return;
    build(&l, 0, -1, -1, max_w);
    if (!s->n) return;
    s->w = s->it[0].w < max_w ? s->it[0].w : max_w;
    s->h = s->it[0].h < max_h ? s->it[0].h : max_h;
    place(&l, 0, 0, 0, s->w, s->h);
}

static bool alike(const cw_scene_t *a, const cw_scene_t *b, u32 i) {
    const cw_item_t *p = &a->it[i], *q = &b->it[i];
    return p->node == q->node && p->row == q->row && p->x == q->x && p->y == q->y && p->w == q->w && p->h == q->h && p->size == q->size &&
           p->num == q->num && p->max == q->max && p->radius == q->radius && p->opacity == q->opacity && p->color == q->color && p->back == q->back &&
           p->border == q->border && p->track == q->track && p->font == q->font && p->bold == q->bold && p->align == q->align && p->wrap == q->wrap &&
           p->ring == q->ring && same(a->pool + p->text, b->pool + q->text) && same(a->pool + p->src, b->pool + q->src);
}
bool cw_diff(const cw_scene_t *a, const cw_scene_t *b, i32 *x, i32 *y, i32 *w, i32 *h) {
    i32 x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    if (a->n != b->n || a->w != b->w || a->h != b->h) { x0 = y0 = 0; x1 = a->w > b->w ? a->w : b->w; y1 = a->h > b->h ? a->h : b->h; }
    else for (u32 i = 0; i < a->n; i++) {
        if (alike(a, b, i)) continue;
        for (int k = 0; k < 2; k++) {
            const cw_item_t *t = k ? &b->it[i] : &a->it[i];
            if (t->x < x0) x0 = t->x;
            if (t->y < y0) y0 = t->y;
            if (t->x + t->w > x1) x1 = t->x + t->w;
            if (t->y + t->h > y1) y1 = t->y + t->h;
        }
    }
    if (x1 < 0) return false;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
    return true;
}

bool cw_has(const cw_t *w, int node, cw_prop_t ev) { return node >= 0 && (u32)node < w->nn && w->n[node].prop[ev] >= 0; }
int cw_hit(const cw_t *w, const cw_scene_t *s, i32 x, i32 y) {
    for (int i = (int)s->n - 1; i >= 0; i--) {
        const cw_item_t *t = &s->it[i];
        if (x < t->x || y < t->y || x >= t->x + t->w || y >= t->y + t->h) continue;
        if (t->kind == CK_SLIDER || t->kind == CK_INPUT || cw_has(w, t->node, CP_ON_CLICK)) return i;
    }
    return -1;
}
i32 cw_slider_at(const cw_item_t *t, i32 x) {
    i32 room = t->w - 16;
    if (room <= 0) return 0;
    return clamp(((i64)(x - t->x - 8) * t->max + room / 2) / room, 0, t->max);
}

bool cw_spent(cw_budget_t *b, u32 us) {
    if (b->paused) return false;
    if (us > b->worst) b->worst = us;
    b->strikes = us > CW_BUDGET_US ? b->strikes + 1 : 0;
    return b->paused = us > CW_LIMIT_US || b->strikes >= CW_STRIKES;
}

void cw_unblend(const u32 *k, const u32 *w, u32 *out, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (((k[i] ^ w[i]) & 0xFFFFFFu) == 0) { out[i] = k[i] | 0xFF000000u; continue; }      /* not a colour: the alpha byte */
        u32 a = 0, o = 0;
        for (u32 c = 0; c < 24; c += 8) {
            u32 v = (u32)(255 - clamp((i64)(w[i] >> c & 255) - (i64)(k[i] >> c & 255), 0, 255));
            if (v > a) a = v;
        }
        if (a) for (u32 c = 0; c < 24; c += 8) { u32 v = ((k[i] >> c & 255) * 255 + a / 2) / a; o |= (v > 255 ? 255 : v) << c; }
        out[i] = a << 24 | o;
    }
}

void cw_polar(i32 dx, i32 dy, u32 *angle, u32 *dist16) {
    static const u16 TURN[12] = { 8192, 4836, 2555, 1297, 651, 326, 163, 81, 41, 20, 10, 5 };     /* atan(2^-i), 65536 to a turn */
    u64 sq = ((u64)((i64)dx * dx) + (u64)((i64)dy * dy)) << 8, r = 0;
    for (u64 b = 1ull << 40; b; b >>= 2) { if (sq >= r + b) { sq -= r + b; r = (r >> 1) + b; } else r >>= 1; }
    *dist16 = (u32)r;
    /* x: up, y: to the right. Turned until y is nothing; the turns add up to the angle. */
    i64 x = -(i64)dy * 4096, y = (i64)dx * 4096; i32 a = 0;
    if (x < 0) { x = -x; y = -y; a = 32768; }
    for (u32 i = 0; i < 12; i++) {
        i64 px = x;
        if (y > 0) { x += y >> i; y -= px >> i; a += TURN[i]; }
        else if (y < 0) { x -= y >> i; y += px >> i; a -= TURN[i]; }
    }
    *angle = ((u32)(a + 8) >> 4) & 4095;
}
