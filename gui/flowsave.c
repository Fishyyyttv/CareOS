/* gui/flowsave.c -- session and Flow-layout text formats. See flowsave.h. */
#include "flowsave.h"

#define SESSION_MAGIC "careos-session "
#define LAYOUTS_MAGIC "careos-layouts 1"

/* ---- small text helpers (no ksprintf: the kernel's has no width/flags) ---- */
static bool put_c(char *out, u32 cap, u32 *n, char c) {
    if (*n + 1 >= cap) return false;
    out[(*n)++] = c;
    return true;
}
static bool put_s(char *out, u32 cap, u32 *n, const char *s) {
    for (; *s; s++) if (!put_c(out, cap, n, *s)) return false;
    return true;
}
static bool put_i(char *out, u32 cap, u32 *n, i32 v) {
    char t[12]; u32 k = 0;
    u32 u = v < 0 ? (u32)(-(i64)v) : (u32)v;
    do { t[k++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0 && !put_c(out, cap, n, '-')) return false;
    while (k) if (!put_c(out, cap, n, t[--k])) return false;
    return true;
}
/* A field that must stay on one line and not contain the separator. */
static bool put_field(char *out, u32 cap, u32 *n, const char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 32 || c == 127) continue;
        if (!put_c(out, cap, n, (char)c)) return false;
    }
    return true;
}

/* Reads an integer; *p moves past it. Bounded to +-1e6. */
static bool get_i(const char **p, const char *end, i32 *out) {
    const char *s = *p;
    bool neg = s < end && *s == '-';
    if (neg) s++;
    if (s >= end || *s < '0' || *s > '9') return false;
    i32 v = 0;
    while (s < end && *s >= '0' && *s <= '9') { if (v > 1000000) return false; v = v * 10 + (*s - '0'); s++; }
    *p = s;
    *out = neg ? -v : v;
    return true;
}

static void copy_bounded(char *dst, u32 cap, const char *s, const char *end) {
    u32 k = 0;
    for (; s < end && k + 1 < cap; s++) if ((unsigned char)*s >= 32 && *s != 127) dst[k++] = *s;
    dst[k] = 0;
}

/* ---- one window line --------------------------------------------------- */
u32 fsv_win_format(const fsv_win_t *w, char *out, u32 cap) {
    u32 n = 0;
    bool ok = put_i(out, cap, &n, w->app) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->flow) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->x) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->y) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->w) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->h) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->flags) && put_c(out, cap, &n, ' ') &&
              put_i(out, cap, &n, w->snap) && put_c(out, cap, &n, '\t') &&
              put_field(out, cap, &n, w->title) && put_c(out, cap, &n, '\t') &&
              put_field(out, cap, &n, w->doc);
    if (!ok) { if (cap) out[0] = 0; return 0; }
    out[n] = 0;
    return n;
}

bool fsv_win_parse(fsv_win_t *w, const char *line, u32 len, bool v1) {
    const char *p = line, *end = line + len;
    i32 v[8];
    u32 need = v1 ? 7 : 8;
    kmemset(w, 0, sizeof *w);
    for (u32 i = 0; i < need; i++) {
        if (!get_i(&p, end, &v[i])) return false;
        if (i + 1 < need) { if (p >= end || *p != ' ') return false; p++; }
    }
    if (v1) {                                       /* "... flags title[\tdoc]" */
        if (p >= end || *p != ' ') return false;
        p++;
    } else {                                        /* later versions may add integers: skip them */
        while (p < end && *p == ' ') {
            p++;
            i32 skip;
            if (!get_i(&p, end, &skip)) return false;
        }
        if (p >= end || *p != '\t') return false;
        p++;
    }
    if (v[0] <= 0 || v[0] > 65535 || v[1] < 0 || v[1] > 63) return false;
    if (v[4] < 64 || v[5] < 48 || v[4] > 16384 || v[5] > 16384) return false;
    if (v[2] < -FSV_FAR || v[2] > FSV_FAR || v[3] < -FSV_FAR || v[3] > FSV_FAR) return false;
    w->app = (u16)v[0]; w->flow = (u8)v[1];
    w->x = v[2]; w->y = v[3]; w->w = v[4]; w->h = v[5];
    w->flags = (u8)(v[6] & 7);
    w->snap = v1 ? 0 : (u8)(v[7] >= 0 && v[7] < 10 ? v[7] : 0);
    const char *t = p;
    while (p < end && *p != '\t') p++;
    copy_bounded(w->title, sizeof w->title, t, p);
    if (p < end) copy_bounded(w->doc, sizeof w->doc, p + 1, end);
    return true;
}

/* ---- session ----------------------------------------------------------- */
u32 fsv_session_format(const fsv_session_t *s, char *out, u32 cap) {
    u32 n = 0;
    if (!put_s(out, cap, &n, SESSION_MAGIC) || !put_c(out, cap, &n, '2') || !put_c(out, cap, &n, ' ') ||
        !put_i(out, cap, &n, (i32)s->cur) || !put_c(out, cap, &n, '\n')) { if (cap) out[0] = 0; return 0; }
    for (u32 i = 0; i < FSV_FLOWS; i++) {
        const fsv_view_t *v = &s->view[i]; u32 mark = n;
        if (!v->set) continue;
        if (!put_s(out, cap, &n, "view ") || !put_i(out, cap, &n, (i32)i) || !put_c(out, cap, &n, ' ') || !put_i(out, cap, &n, v->x) || !put_c(out, cap, &n, ' ') ||
            !put_i(out, cap, &n, v->y) || !put_c(out, cap, &n, ' ') || !put_i(out, cap, &n, (i32)v->zoom) || !put_c(out, cap, &n, '\n')) { n = mark; break; }
    }
    for (u32 i = 0; i < s->n && i < FSV_WIN_MAX; i++) {
        char line[FSV_LINE_MAX];
        u32 l = fsv_win_format(&s->win[i], line, sizeof line);
        if (!l || n + l + 2 > cap) break;
        kmemcpy(out + n, line, l); n += l;
        out[n++] = '\n';
    }
    out[n] = 0;
    return n;
}

/* Calls fn(line, len, ctx) for each line of text; strips CR. */
typedef void (*line_fn)(const char *line, u32 len, void *ctx);
static void each_line(const char *text, u32 len, line_fn fn, void *ctx) {
    u32 i = 0;
    while (i < len) {
        u32 s = i;
        while (i < len && text[i] != '\n') i++;
        u32 e = i;
        while (e > s && text[e - 1] == '\r') e--;
        fn(text + s, e - s, ctx);
        i++;
    }
}

typedef struct { fsv_session_t *s; bool v1; bool head; bool ok; } sess_ctx_t;
static void view_line(fsv_session_t *s, const char *p, const char *end) {
    i32 v[4];
    for (u32 i = 0; i < 4; i++) { while (p < end && *p == ' ') p++; if (!get_i(&p, end, &v[i])) return; }
    if (v[0] < 0 || v[0] >= FSV_FLOWS || v[1] < -FSV_FAR || v[1] > FSV_FAR || v[2] < -FSV_FAR || v[2] > FSV_FAR || v[3] < 1024 || v[3] > 1 << 20) return;
    s->view[v[0]] = (fsv_view_t){ true, v[1], v[2], (u32)v[3] };
}
static void sess_line(const char *line, u32 len, void *vc) {
    sess_ctx_t *c = vc;
    if (!c->head) {
        c->head = true;
        u32 ml = (u32)kstrlen(SESSION_MAGIC);
        if (len <= ml || kstrncmp(line, SESSION_MAGIC, ml) != 0) return;
        const char *p = line + ml, *end = line + len;
        i32 ver, cur;
        if (!get_i(&p, end, &ver) || ver < 1 || p >= end || *p != ' ') return;
        p++;
        if (!get_i(&p, end, &cur) || cur < 0 || cur > 63 || p != end) return;
        c->v1 = ver == 1;
        c->s->cur = (u32)cur;
        c->ok = true;
        return;
    }
    if (c->ok && len > 5 && !kstrncmp(line, "view ", 5)) { view_line(c->s, line + 5, line + len); return; }
    if (!c->ok || !len || c->s->n >= FSV_WIN_MAX) return;
    if (fsv_win_parse(&c->s->win[c->s->n], line, len, c->v1)) c->s->n++;
}

bool fsv_session_parse(fsv_session_t *s, const char *text, u32 len) {
    kmemset(s, 0, sizeof *s);
    sess_ctx_t c = { s, false, false, false };
    each_line(text, len, sess_line, &c);
    if (!c.ok) kmemset(s, 0, sizeof *s);
    return c.ok;
}

/* ---- layouts ----------------------------------------------------------- */
u32 fsv_layouts_format(const fsv_layouts_t *L, char *out, u32 cap) {
    u32 n = 0;
    if (!put_s(out, cap, &n, LAYOUTS_MAGIC) || !put_c(out, cap, &n, '\n')) { if (cap) out[0] = 0; return 0; }
    for (u32 k = 0; k < L->n && k < FSV_LAYOUT_MAX; k++) {
        const fsv_layout_t *l = &L->l[k];
        u32 mark = n;
        if (!put_c(out, cap, &n, '[') || !put_field(out, cap, &n, l->name) || !put_c(out, cap, &n, ']') ||
            !put_c(out, cap, &n, '\n')) { n = mark; break; }
        for (u32 i = 0; i < l->n && i < FSV_LAYOUT_WIN; i++) {
            char line[FSV_LINE_MAX];
            u32 ll = fsv_win_format(&l->win[i], line, sizeof line);
            if (!ll || n + ll + 2 > cap) break;
            kmemcpy(out + n, line, ll); n += ll;
            out[n++] = '\n';
        }
    }
    out[n] = 0;
    return n;
}

typedef struct { fsv_layouts_t *L; bool head; bool ok; fsv_layout_t *cur; } lay_ctx_t;
static void lay_line(const char *line, u32 len, void *vc) {
    lay_ctx_t *c = vc;
    if (!c->head) {
        c->head = true;
        u32 ml = (u32)kstrlen(LAYOUTS_MAGIC);
        c->ok = len == ml && kstrncmp(line, LAYOUTS_MAGIC, ml) == 0;
        return;
    }
    if (!c->ok || !len) return;
    if (line[0] == '[') {
        c->cur = NULL;
        if (len < 3 || line[len - 1] != ']' || c->L->n >= FSV_LAYOUT_MAX) return;
        char name[FSV_NAME_MAX];
        copy_bounded(name, sizeof name, line + 1, line + len - 1);
        if (!name[0] || fsv_layout_find(c->L, name)) return;    /* a duplicate name: the first one wins */
        fsv_layout_t *l = &c->L->l[c->L->n++];
        kmemset(l, 0, sizeof *l);
        kmemcpy(l->name, name, sizeof name);
        c->cur = l;
        return;
    }
    if (!c->cur || c->cur->n >= FSV_LAYOUT_WIN) return;
    if (fsv_win_parse(&c->cur->win[c->cur->n], line, len, false)) { c->cur->win[c->cur->n].flow = 0; c->cur->n++; }
}

void fsv_layouts_parse(fsv_layouts_t *L, const char *text, u32 len) {
    kmemset(L, 0, sizeof *L);
    lay_ctx_t c = { L, false, false, NULL };
    each_line(text, len, lay_line, &c);
    if (!c.ok) kmemset(L, 0, sizeof *L);
}

static bool name_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return false;
    }
    return *a == *b;
}

fsv_layout_t *fsv_layout_find(fsv_layouts_t *L, const char *name) {
    if (!name || !name[0]) return NULL;
    for (u32 i = 0; i < L->n; i++) if (name_eq(L->l[i].name, name)) return &L->l[i];
    return NULL;
}

fsv_layout_t *fsv_layout_put(fsv_layouts_t *L, const char *name) {
    if (!name || !name[0]) return NULL;
    fsv_layout_t *l = fsv_layout_find(L, name);
    if (!l) {
        if (L->n >= FSV_LAYOUT_MAX) {                  /* full: the oldest saved one goes */
            for (u32 i = 0; i + 1 < L->n; i++) L->l[i] = L->l[i + 1];
            L->n--;
        }
        l = &L->l[L->n++];
    }
    kmemset(l, 0, sizeof *l);
    copy_bounded(l->name, sizeof l->name, name, name + kstrlen(name));
    return l;
}

bool fsv_layout_remove(fsv_layouts_t *L, const char *name) {
    fsv_layout_t *l = fsv_layout_find(L, name);
    if (!l) return false;
    u32 i = (u32)(l - L->l);
    for (; i + 1 < L->n; i++) L->l[i] = L->l[i + 1];
    L->n--;
    return true;
}

bool fsv_layout_rename(fsv_layouts_t *L, const char *from, const char *to) {
    fsv_layout_t *l = fsv_layout_find(L, from);
    if (!l || !to || !to[0]) return false;
    fsv_layout_t *other = fsv_layout_find(L, to);
    if (other && other != l) {                       /* renaming onto another layout's name replaces it */
        fsv_layout_remove(L, to);
        l = fsv_layout_find(L, from);
    }
    copy_bounded(l->name, sizeof l->name, to, to + kstrlen(to));
    return true;
}

static bool str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

void fsv_match(const fsv_layout_t *l, const u16 *have, const char *const *have_doc, u32 nhave, int *assign) {
    bool used[FSV_WIN_MAX] = { false };
    if (nhave > FSV_WIN_MAX) nhave = FSV_WIN_MAX;
    for (u32 i = 0; i < l->n; i++) assign[i] = -1;
    /* Pass 1: same app and same document. Pass 2: same app. */
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < l->n; i++) {
            if (assign[i] >= 0) continue;
            const fsv_win_t *w = &l->win[i];
            for (u32 k = 0; k < nhave; k++) {
                if (used[k] || have[k] != w->app) continue;
                if (pass == 0 && !(w->doc[0] && have_doc && have_doc[k] && str_eq(have_doc[k], w->doc))) continue;
                used[k] = true; assign[i] = (int)k;
                break;
            }
        }
}
