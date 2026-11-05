/* kernel/carevm.c -- Care v2 language core (pure; host-tested). See carevm.h. */
#include "carevm.h"

#define SRC_MAX        (256u * 1024u)
#define STR_MAX        (1u << 20)
#define DEF_STEPS      5000000u
#define DEF_BYTES      (4u << 20)
#define MAX_LIST       200000u
#define MAX_NATIVES    96
#define LIVE_MAX       (24u << 20)   /* bytes a script may keep alive between calls */
#define EVAL_DEPTH_MAX 1200          /* nested expression evaluation: keeps long a+b+c+... off the C stack */
#define MAX_FUNCS      128
#define ERR_MAX        120

/* ---- small helpers (no libc beyond pure.h) ------------------------------ */
static bool mem_eq(const char *a, const char *b, u32 n) { for (u32 i = 0; i < n; i++) if (a[i] != b[i]) return false; return true; }
static u32  cstr_len(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool cstr_eq(const char *a, const char *b) { u32 i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }

/* ---- objects ------------------------------------------------------------- */
enum { O_STR = 1, O_LIST, O_MAP };
struct cv_obj {
    u8 kind, mark;
    cv_obj *next;
    u32 len, cap;          /* str: len bytes; list: items; map: pairs */
    char *s;               /* strings: points just past the header */
    cv_val *items;         /* list: items; map: items[2*i]=key, items[2*i+1]=value */
};

/* ---- AST ------------------------------------------------------------------ */
enum {
    N_NUM = 1, N_STR, N_NIL, N_TRUE, N_FALSE, N_VAR, N_LIST, N_MAP, N_PAIR, N_UN, N_BIN, N_AND, N_OR,
    N_CALL, N_INDEX, N_FIELD,
    N_VARDECL, N_ASSIGN, N_EXPR, N_PRINT, N_IF, N_WHILE, N_FOR, N_BREAK, N_CONTINUE, N_RETURN, N_FUNC, N_BLOCK
};
enum { OP_ADD = 1, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE, OP_NEG, OP_NOT };

typedef struct node {
    u8 k; u16 line; i32 ival; const char *s; u32 slen;
    struct node *a, *b, *c, *next;
} node;

typedef struct arena_chunk { struct arena_chunk *next; u32 used, cap; } arena_chunk;

typedef struct { const char *name; cv_val v; } var_t;
typedef struct frame { var_t *vars; u32 n, cap; struct frame *prev; } frame;
typedef struct { const char *name; const char *sig; cv_native_fn fn; } native_t;
typedef struct { const char *name; node *def; } func_t;

typedef enum { X_OK = 0, X_BRK, X_CNT, X_RET } xr_t;

struct cv_vm {
    void *host;
    arena_chunk *arena;
    const char **ids; u32 nids, idcap;
    node *program;                       /* N_BLOCK of top-level statements */
    native_t natives[MAX_NATIVES]; u32 nnatives;
    func_t funcs[MAX_FUNCS]; u32 nfuncs;
    frame *globals, *cur; u32 depth;
    cv_obj *objs; u32 live_bytes, call_bytes, byte_limit;
    u32 steps, step_limit, edepth;
    bool failed; char err[ERR_MAX]; u32 err_line;
    cv_val ret;
    void (*sink)(void *, const char *, u32); void *sink_user;
    u32 rng;
};

/* ---- errors ---------------------------------------------------------------- */
static void set_err(cv_vm *vm, u32 line, const char *a, const char *b) {
    if (vm->failed) return;
    vm->failed = true; vm->err_line = line;
    u32 n = 0;
    while (a && a[n] && n < ERR_MAX - 1) { vm->err[n] = a[n]; n++; }
    for (u32 i = 0; b && b[i] && n < ERR_MAX - 1; i++) vm->err[n++] = b[i];
    vm->err[n] = 0;
}
bool cv_fail(cv_vm *vm, const char *msg) { set_err(vm, 0, msg, 0); return false; }
const char *cv_error(cv_vm *vm) { return vm->failed ? vm->err : ""; }
u32 cv_error_line(cv_vm *vm) { return vm->failed ? vm->err_line : 0; }

/* ---- values ---------------------------------------------------------------- */
cv_val cv_nil(void) { cv_val v; v.t = CV_NIL; v.i = 0; v.o = 0; return v; }
cv_val cv_int(i32 i) { cv_val v; v.t = CV_INT; v.i = i; v.o = 0; return v; }
const char *cv_cstr(cv_val v) { return v.t == CV_STR ? v.o->s : ""; }
u32 cv_strlen(cv_val v) { return v.t == CV_STR ? v.o->len : 0; }
bool cv_truthy(cv_val v) {
    switch (v.t) {
    case CV_INT: return v.i != 0;
    case CV_STR: return v.o->len != 0;
    case CV_LIST: case CV_MAP: return v.o->len != 0;
    default: return false;
    }
}

static bool charge(cv_vm *vm, u32 bytes) {
    if (vm->call_bytes + bytes > vm->byte_limit || vm->live_bytes + bytes > LIVE_MAX) { set_err(vm, 0, "out of memory", 0); return false; }
    vm->call_bytes += bytes; vm->live_bytes += bytes;
    return true;
}
static cv_obj *obj_new(cv_vm *vm, u8 kind, u32 extra) {
    if (!charge(vm, (u32)sizeof(cv_obj) + extra)) return 0;
    cv_obj *o = (cv_obj *)kmalloc(sizeof(cv_obj) + extra);
    if (!o) { set_err(vm, 0, "out of memory", 0); return 0; }
    kmemset(o, 0, sizeof *o);
    o->kind = kind; o->next = vm->objs; vm->objs = o;
    return o;
}
cv_val cv_str(cv_vm *vm, const char *s, u32 len) {
    if (len > STR_MAX) { set_err(vm, 0, "string too long", 0); return cv_nil(); }
    cv_obj *o = obj_new(vm, O_STR, len + 1);
    if (!o) return cv_nil();
    o->s = (char *)(o + 1); o->len = len;
    if (len) kmemcpy(o->s, s, len);
    o->s[len] = 0;
    cv_val v; v.t = CV_STR; v.i = 0; v.o = o; return v;
}
static bool grow(cv_vm *vm, cv_obj *o, u32 stride) {    /* stride: values per element (1 list, 2 map) */
    if (o->len < o->cap) return true;
    u32 ncap = o->cap ? o->cap * 2 : 4;
    if (ncap > MAX_LIST) { set_err(vm, 0, "list too large", 0); return false; }
    if (!charge(vm, (ncap - o->cap) * stride * (u32)sizeof(cv_val))) return false;
    cv_val *n = (cv_val *)kmalloc(ncap * stride * sizeof(cv_val));
    if (!n) { set_err(vm, 0, "out of memory", 0); return false; }
    if (o->len) kmemcpy(n, o->items, o->len * stride * sizeof(cv_val));
    if (o->items) kfree(o->items);
    o->items = n; o->cap = ncap;
    return true;
}
static cv_val list_new(cv_vm *vm) {
    cv_obj *o = obj_new(vm, O_LIST, 0);
    cv_val v; v.t = o ? CV_LIST : CV_NIL; v.i = 0; v.o = o; return v;
}
static cv_val map_new(cv_vm *vm) {
    cv_obj *o = obj_new(vm, O_MAP, 0);
    cv_val v; v.t = o ? CV_MAP : CV_NIL; v.i = 0; v.o = o; return v;
}
static bool list_push(cv_vm *vm, cv_val l, cv_val x) {
    if (!grow(vm, l.o, 1)) return false;
    l.o->items[l.o->len++] = x; return true;
}
static i32 map_find(cv_val m, const char *k, u32 klen) {
    for (u32 i = 0; i < m.o->len; i++) {
        cv_val key = m.o->items[2 * i];
        if (key.o->len == klen && mem_eq(key.o->s, k, klen)) return (i32)i;
    }
    return -1;
}
static bool map_set(cv_vm *vm, cv_val m, cv_val key, cv_val v) {
    i32 at = map_find(m, key.o->s, key.o->len);
    if (at >= 0) { m.o->items[2 * at + 1] = v; return true; }
    if (!grow(vm, m.o, 2)) return false;
    m.o->items[2 * m.o->len] = key; m.o->items[2 * m.o->len + 1] = v; m.o->len++;
    return true;
}

/* ---- string builder --------------------------------------------------------- */
typedef struct { cv_vm *vm; char *p; u32 len, cap; bool bad; } sb_t;
static void sb_init(sb_t *b, cv_vm *vm) { b->vm = vm; b->p = 0; b->len = b->cap = 0; b->bad = false; }
static void sb_add(sb_t *b, const char *s, u32 n) {
    if (b->bad) return;
    if (b->len + n + 1 > STR_MAX) { set_err(b->vm, 0, "string too long", 0); b->bad = true; return; }
    if (b->len + n + 1 > b->cap) {
        u32 nc = b->cap ? b->cap : 64; while (nc < b->len + n + 1) nc *= 2;
        char *np = (char *)kmalloc(nc);
        if (!np) { set_err(b->vm, 0, "out of memory", 0); b->bad = true; return; }
        if (b->len) kmemcpy(np, b->p, b->len);
        if (b->p) kfree(b->p);
        b->p = np; b->cap = nc;
    }
    if (n) kmemcpy(b->p + b->len, s, n);
    b->len += n; b->p[b->len] = 0;
}
static void sb_cs(sb_t *b, const char *s) { sb_add(b, s, cstr_len(s)); }
static void sb_int(sb_t *b, i32 v) {
    char t[16]; u32 n = 0; u32 u = v < 0 ? 0u - (u32)v : (u32)v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) t[n++] = '-';
    char r[16]; for (u32 i = 0; i < n; i++) r[i] = t[n - 1 - i];
    sb_add(b, r, n);
}
static void sb_free(sb_t *b) { if (b->p) kfree(b->p); b->p = 0; }

static void fmt_val(sb_t *b, cv_val v, u32 depth, bool quote) {
    switch (v.t) {
    case CV_NIL: sb_cs(b, "nil"); break;
    case CV_INT: sb_int(b, v.i); break;
    case CV_STR:
        if (quote) sb_cs(b, "\"");
        sb_add(b, v.o->s, v.o->len);
        if (quote) sb_cs(b, "\"");
        break;
    case CV_LIST:
        if (depth > 6) { sb_cs(b, "[...]"); break; }
        sb_cs(b, "[");
        for (u32 i = 0; i < v.o->len && !b->bad; i++) { if (i) sb_cs(b, ", "); fmt_val(b, v.o->items[i], depth + 1, true); }
        sb_cs(b, "]");
        break;
    case CV_MAP:
        if (depth > 6) { sb_cs(b, "{...}"); break; }
        sb_cs(b, "{");
        for (u32 i = 0; i < v.o->len && !b->bad; i++) {
            if (i) sb_cs(b, ", ");
            sb_add(b, v.o->items[2 * i].o->s, v.o->items[2 * i].o->len); sb_cs(b, ": ");
            fmt_val(b, v.o->items[2 * i + 1], depth + 1, true);
        }
        sb_cs(b, "}");
        break;
    }
}

/* ---- arena + interning ---------------------------------------------------------- */
static void *arena_alloc(cv_vm *vm, u32 n) {
    n = (n + 7u) & ~7u;
    if (!vm->arena || vm->arena->used + n > vm->arena->cap) {
        u32 cap = n + (u32)sizeof(arena_chunk) > 16384u ? n + (u32)sizeof(arena_chunk) : 16384u;
        arena_chunk *c = (arena_chunk *)kmalloc(cap);
        if (!c) return 0;
        c->next = vm->arena; c->used = (u32)sizeof(arena_chunk); c->cap = cap; vm->arena = c;
    }
    void *p = (char *)vm->arena + vm->arena->used;
    vm->arena->used += n;
    return p;
}
static const char *intern(cv_vm *vm, const char *s, u32 n) {
    for (u32 i = 0; i < vm->nids; i++)
        if (cstr_len(vm->ids[i]) == n && mem_eq(vm->ids[i], s, n)) return vm->ids[i];
    char *c = (char *)arena_alloc(vm, n + 1);
    if (!c) return 0;
    kmemcpy(c, s, n); c[n] = 0;
    if (vm->nids == vm->idcap) {
        u32 nc = vm->idcap ? vm->idcap * 2 : 64;
        const char **ni = (const char **)kmalloc(nc * sizeof(char *));
        if (!ni) return 0;
        if (vm->nids) kmemcpy(ni, vm->ids, vm->nids * sizeof(char *));
        if (vm->ids) kfree(vm->ids);
        vm->ids = ni; vm->idcap = nc;
    }
    vm->ids[vm->nids++] = c;
    return c;
}

/* ---- lexer --------------------------------------------------------------------------- */
enum {
    T_EOF = 0, T_NUM, T_STR, T_ID,
    T_LP, T_RP, T_LB, T_RB, T_LC, T_RC, T_COMMA, T_SEMI, T_COLON, T_DOT,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PCT, T_ASSIGN, T_EQ, T_NE, T_LT, T_GT, T_LE, T_GE,
    T_ANDAND, T_OROR, T_BANG, T_PLUSEQ, T_MINUSEQ, T_STAREQ, T_SLASHEQ,
    T_VAR, T_FUNC, T_IF, T_ELSE, T_WHILE, T_FOR, T_IN, T_RETURN, T_BREAK, T_CONTINUE, T_PRINT,
    T_TRUE, T_FALSE, T_NIL, T_BAD
};
typedef struct {
    cv_vm *vm; const char *src; u32 len, pos, line, depth;
    int t; i32 num; const char *s; u32 slen; u32 tline;
} parser_t;

static bool is_id0(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_dig(char c) { return c >= '0' && c <= '9'; }
static const struct { const char *w; int t; } KEYWORDS[] = {
    { "var", T_VAR }, { "let", T_VAR }, { "func", T_FUNC }, { "if", T_IF }, { "else", T_ELSE }, { "while", T_WHILE },
    { "for", T_FOR }, { "in", T_IN }, { "return", T_RETURN }, { "break", T_BREAK }, { "continue", T_CONTINUE },
    { "print", T_PRINT }, { "true", T_TRUE }, { "false", T_FALSE }, { "nil", T_NIL },
};

static void lex(parser_t *p) {
    for (;;) {
        while (p->pos < p->len && (p->src[p->pos] == ' ' || p->src[p->pos] == '\t' || p->src[p->pos] == '\r' || p->src[p->pos] == '\n')) {
            if (p->src[p->pos] == '\n') p->line++;
            p->pos++;
        }
        if (p->pos < p->len && (p->src[p->pos] == '#' || (p->src[p->pos] == '/' && p->pos + 1 < p->len && p->src[p->pos + 1] == '/'))) {
            while (p->pos < p->len && p->src[p->pos] != '\n') p->pos++;
            continue;
        }
        break;
    }
    p->tline = p->line;
    if (p->pos >= p->len) { p->t = T_EOF; return; }
    char c = p->src[p->pos];
    if (is_dig(c)) {
        u32 v = 0;
        if (c == '0' && p->pos + 1 < p->len && (p->src[p->pos + 1] == 'x' || p->src[p->pos + 1] == 'X')) {
            p->pos += 2;
            while (p->pos < p->len) {
                char h = p->src[p->pos]; u32 d;
                if (is_dig(h)) d = (u32)(h - '0'); else if (h >= 'a' && h <= 'f') d = (u32)(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') d = (u32)(h - 'A' + 10); else break;
                v = v * 16 + d; p->pos++;
            }
        } else {
            while (p->pos < p->len && is_dig(p->src[p->pos])) v = v * 10 + (u32)(p->src[p->pos++] - '0');
        }
        p->t = T_NUM; p->num = (i32)v; return;
    }
    if (c == '"') {
        u32 start = ++p->pos, raw = 0;
        while (p->pos < p->len && p->src[p->pos] != '"') { if (p->src[p->pos] == '\\') p->pos++; p->pos++; raw++; }
        if (p->pos >= p->len) { p->t = T_BAD; return; }
        char *out = (char *)arena_alloc(p->vm, raw + 1);
        if (!out) { p->t = T_BAD; return; }
        u32 n = 0;
        for (u32 i = start; i < p->pos; i++) {
            char ch = p->src[i];
            if (ch == '\\' && i + 1 < p->pos) {
                char e = p->src[++i];
                ch = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? 0 : e;
            } else if (ch == '\n') p->line++;
            out[n++] = ch;
        }
        out[n] = 0; p->pos++;
        p->t = T_STR; p->s = out; p->slen = n; return;
    }
    if (is_id0(c)) {
        u32 st = p->pos;
        while (p->pos < p->len && (is_id0(p->src[p->pos]) || is_dig(p->src[p->pos]))) p->pos++;
        u32 n = p->pos - st;
        for (u32 i = 0; i < sizeof KEYWORDS / sizeof KEYWORDS[0]; i++)
            if (cstr_len(KEYWORDS[i].w) == n && mem_eq(p->src + st, KEYWORDS[i].w, n)) { p->t = KEYWORDS[i].t; return; }
        p->s = intern(p->vm, p->src + st, n); p->slen = n;
        p->t = p->s ? T_ID : T_BAD; return;
    }
    p->pos++;
    char d = p->pos < p->len ? p->src[p->pos] : 0;
#define TWO(ch, tt2, tt1) if (d == (ch)) { p->pos++; p->t = (tt2); } else p->t = (tt1); return
    switch (c) {
    case '(': p->t = T_LP; return;  case ')': p->t = T_RP; return;
    case '[': p->t = T_LB; return;  case ']': p->t = T_RB; return;
    case '{': p->t = T_LC; return;  case '}': p->t = T_RC; return;
    case ',': p->t = T_COMMA; return; case ';': p->t = T_SEMI; return;
    case ':': p->t = T_COLON; return; case '.': p->t = T_DOT; return;
    case '%': p->t = T_PCT; return;
    case '+': TWO('=', T_PLUSEQ, T_PLUS);
    case '-': TWO('=', T_MINUSEQ, T_MINUS);
    case '*': TWO('=', T_STAREQ, T_STAR);
    case '/': TWO('=', T_SLASHEQ, T_SLASH);
    case '=': TWO('=', T_EQ, T_ASSIGN);
    case '!': TWO('=', T_NE, T_BANG);
    case '<': TWO('=', T_LE, T_LT);
    case '>': TWO('=', T_GE, T_GT);
    case '&': if (d == '&') { p->pos++; p->t = T_ANDAND; } else p->t = T_BAD; return;
    case '|': if (d == '|') { p->pos++; p->t = T_OROR; } else p->t = T_BAD; return;
    default: p->t = T_BAD; return;
    }
#undef TWO
}

/* ---- parser ---------------------------------------------------------------------------- */
static void perr(parser_t *p, const char *msg) { set_err(p->vm, p->tline, msg, 0); }
static node *mk(parser_t *p, u8 k) {
    node *n = (node *)arena_alloc(p->vm, sizeof(node));
    if (!n) { set_err(p->vm, p->tline, "out of memory", 0); return 0; }
    kmemset(n, 0, sizeof *n); n->k = k; n->line = (u16)(p->tline > 65535 ? 65535 : p->tline);
    return n;
}
static bool accept(parser_t *p, int t) { if (p->t == t) { lex(p); return true; } return false; }
static bool expect(parser_t *p, int t, const char *what) {
    if (p->t == t) { lex(p); return true; }
    perr(p, what); return false;
}
static node *parse_expr(parser_t *p);
static node *parse_block(parser_t *p);

static bool enter(parser_t *p) {
    if (++p->depth > CV_MAX_DEPTH) { perr(p, "nested too deeply"); return false; }
    return true;
}

static node *parse_args(parser_t *p, node *call) {      /* after '(' */
    node *head = 0, *tail = 0; u32 n = 0;
    while (p->t != T_RP && p->t != T_EOF && !p->vm->failed) {
        node *a = parse_expr(p); if (!a) return 0;
        if (tail) tail->next = a; else head = a;
        tail = a; n++;
        if (!accept(p, T_COMMA)) break;
    }
    if (!expect(p, T_RP, "expected ')'")) return 0;
    if (n > CV_MAX_ARGS) { perr(p, "too many arguments"); return 0; }
    call->b = head; call->ival = (i32)n;
    return call;
}

static node *parse_primary(parser_t *p) {
    node *n;
    switch (p->t) {
    case T_NUM: n = mk(p, N_NUM); if (!n) return 0; n->ival = p->num; lex(p); return n;
    case T_STR: n = mk(p, N_STR); if (!n) return 0; n->s = p->s; n->slen = p->slen; lex(p); return n;
    case T_TRUE: n = mk(p, N_TRUE); lex(p); return n;
    case T_FALSE: n = mk(p, N_FALSE); lex(p); return n;
    case T_NIL: n = mk(p, N_NIL); lex(p); return n;
    case T_ID: {
        const char *name = p->s; u32 nl = p->slen;
        n = mk(p, N_VAR); if (!n) return 0; n->s = name; n->slen = nl; lex(p);
        if (p->t == T_LP) { lex(p); n->k = N_CALL; return parse_args(p, n); }
        return n;
    }
    case T_LP: {
        if (!enter(p)) return 0;
        lex(p); n = parse_expr(p); if (!n) return 0;
        if (!expect(p, T_RP, "expected ')'")) return 0;
        p->depth--; return n;
    }
    case T_LB: {
        if (!enter(p)) return 0;
        n = mk(p, N_LIST); if (!n) return 0; lex(p);
        node *tail = 0;
        while (p->t != T_RB && p->t != T_EOF) {
            node *e = parse_expr(p); if (!e) return 0;
            if (tail) tail->next = e; else n->a = e;
            tail = e; n->ival++;
            if (!accept(p, T_COMMA)) break;
        }
        if (!expect(p, T_RB, "expected ']'")) return 0;
        p->depth--; return n;
    }
    case T_LC: {
        if (!enter(p)) return 0;
        n = mk(p, N_MAP); if (!n) return 0; lex(p);
        node *tail = 0;
        while (p->t != T_RC && p->t != T_EOF) {
            node *pair = mk(p, N_PAIR); if (!pair) return 0;
            if (p->t == T_ID) { node *k = mk(p, N_STR); if (!k) return 0; k->s = p->s; k->slen = p->slen; pair->a = k; lex(p); }
            else { pair->a = parse_expr(p); if (!pair->a) return 0; }
            if (!expect(p, T_COLON, "expected ':' in map")) return 0;
            pair->b = parse_expr(p); if (!pair->b) return 0;
            if (tail) tail->next = pair; else n->a = pair;
            tail = pair;
            if (!accept(p, T_COMMA)) break;
        }
        if (!expect(p, T_RC, "expected '}'")) return 0;
        p->depth--; return n;
    }
    default: perr(p, "unexpected token in expression"); return 0;
    }
}

static node *parse_postfix(parser_t *p) {
    node *e = parse_primary(p); if (!e) return 0;
    for (;;) {
        if (p->t == T_LB) {
            node *n = mk(p, N_INDEX); if (!n) return 0; lex(p);
            n->a = e; n->b = parse_expr(p); if (!n->b) return 0;
            if (!expect(p, T_RB, "expected ']'")) return 0;
            e = n;
        } else if (p->t == T_DOT) {
            lex(p);
            if (p->t != T_ID) { perr(p, "expected a name after '.'"); return 0; }
            node *n = mk(p, N_FIELD); if (!n) return 0;
            n->a = e; n->s = p->s; n->slen = p->slen; lex(p); e = n;
        } else break;
    }
    return e;
}

static node *parse_unary(parser_t *p) {
    if (p->t == T_MINUS || p->t == T_BANG) {
        if (!enter(p)) return 0;
        node *n = mk(p, N_UN); if (!n) return 0;
        n->ival = p->t == T_MINUS ? OP_NEG : OP_NOT; lex(p);
        n->a = parse_unary(p); if (!n->a) return 0;
        p->depth--; return n;
    }
    return parse_postfix(p);
}

static node *bin(parser_t *p, node *l, int op, node *r) {
    node *n = mk(p, N_BIN); if (!n || !l || !r) return 0;
    n->ival = op; n->a = l; n->b = r; return n;
}
static node *parse_mul(parser_t *p) {
    node *l = parse_unary(p);
    while (l && (p->t == T_STAR || p->t == T_SLASH || p->t == T_PCT)) {
        int op = p->t == T_STAR ? OP_MUL : p->t == T_SLASH ? OP_DIV : OP_MOD; lex(p);
        l = bin(p, l, op, parse_unary(p));
    }
    return l;
}
static node *parse_add(parser_t *p) {
    node *l = parse_mul(p);
    while (l && (p->t == T_PLUS || p->t == T_MINUS)) {
        int op = p->t == T_PLUS ? OP_ADD : OP_SUB; lex(p);
        l = bin(p, l, op, parse_mul(p));
    }
    return l;
}
static node *parse_cmp(parser_t *p) {
    node *l = parse_add(p);
    while (l && (p->t == T_LT || p->t == T_GT || p->t == T_LE || p->t == T_GE)) {
        int op = p->t == T_LT ? OP_LT : p->t == T_GT ? OP_GT : p->t == T_LE ? OP_LE : OP_GE; lex(p);
        l = bin(p, l, op, parse_add(p));
    }
    return l;
}
static node *parse_eq(parser_t *p) {
    node *l = parse_cmp(p);
    while (l && (p->t == T_EQ || p->t == T_NE)) {
        int op = p->t == T_EQ ? OP_EQ : OP_NE; lex(p);
        l = bin(p, l, op, parse_cmp(p));
    }
    return l;
}
static node *parse_and(parser_t *p) {
    node *l = parse_eq(p);
    while (l && p->t == T_ANDAND) {
        node *n = mk(p, N_AND); if (!n) return 0; lex(p);
        n->a = l; n->b = parse_eq(p); if (!n->b) return 0; l = n;
    }
    return l;
}
static node *parse_or(parser_t *p) {
    node *l = parse_and(p);
    while (l && p->t == T_OROR) {
        node *n = mk(p, N_OR); if (!n) return 0; lex(p);
        n->a = l; n->b = parse_and(p); if (!n->b) return 0; l = n;
    }
    return l;
}
static node *parse_expr(parser_t *p) { return parse_or(p); }

static node *parse_stmt(parser_t *p);

/* '{' stmts '}' -> N_BLOCK */
static node *parse_block(parser_t *p) {
    if (!enter(p)) return 0;
    node *blk = mk(p, N_BLOCK); if (!blk) return 0;
    if (!expect(p, T_LC, "expected '{'")) return 0;
    node *tail = 0;
    while (p->t != T_RC && p->t != T_EOF && !p->vm->failed) {
        node *s = parse_stmt(p); if (!s) return 0;
        if (tail) tail->next = s; else blk->a = s;
        tail = s;
    }
    if (!expect(p, T_RC, "expected '}'")) return 0;
    p->depth--; return blk;
}

static node *parse_stmt(parser_t *p) {
    node *n;
    switch (p->t) {
    case T_SEMI: lex(p); n = mk(p, N_BLOCK); return n;      /* empty statement */
    case T_VAR: {
        n = mk(p, N_VARDECL); if (!n) return 0; lex(p);
        if (p->t != T_ID) { perr(p, "expected a name after 'var'"); return 0; }
        n->s = p->s; n->slen = p->slen; lex(p);
        if (accept(p, T_ASSIGN)) { n->a = parse_expr(p); if (!n->a) return 0; }
        accept(p, T_SEMI); return n;
    }
    case T_PRINT: {
        n = mk(p, N_PRINT); if (!n) return 0; lex(p);
        n->a = parse_expr(p); if (!n->a) return 0;
        accept(p, T_SEMI); return n;
    }
    case T_IF: {
        n = mk(p, N_IF); if (!n) return 0; lex(p);
        n->a = parse_expr(p); if (!n->a) return 0;
        n->b = parse_block(p); if (!n->b) return 0;
        if (accept(p, T_ELSE)) {
            if (p->t == T_IF) n->c = parse_stmt(p); else n->c = parse_block(p);
            if (!n->c) return 0;
        }
        return n;
    }
    case T_WHILE: {
        n = mk(p, N_WHILE); if (!n) return 0; lex(p);
        n->a = parse_expr(p); if (!n->a) return 0;
        n->b = parse_block(p); if (!n->b) return 0; return n;
    }
    case T_FOR: {
        n = mk(p, N_FOR); if (!n) return 0; lex(p);
        bool paren = accept(p, T_LP);
        if (p->t != T_ID) { perr(p, "expected a loop variable"); return 0; }
        n->s = p->s; n->slen = p->slen; lex(p);
        if (!expect(p, T_IN, "expected 'in'")) return 0;
        n->a = parse_expr(p); if (!n->a) return 0;
        if (paren && !expect(p, T_RP, "expected ')'")) return 0;
        n->b = parse_block(p); if (!n->b) return 0; return n;
    }
    case T_BREAK: n = mk(p, N_BREAK); lex(p); accept(p, T_SEMI); return n;
    case T_CONTINUE: n = mk(p, N_CONTINUE); lex(p); accept(p, T_SEMI); return n;
    case T_RETURN: {
        n = mk(p, N_RETURN); if (!n) return 0; lex(p);
        if (p->t != T_SEMI && p->t != T_RC && p->t != T_EOF) { n->a = parse_expr(p); if (!n->a) return 0; }
        accept(p, T_SEMI); return n;
    }
    case T_FUNC: {
        if (p->depth > 0) { perr(p, "functions must be defined at the top level"); return 0; }
        n = mk(p, N_FUNC); if (!n) return 0; lex(p);
        if (p->t != T_ID) { perr(p, "expected a function name"); return 0; }
        n->s = p->s; n->slen = p->slen; lex(p);
        if (!expect(p, T_LP, "expected '('")) return 0;
        node *tail = 0;
        while (p->t == T_ID) {
            node *pn = mk(p, N_VAR); if (!pn) return 0; pn->s = p->s; pn->slen = p->slen; lex(p);
            if (tail) tail->next = pn; else n->a = pn;
            tail = pn; n->ival++;
            if (n->ival > CV_MAX_ARGS) { perr(p, "too many parameters"); return 0; }
            if (!accept(p, T_COMMA)) break;
        }
        if (!expect(p, T_RP, "expected ')'")) return 0;
        n->b = parse_block(p); if (!n->b) return 0; return n;
    }
    default: break;
    }
    /* expression or assignment */
    node *e = parse_expr(p); if (!e) return 0;
    int op = 0;
    switch (p->t) {
    case T_ASSIGN: op = 0; break; case T_PLUSEQ: op = OP_ADD; break; case T_MINUSEQ: op = OP_SUB; break;
    case T_STAREQ: op = OP_MUL; break; case T_SLASHEQ: op = OP_DIV; break; default: op = -1; break;
    }
    if (op >= 0) {
        if (e->k != N_VAR && e->k != N_INDEX && e->k != N_FIELD) { perr(p, "cannot assign to this"); return 0; }
        n = mk(p, N_ASSIGN); if (!n) return 0; lex(p);
        n->a = e; n->ival = op; n->b = parse_expr(p); if (!n->b) return 0;
        accept(p, T_SEMI); return n;
    }
    n = mk(p, N_EXPR); if (!n) return 0; n->a = e;
    accept(p, T_SEMI);
    return n;
}

/* ---- VM lifecycle --------------------------------------------------------------------------- */
static frame *frame_new(cv_vm *vm) {
    frame *f = (frame *)kmalloc(sizeof(frame));
    if (!f) { set_err(vm, 0, "out of memory", 0); return 0; }
    kmemset(f, 0, sizeof *f); return f;
}
static void frame_free(frame *f) { if (f) { if (f->vars) kfree(f->vars); kfree(f); } }
static var_t *frame_slot(cv_vm *vm, frame *f, const char *name, bool create) {
    for (u32 i = 0; i < f->n; i++) if (f->vars[i].name == name) return &f->vars[i];
    if (!create) return 0;
    if (f->n == f->cap) {
        u32 nc = f->cap ? f->cap * 2 : 8;
        var_t *nv = (var_t *)kmalloc(nc * sizeof(var_t));
        if (!nv) { set_err(vm, 0, "out of memory", 0); return 0; }
        if (f->n) kmemcpy(nv, f->vars, f->n * sizeof(var_t));
        if (f->vars) kfree(f->vars);
        f->vars = nv; f->cap = nc;
    }
    var_t *s = &f->vars[f->n++]; s->name = name; s->v = cv_nil(); return s;
}

static void register_core(cv_vm *vm);

cv_vm *cv_new(void *host) {
    cv_vm *vm = (cv_vm *)kmalloc(sizeof(cv_vm));
    if (!vm) return 0;
    kmemset(vm, 0, sizeof *vm);
    vm->host = host; vm->step_limit = DEF_STEPS; vm->byte_limit = DEF_BYTES; vm->rng = 0x9E3779B9u;
    vm->globals = frame_new(vm);
    if (!vm->globals) { kfree(vm); return 0; }
    vm->cur = vm->globals;
    register_core(vm);
    return vm;
}
static void free_objs(cv_vm *vm) {
    for (cv_obj *o = vm->objs; o;) { cv_obj *n = o->next; if (o->items) kfree(o->items); kfree(o); o = n; }
    vm->objs = 0; vm->live_bytes = 0;
}
void cv_free(cv_vm *vm) {
    if (!vm) return;
    free_objs(vm);
    frame_free(vm->globals);
    if (vm->ids) kfree(vm->ids);
    for (arena_chunk *c = vm->arena; c;) { arena_chunk *n = c->next; kfree(c); c = n; }
    kfree(vm);
}
void *cv_host(cv_vm *vm) { return vm->host; }
void cv_set_limits(cv_vm *vm, u32 steps, u32 bytes) { if (steps) vm->step_limit = steps; if (bytes) vm->byte_limit = bytes; }
void cv_set_print(cv_vm *vm, void (*sink)(void *, const char *, u32), void *user) { vm->sink = sink; vm->sink_user = user; }
void cv_seed(cv_vm *vm, u32 seed) { vm->rng = seed ? seed : 0x9E3779B9u; }

bool cv_register(cv_vm *vm, const char *name, cv_native_fn fn, const char *sig) {
    if (vm->nnatives >= MAX_NATIVES) return false;
    vm->natives[vm->nnatives].name = intern(vm, name, cstr_len(name));
    vm->natives[vm->nnatives].sig = sig; vm->natives[vm->nnatives].fn = fn;
    if (!vm->natives[vm->nnatives].name) return false;
    vm->nnatives++; return true;
}
u32 cv_native_count(cv_vm *vm) { return vm->nnatives; }
const char *cv_native_name(cv_vm *vm, u32 i) { return i < vm->nnatives ? vm->natives[i].name : ""; }
const char *cv_native_sig(cv_vm *vm, u32 i) { return i < vm->nnatives ? vm->natives[i].sig : ""; }

bool cv_load(cv_vm *vm, const char *src, u32 len) {
    vm->failed = false; vm->err[0] = 0; vm->err_line = 0;
    if (!src || len > SRC_MAX) { set_err(vm, 0, "script too large", 0); return false; }
    parser_t p; kmemset(&p, 0, sizeof p);
    p.vm = vm; p.src = src; p.len = len; p.line = 1;
    lex(&p);
    node *blk = mk(&p, N_BLOCK);
    node *tail = 0;
    while (blk && p.t != T_EOF && !vm->failed) {
        if (p.t == T_BAD) { perr(&p, "unexpected character"); break; }
        node *s = parse_stmt(&p); if (!s) break;
        if (tail) tail->next = s; else blk->a = s;
        tail = s;
    }
    if (vm->failed) return false;
    for (node *s = blk->a; s; s = s->next) {
        if (s->k != N_FUNC) continue;
        for (u32 i = 0; i < vm->nnatives; i++)
            if (vm->natives[i].name == s->s) { set_err(vm, s->line, "cannot redefine built-in ", s->s); return false; }
        u32 i = 0;
        for (; i < vm->nfuncs; i++) if (vm->funcs[i].name == s->s) break;
        if (i == vm->nfuncs) { if (vm->nfuncs >= MAX_FUNCS) { set_err(vm, s->line, "too many functions", 0); return false; } vm->nfuncs++; }
        vm->funcs[i].name = s->s; vm->funcs[i].def = s;
    }
    vm->program = blk;
    return true;
}

/* ---- evaluation ------------------------------------------------------------------------------- */
static cv_val eval(cv_vm *vm, node *n);
static xr_t exec(cv_vm *vm, node *n);

static bool tick(cv_vm *vm, u32 line) {
    if (++vm->steps > vm->step_limit) { set_err(vm, line, "script ran too long (infinite loop?)", 0); return false; }
    return !vm->failed;
}

static cv_val concat_vals(cv_vm *vm, cv_val a, cv_val b) {
    sb_t sb; sb_init(&sb, vm);
    fmt_val(&sb, a, 0, false); fmt_val(&sb, b, 0, false);
    cv_val r = sb.bad ? cv_nil() : cv_str(vm, sb.p ? sb.p : "", sb.len);
    sb_free(&sb); return r;
}
static int cmp_str(cv_val a, cv_val b) {
    u32 n = a.o->len < b.o->len ? a.o->len : b.o->len;
    for (u32 i = 0; i < n; i++) if (a.o->s[i] != b.o->s[i]) return (u8)a.o->s[i] < (u8)b.o->s[i] ? -1 : 1;
    return a.o->len == b.o->len ? 0 : a.o->len < b.o->len ? -1 : 1;
}
static bool vals_equal(cv_vm *vm, cv_val a, cv_val b) {
    if (a.t == CV_NIL || b.t == CV_NIL) return a.t == b.t;
    if (a.t == CV_INT && b.t == CV_INT) return a.i == b.i;
    if (a.t == CV_STR && b.t == CV_STR) return cmp_str(a, b) == 0;
    if ((a.t == CV_STR && b.t == CV_INT) || (a.t == CV_INT && b.t == CV_STR)) {   /* "5" == 5, as Care always did */
        cv_val s = concat_vals(vm, a.t == CV_STR ? a : b, cv_str(vm, "", 0));
        cv_val i = a.t == CV_INT ? a : b;
        sb_t sb; sb_init(&sb, vm); sb_int(&sb, i.i);
        bool eq = !sb.bad && s.t == CV_STR && s.o->len == sb.len && mem_eq(s.o->s, sb.p, sb.len);
        sb_free(&sb); return eq;
    }
    if (a.t != b.t) return false;
    return a.o == b.o;
}

static cv_val binop(cv_vm *vm, int op, cv_val a, cv_val b, u32 line) {
    if (op == OP_ADD) {
        if (a.t == CV_INT && b.t == CV_INT) return cv_int((i32)((u32)a.i + (u32)b.i));
        if (a.t == CV_LIST && b.t == CV_LIST) {
            cv_val r = list_new(vm); if (vm->failed) return cv_nil();
            for (u32 i = 0; i < a.o->len; i++) if (!list_push(vm, r, a.o->items[i])) return cv_nil();
            for (u32 i = 0; i < b.o->len; i++) if (!list_push(vm, r, b.o->items[i])) return cv_nil();
            return r;
        }
        if (a.t == CV_STR || b.t == CV_STR || a.t == CV_NIL || b.t == CV_NIL || a.t >= CV_LIST || b.t >= CV_LIST) return concat_vals(vm, a, b);
    }
    if (op == OP_EQ) return cv_int(vals_equal(vm, a, b));
    if (op == OP_NE) return cv_int(!vals_equal(vm, a, b));
    if (op >= OP_LT && op <= OP_GE) {
        int c;
        if (a.t == CV_STR && b.t == CV_STR) c = cmp_str(a, b);
        else if (a.t == CV_INT && b.t == CV_INT) c = a.i < b.i ? -1 : a.i > b.i ? 1 : 0;
        else { set_err(vm, line, "can only compare two numbers or two strings", 0); return cv_nil(); }
        return cv_int(op == OP_LT ? c < 0 : op == OP_GT ? c > 0 : op == OP_LE ? c <= 0 : c >= 0);
    }
    if (a.t != CV_INT || b.t != CV_INT) { set_err(vm, line, "arithmetic needs two numbers", 0); return cv_nil(); }
    switch (op) {
    case OP_SUB: return cv_int((i32)((u32)a.i - (u32)b.i));
    case OP_MUL: return cv_int((i32)((u32)a.i * (u32)b.i));
    case OP_DIV: return cv_int(b.i == 0 || (a.i == (i32)0x80000000 && b.i == -1) ? 0 : a.i / b.i);
    case OP_MOD: return cv_int(b.i == 0 || b.i == -1 ? 0 : a.i % b.i);
    default: set_err(vm, line, "bad operator", 0); return cv_nil();
    }
}

static var_t *lookup(cv_vm *vm, const char *name) {
    var_t *v = frame_slot(vm, vm->cur, name, false);
    if (!v && vm->cur != vm->globals) v = frame_slot(vm, vm->globals, name, false);
    return v;
}

static cv_val index_get(cv_vm *vm, cv_val c, cv_val k, u32 line) {
    if (c.t == CV_LIST) {
        if (k.t != CV_INT) { set_err(vm, line, "list index must be a number", 0); return cv_nil(); }
        if (k.i < 0 || (u32)k.i >= c.o->len) { set_err(vm, line, "list index out of range", 0); return cv_nil(); }
        return c.o->items[k.i];
    }
    if (c.t == CV_STR) {
        if (k.t != CV_INT) { set_err(vm, line, "string index must be a number", 0); return cv_nil(); }
        if (k.i < 0 || (u32)k.i >= c.o->len) { set_err(vm, line, "string index out of range", 0); return cv_nil(); }
        return cv_str(vm, c.o->s + k.i, 1);
    }
    if (c.t == CV_MAP) {
        if (k.t != CV_STR) { set_err(vm, line, "map key must be a string", 0); return cv_nil(); }
        i32 at = map_find(c, k.o->s, k.o->len);
        return at < 0 ? cv_nil() : c.o->items[2 * at + 1];
    }
    set_err(vm, line, "this value cannot be indexed", 0); return cv_nil();
}
static void index_set(cv_vm *vm, cv_val c, cv_val k, cv_val v, u32 line) {
    if (c.t == CV_LIST) {
        if (k.t != CV_INT || k.i < 0 || (u32)k.i >= c.o->len) { set_err(vm, line, "list index out of range", 0); return; }
        c.o->items[k.i] = v; return;
    }
    if (c.t == CV_MAP) {
        if (k.t != CV_STR) { set_err(vm, line, "map key must be a string", 0); return; }
        map_set(vm, c, k, v); return;
    }
    set_err(vm, line, "this value cannot be assigned into", 0);
}

static cv_val call_named(cv_vm *vm, node *n, const char *name, cv_val *args, u32 nargs) {
    for (u32 i = 0; i < vm->nnatives; i++) {
        if (vm->natives[i].name != name) continue;
        cv_val ret = cv_nil();
        bool ok = vm->natives[i].fn(vm, args, nargs, &ret);
        if (!ok && !vm->failed) set_err(vm, 0, "built-in failed", 0);
        if (vm->failed) { if (vm->err_line == 0 && n) vm->err_line = n->line; return cv_nil(); }
        return ret;
    }
    for (u32 i = 0; i < vm->nfuncs; i++) {
        if (vm->funcs[i].name != name) continue;
        node *def = vm->funcs[i].def;
        if ((u32)def->ival != nargs) { set_err(vm, n ? n->line : 0, "wrong number of arguments to ", name); return cv_nil(); }
        if (vm->depth >= CV_MAX_DEPTH) { set_err(vm, n ? n->line : 0, "calls nested too deeply", 0); return cv_nil(); }
        frame *f = frame_new(vm); if (!f) return cv_nil();
        f->prev = vm->cur; vm->cur = f; vm->depth++;
        node *pn = def->a;
        for (u32 a = 0; a < nargs && pn; a++, pn = pn->next) { var_t *s = frame_slot(vm, f, pn->s, true); if (s) s->v = args[a]; }
        vm->ret = cv_nil();
        xr_t r = exec(vm, def->b);
        cv_val rv = r == X_RET ? vm->ret : cv_nil();
        vm->cur = f->prev; vm->depth--; frame_free(f);
        vm->ret = cv_nil();
        return rv;
    }
    set_err(vm, n ? n->line : 0, "unknown function ", name);
    return cv_nil();
}

static cv_val eval_node(cv_vm *vm, node *n) {
    if (vm->failed || !tick(vm, n->line)) return cv_nil();
    switch (n->k) {
    case N_NUM: return cv_int(n->ival);
    case N_STR: return cv_str(vm, n->s, n->slen);
    case N_NIL: return cv_nil();
    case N_TRUE: return cv_int(1);
    case N_FALSE: return cv_int(0);
    case N_VAR: {
        var_t *v = lookup(vm, n->s);
        if (!v) { set_err(vm, n->line, "undefined variable ", n->s); return cv_nil(); }
        return v->v;
    }
    case N_LIST: {
        cv_val l = list_new(vm); if (vm->failed) return cv_nil();
        for (node *e = n->a; e; e = e->next) { cv_val x = eval(vm, e); if (vm->failed || !list_push(vm, l, x)) return cv_nil(); }
        return l;
    }
    case N_MAP: {
        cv_val m = map_new(vm); if (vm->failed) return cv_nil();
        for (node *p = n->a; p; p = p->next) {
            cv_val k = eval(vm, p->a), v = eval(vm, p->b);
            if (vm->failed) return cv_nil();
            if (k.t != CV_STR) { set_err(vm, p->line, "map key must be a string", 0); return cv_nil(); }
            if (!map_set(vm, m, k, v)) return cv_nil();
        }
        return m;
    }
    case N_UN: {
        cv_val a = eval(vm, n->a); if (vm->failed) return cv_nil();
        if (n->ival == OP_NOT) return cv_int(!cv_truthy(a));
        if (a.t != CV_INT) { set_err(vm, n->line, "can only negate a number", 0); return cv_nil(); }
        return cv_int((i32)(0u - (u32)a.i));
    }
    case N_AND: { cv_val a = eval(vm, n->a); if (vm->failed || !cv_truthy(a)) return cv_int(0); return cv_int(cv_truthy(eval(vm, n->b))); }
    case N_OR:  { cv_val a = eval(vm, n->a); if (vm->failed) return cv_nil(); if (cv_truthy(a)) return cv_int(1); return cv_int(cv_truthy(eval(vm, n->b))); }
    case N_BIN: {
        cv_val a = eval(vm, n->a); if (vm->failed) return cv_nil();
        cv_val b = eval(vm, n->b); if (vm->failed) return cv_nil();
        return binop(vm, n->ival, a, b, n->line);
    }
    case N_INDEX: {
        cv_val c = eval(vm, n->a); if (vm->failed) return cv_nil();
        cv_val k = eval(vm, n->b); if (vm->failed) return cv_nil();
        return index_get(vm, c, k, n->line);
    }
    case N_FIELD: {
        cv_val c = eval(vm, n->a); if (vm->failed) return cv_nil();
        if (c.t != CV_MAP) { set_err(vm, n->line, "only maps have .fields", 0); return cv_nil(); }
        i32 at = map_find(c, n->s, n->slen);
        return at < 0 ? cv_nil() : c.o->items[2 * at + 1];
    }
    case N_CALL: {
        cv_val args[CV_MAX_ARGS]; u32 na = 0;
        for (node *a = n->b; a; a = a->next) { args[na++] = eval(vm, a); if (vm->failed) return cv_nil(); }
        return call_named(vm, n, n->s, args, na);
    }
    default: set_err(vm, n->line, "bad expression", 0); return cv_nil();
    }
}

static cv_val eval(cv_vm *vm, node *n) {
    if (vm->edepth >= EVAL_DEPTH_MAX) { set_err(vm, n->line, "expression too deep", 0); return cv_nil(); }
    vm->edepth++;
    cv_val v = eval_node(vm, n);
    vm->edepth--;
    return v;
}

static void assign_var(cv_vm *vm, const char *name, cv_val v, bool declare) {
    var_t *s = declare ? frame_slot(vm, vm->cur, name, true) : lookup(vm, name);
    if (!s && !declare) s = frame_slot(vm, vm->cur, name, true);
    if (s) s->v = v;
}

static void emit(cv_vm *vm, const char *s, u32 n) {
    if (vm->sink) vm->sink(vm->sink_user, s, n);
}

static xr_t exec_block(cv_vm *vm, node *blk) {
    for (node *s = blk->a; s; s = s->next) {
        xr_t r = exec(vm, s);
        if (vm->failed) return X_OK;
        if (r != X_OK) return r;
    }
    return X_OK;
}

static xr_t exec(cv_vm *vm, node *n) {
    if (vm->failed || !tick(vm, n->line)) return X_OK;
    switch (n->k) {
    case N_BLOCK: return exec_block(vm, n);
    case N_VARDECL: { cv_val v = n->a ? eval(vm, n->a) : cv_nil(); if (!vm->failed) assign_var(vm, n->s, v, true); return X_OK; }
    case N_EXPR: eval(vm, n->a); return X_OK;
    case N_PRINT: {
        cv_val v = eval(vm, n->a); if (vm->failed) return X_OK;
        sb_t sb; sb_init(&sb, vm); fmt_val(&sb, v, 0, false); sb_cs(&sb, "\n");
        if (!sb.bad) emit(vm, sb.p, sb.len);
        sb_free(&sb); return X_OK;
    }
    case N_ASSIGN: {
        node *t = n->a; cv_val rhs;
        if (t->k == N_VAR) {
            if (n->ival) {
                var_t *s = lookup(vm, t->s);
                if (!s) { set_err(vm, n->line, "undefined variable ", t->s); return X_OK; }
                cv_val b = eval(vm, n->b); if (vm->failed) return X_OK;
                rhs = binop(vm, n->ival, s->v, b, n->line);
            } else rhs = eval(vm, n->b);
            if (!vm->failed) assign_var(vm, t->s, rhs, false);
            return X_OK;
        }
        cv_val c = eval(vm, t->a); if (vm->failed) return X_OK;
        cv_val k; if (t->k == N_INDEX) { k = eval(vm, t->b); } else { k = cv_str(vm, t->s, t->slen); }
        if (vm->failed) return X_OK;
        if (n->ival) {
            cv_val cur = index_get(vm, c, k, n->line); if (vm->failed) return X_OK;
            cv_val b = eval(vm, n->b); if (vm->failed) return X_OK;
            rhs = binop(vm, n->ival, cur, b, n->line);
        } else rhs = eval(vm, n->b);
        if (!vm->failed) index_set(vm, c, k, rhs, n->line);
        return X_OK;
    }
    case N_IF: {
        cv_val c = eval(vm, n->a); if (vm->failed) return X_OK;
        if (cv_truthy(c)) return exec(vm, n->b);
        if (n->c) return exec(vm, n->c);
        return X_OK;
    }
    case N_WHILE: {
        for (;;) {
            cv_val c = eval(vm, n->a); if (vm->failed || !cv_truthy(c)) return X_OK;
            xr_t r = exec(vm, n->b);
            if (vm->failed) return X_OK;
            if (r == X_BRK) return X_OK;
            if (r == X_RET) return r;
        }
    }
    case N_FOR: {
        cv_val it = eval(vm, n->a); if (vm->failed) return X_OK;
        if (it.t != CV_LIST && it.t != CV_STR && it.t != CV_MAP) { set_err(vm, n->line, "can only loop over a list, string or map", 0); return X_OK; }
        for (u32 i = 0; i < it.o->len; i++) {
            cv_val x;
            if (it.t == CV_LIST) x = it.o->items[i];
            else if (it.t == CV_STR) x = cv_str(vm, it.o->s + i, 1);
            else x = it.o->items[2 * i];
            if (vm->failed) return X_OK;
            assign_var(vm, n->s, x, true);
            xr_t r = exec(vm, n->b);
            if (vm->failed) return X_OK;
            if (r == X_BRK) return X_OK;
            if (r == X_RET) return r;
        }
        return X_OK;
    }
    case N_BREAK: return X_BRK;
    case N_CONTINUE: return X_CNT;
    case N_RETURN: {
        cv_val v = n->a ? eval(vm, n->a) : cv_nil();
        if (vm->failed) return X_OK;
        vm->ret = v; return X_RET;
    }
    case N_FUNC:
        if (vm->depth > 0) { set_err(vm, n->line, "functions must be defined at the top level", 0); }
        return X_OK;
    default: set_err(vm, n->line, "bad statement", 0); return X_OK;
    }
}

/* ---- GC ------------------------------------------------------------------------------------------ */
static void gc(cv_vm *vm) {
    u32 cap = 256, sp = 0; bool oom = false;
    cv_obj **stack = (cv_obj **)kmalloc(cap * sizeof(cv_obj *));
    if (!stack) return;                                      /* skip this cycle */
#define PUSH(v) do { if (!oom && (v).t >= CV_STR && (v).o && !(v).o->mark) { (v).o->mark = 1; \
        if (sp == cap) { u32 nc = cap * 2; cv_obj **ns = (cv_obj **)kmalloc(nc * sizeof(cv_obj *)); \
            if (!ns) { oom = true; } else { kmemcpy(ns, stack, sp * sizeof(cv_obj *)); kfree(stack); stack = ns; cap = nc; } } \
        if (!oom) stack[sp++] = (v).o; } } while (0)
    for (frame *f = vm->cur; f; f = f->prev) for (u32 i = 0; i < f->n; i++) PUSH(f->vars[i].v);
    if (vm->cur != vm->globals) for (u32 i = 0; i < vm->globals->n; i++) PUSH(vm->globals->vars[i].v);
    while (sp) {
        cv_obj *o = stack[--sp];
        if (o->kind == O_LIST) for (u32 i = 0; i < o->len; i++) PUSH(o->items[i]);
        else if (o->kind == O_MAP) for (u32 i = 0; i < 2 * o->len; i++) PUSH(o->items[i]);
    }
#undef PUSH
    kfree(stack);
    if (oom) { for (cv_obj *o = vm->objs; o; o = o->next) o->mark = 0; return; }   /* skip this sweep, keep everything */
    cv_obj **pp = &vm->objs; u32 live = 0;
    while (*pp) {
        cv_obj *o = *pp;
        if (o->mark) {
            o->mark = 0; pp = &o->next;
            live += (u32)sizeof(cv_obj) + (o->kind == O_STR ? o->len + 1 : o->cap * (o->kind == O_MAP ? 2u : 1u) * (u32)sizeof(cv_val));
        } else { *pp = o->next; if (o->items) kfree(o->items); kfree(o); }
    }
    vm->live_bytes = live;
}

static void begin_call(cv_vm *vm) { vm->steps = 0; vm->edepth = 0; vm->call_bytes = 0; vm->failed = false; vm->err[0] = 0; vm->err_line = 0; }

bool cv_run(cv_vm *vm) {
    if (!vm->program) return false;
    begin_call(vm);
    for (node *s = vm->program->a; s && !vm->failed; s = s->next) {
        if (s->k == N_FUNC) continue;
        exec(vm, s);
    }
    bool ok = !vm->failed;
    vm->cur = vm->globals; vm->depth = 0;
    gc(vm);
    return ok;
}
bool cv_has_func(cv_vm *vm, const char *name) {
    for (u32 i = 0; i < vm->nfuncs; i++) if (cstr_eq(vm->funcs[i].name, name)) return true;
    return false;
}
bool cv_call(cv_vm *vm, const char *name, const cv_val *args, u32 n, cv_val *ret) {
    const char *id = 0;
    for (u32 i = 0; i < vm->nfuncs; i++) if (cstr_eq(vm->funcs[i].name, name)) id = vm->funcs[i].name;
    begin_call(vm);
    if (!id) { set_err(vm, 0, "no such function ", name); return false; }
    if (n > CV_MAX_ARGS) { set_err(vm, 0, "too many arguments", 0); return false; }
    cv_val a[CV_MAX_ARGS]; for (u32 i = 0; i < n; i++) a[i] = args[i];
    cv_val rv = call_named(vm, 0, id, a, n);
    bool ok = !vm->failed;
    vm->cur = vm->globals; vm->depth = 0;
    if (ret) *ret = ok ? rv : cv_nil();
    /* A returned string/list/map must survive until the host has read it, so skip the sweep then;
     * the next cv_run()/cv_call() sweeps it. */
    if (!(ret && ok && rv.t >= CV_STR)) gc(vm);
    return ok;
}

/* ---- core built-ins -------------------------------------------------------------------------------- */
#define NEED(cnt) do { if (n != (cnt)) return cv_fail(vm, "wrong number of arguments"); } while (0)
static bool want_int(cv_vm *vm, cv_val v, i32 *out) { if (v.t != CV_INT) return cv_fail(vm, "expected a number"); *out = v.i; return true; }
static bool want_str(cv_vm *vm, cv_val v) { if (v.t != CV_STR) return cv_fail(vm, "expected a string"); return true; }

static bool b_len(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1);
    if (a[0].t == CV_STR || a[0].t == CV_LIST || a[0].t == CV_MAP) { *r = cv_int((i32)a[0].o->len); return true; }
    return cv_fail(vm, "len needs a string, list or map");
}
static bool b_str(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); sb_t sb; sb_init(&sb, vm); fmt_val(&sb, a[0], 0, false);
    *r = sb.bad ? cv_nil() : cv_str(vm, sb.p ? sb.p : "", sb.len); sb_free(&sb); return !vm->failed;
}
static bool b_int(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1);
    if (a[0].t == CV_INT) { *r = a[0]; return true; }
    if (!want_str(vm, a[0])) return false;
    const char *s = a[0].o->s; u32 i = 0; bool neg = false; u32 v = 0;
    while (s[i] == ' ') i++;
    if (s[i] == '-') { neg = true; i++; }
    while (s[i] >= '0' && s[i] <= '9') v = v * 10 + (u32)(s[i++] - '0');
    *r = cv_int(neg ? (i32)(0u - v) : (i32)v); return true;
}
static bool b_type(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1);
    static const char *const names[] = { "nil", "int", "string", "list", "map" };
    *r = cv_str(vm, names[a[0].t], cstr_len(names[a[0].t])); return !vm->failed;
}
static bool b_substr(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(3); i32 st, cnt;
    if (!want_str(vm, a[0]) || !want_int(vm, a[1], &st) || !want_int(vm, a[2], &cnt)) return false;
    if (st < 0) st = 0;
    if (cnt < 0) cnt = 0;
    if ((u32)st > a[0].o->len) st = (i32)a[0].o->len;
    if ((u32)(st + cnt) > a[0].o->len) cnt = (i32)a[0].o->len - st;
    *r = cv_str(vm, a[0].o->s + st, (u32)cnt); return !vm->failed;
}
static i32 find_in(const char *h, u32 hl, const char *nd, u32 nl) {
    if (nl > hl) return -1;
    for (u32 i = 0; i + nl <= hl; i++) if (mem_eq(h + i, nd, nl)) return (i32)i;
    return -1;
}
static bool b_find(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (!want_str(vm, a[0]) || !want_str(vm, a[1])) return false;
    *r = cv_int(find_in(a[0].o->s, a[0].o->len, a[1].o->s, a[1].o->len)); return true;
}
static bool b_contains(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2);
    if (a[0].t == CV_STR) { if (!want_str(vm, a[1])) return false; *r = cv_int(find_in(a[0].o->s, a[0].o->len, a[1].o->s, a[1].o->len) >= 0); return true; }
    if (a[0].t == CV_LIST) { for (u32 i = 0; i < a[0].o->len; i++) if (vals_equal(vm, a[0].o->items[i], a[1])) { *r = cv_int(1); return true; } *r = cv_int(0); return true; }
    if (a[0].t == CV_MAP) { if (!want_str(vm, a[1])) return false; *r = cv_int(map_find(a[0], a[1].o->s, a[1].o->len) >= 0); return true; }
    return cv_fail(vm, "contains needs a string, list or map");
}
static bool b_startswith(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (!want_str(vm, a[0]) || !want_str(vm, a[1])) return false;
    *r = cv_int(a[1].o->len <= a[0].o->len && mem_eq(a[0].o->s, a[1].o->s, a[1].o->len)); return true;
}
static bool b_endswith(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (!want_str(vm, a[0]) || !want_str(vm, a[1])) return false;
    u32 al = a[0].o->len, bl = a[1].o->len;
    *r = cv_int(bl <= al && mem_eq(a[0].o->s + al - bl, a[1].o->s, bl)); return true;
}
static bool case_conv(cv_vm *vm, const cv_val *a, u32 n, cv_val *r, bool up) {
    NEED(1); if (!want_str(vm, a[0])) return false;
    cv_val s = cv_str(vm, a[0].o->s, a[0].o->len); if (vm->failed) return false;
    for (u32 i = 0; i < s.o->len; i++) {
        char c = s.o->s[i];
        if (up && c >= 'a' && c <= 'z') s.o->s[i] = (char)(c - 32);
        if (!up && c >= 'A' && c <= 'Z') s.o->s[i] = (char)(c + 32);
    }
    *r = s; return true;
}
static bool b_upper(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { return case_conv(vm, a, n, r, true); }
static bool b_lower(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { return case_conv(vm, a, n, r, false); }
static bool b_trim(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (!want_str(vm, a[0])) return false;
    const char *s = a[0].o->s; u32 b = 0, e = a[0].o->len;
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    *r = cv_str(vm, s + b, e - b); return !vm->failed;
}
static bool b_replace(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(3); if (!want_str(vm, a[0]) || !want_str(vm, a[1]) || !want_str(vm, a[2])) return false;
    const char *s = a[0].o->s; u32 sl = a[0].o->len, fl = a[1].o->len;
    if (fl == 0) { *r = a[0]; return true; }
    sb_t sb; sb_init(&sb, vm); u32 i = 0;
    while (i < sl) {
        if (i + fl <= sl && mem_eq(s + i, a[1].o->s, fl)) { sb_add(&sb, a[2].o->s, a[2].o->len); i += fl; }
        else { sb_add(&sb, s + i, 1); i++; }
    }
    *r = sb.bad ? cv_nil() : cv_str(vm, sb.p ? sb.p : "", sb.len); sb_free(&sb); return !vm->failed;
}
static bool b_split(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (!want_str(vm, a[0]) || !want_str(vm, a[1])) return false;
    cv_val l = list_new(vm); if (vm->failed) return false;
    const char *s = a[0].o->s; u32 sl = a[0].o->len, dl = a[1].o->len, st = 0;
    if (dl == 0) { for (u32 i = 0; i < sl; i++) { cv_val c = cv_str(vm, s + i, 1); if (vm->failed || !list_push(vm, l, c)) return false; } *r = l; return true; }
    for (u32 i = 0; i <= sl;) {
        if (i + dl <= sl && mem_eq(s + i, a[1].o->s, dl)) { cv_val c = cv_str(vm, s + st, i - st); if (vm->failed || !list_push(vm, l, c)) return false; i += dl; st = i; }
        else if (i == sl) { cv_val c = cv_str(vm, s + st, sl - st); if (vm->failed || !list_push(vm, l, c)) return false; break; }
        else i++;
    }
    *r = l; return true;
}
static bool b_join(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (a[0].t != CV_LIST) return cv_fail(vm, "join needs a list");
    if (!want_str(vm, a[1])) return false;
    sb_t sb; sb_init(&sb, vm);
    for (u32 i = 0; i < a[0].o->len && !sb.bad; i++) { if (i) sb_add(&sb, a[1].o->s, a[1].o->len); fmt_val(&sb, a[0].o->items[i], 0, false); }
    *r = sb.bad ? cv_nil() : cv_str(vm, sb.p ? sb.p : "", sb.len); sb_free(&sb); return !vm->failed;
}
static bool b_chr(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); i32 c; if (!want_int(vm, a[0], &c)) return false;
    char ch = (char)(c & 0xFF); *r = cv_str(vm, &ch, 1); return !vm->failed;
}
static bool b_ord(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (!want_str(vm, a[0])) return false;
    *r = cv_int(a[0].o->len ? (u8)a[0].o->s[0] : 0); return true;
}
static bool b_push(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (a[0].t != CV_LIST) return cv_fail(vm, "push needs a list");
    *r = cv_nil(); return list_push(vm, a[0], a[1]);
}
static bool b_pop(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (a[0].t != CV_LIST) return cv_fail(vm, "pop needs a list");
    if (!a[0].o->len) { *r = cv_nil(); return true; }
    *r = a[0].o->items[--a[0].o->len]; return true;
}
static bool b_insert(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(3); i32 at; if (a[0].t != CV_LIST) return cv_fail(vm, "insert needs a list");
    if (!want_int(vm, a[1], &at)) return false;
    if (at < 0 || (u32)at > a[0].o->len) return cv_fail(vm, "insert position out of range");
    if (!grow(vm, a[0].o, 1)) return false;
    for (u32 i = a[0].o->len; i > (u32)at; i--) a[0].o->items[i] = a[0].o->items[i - 1];
    a[0].o->items[at] = a[2]; a[0].o->len++; *r = cv_nil(); return true;
}
static bool b_remove(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); i32 at; if (a[0].t != CV_LIST) return cv_fail(vm, "remove needs a list");
    if (!want_int(vm, a[1], &at)) return false;
    if (at < 0 || (u32)at >= a[0].o->len) return cv_fail(vm, "remove position out of range");
    *r = a[0].o->items[at];
    for (u32 i = (u32)at; i + 1 < a[0].o->len; i++) a[0].o->items[i] = a[0].o->items[i + 1];
    a[0].o->len--; return true;
}
static bool b_slice(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(3); i32 s, e; if (!want_int(vm, a[1], &s) || !want_int(vm, a[2], &e)) return false;
    if (a[0].t == CV_STR) { cv_val c[3] = { a[0], a[1], cv_int(e - s) }; return b_substr(vm, c, 3, r); }
    if (a[0].t != CV_LIST) return cv_fail(vm, "slice needs a list or string");
    if (s < 0) s = 0;
    if (e > (i32)a[0].o->len) e = (i32)a[0].o->len;
    cv_val l = list_new(vm); if (vm->failed) return false;
    for (i32 i = s; i < e; i++) if (!list_push(vm, l, a[0].o->items[i])) return false;
    *r = l; return true;
}
static bool b_keys(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (a[0].t != CV_MAP) return cv_fail(vm, "keys needs a map");
    cv_val l = list_new(vm); if (vm->failed) return false;
    for (u32 i = 0; i < a[0].o->len; i++) if (!list_push(vm, l, a[0].o->items[2 * i])) return false;
    *r = l; return true;
}
static bool b_values(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (a[0].t != CV_MAP) return cv_fail(vm, "values needs a map");
    cv_val l = list_new(vm); if (vm->failed) return false;
    for (u32 i = 0; i < a[0].o->len; i++) if (!list_push(vm, l, a[0].o->items[2 * i + 1])) return false;
    *r = l; return true;
}
static bool b_has(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { return b_contains(vm, a, n, r); }
static bool b_delete(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(2); if (a[0].t != CV_MAP || !want_str(vm, a[1])) return cv_fail(vm, "delete needs a map and a key");
    i32 at = map_find(a[0], a[1].o->s, a[1].o->len);
    if (at >= 0) { for (u32 i = (u32)at; i + 1 < a[0].o->len; i++) { a[0].o->items[2 * i] = a[0].o->items[2 * i + 2]; a[0].o->items[2 * i + 1] = a[0].o->items[2 * i + 3]; } a[0].o->len--; }
    *r = cv_int(at >= 0); return true;
}
static bool b_range(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    i32 s = 0, e = 0, st = 1;
    if (n == 1) { if (!want_int(vm, a[0], &e)) return false; }
    else if (n == 2 || n == 3) { if (!want_int(vm, a[0], &s) || !want_int(vm, a[1], &e)) return false; if (n == 3 && !want_int(vm, a[2], &st)) return false; }
    else return cv_fail(vm, "range takes 1 to 3 numbers");
    if (st == 0) return cv_fail(vm, "range step cannot be 0");
    cv_val l = list_new(vm); if (vm->failed) return false;
    for (i32 i = s; st > 0 ? i < e : i > e; i += st) if (!list_push(vm, l, cv_int(i))) return false;
    *r = l; return true;
}
static bool b_abs(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { NEED(1); i32 x; if (!want_int(vm, a[0], &x)) return false; *r = cv_int(x < 0 ? (i32)(0u - (u32)x) : x); return true; }
static bool b_min(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { NEED(2); i32 x, y; if (!want_int(vm, a[0], &x) || !want_int(vm, a[1], &y)) return false; *r = cv_int(x < y ? x : y); return true; }
static bool b_max(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { NEED(2); i32 x, y; if (!want_int(vm, a[0], &x) || !want_int(vm, a[1], &y)) return false; *r = cv_int(x > y ? x : y); return true; }
static bool b_clamp(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(3); i32 x, lo, hi; if (!want_int(vm, a[0], &x) || !want_int(vm, a[1], &lo) || !want_int(vm, a[2], &hi)) return false;
    *r = cv_int(x < lo ? lo : x > hi ? hi : x); return true;
}
static bool b_rand(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); i32 m; if (!want_int(vm, a[0], &m)) return false;
    vm->rng ^= vm->rng << 13; vm->rng ^= vm->rng >> 17; vm->rng ^= vm->rng << 5;
    *r = cv_int(m > 0 ? (i32)(vm->rng % (u32)m) : 0); return true;
}
static bool b_sort(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (a[0].t != CV_LIST) return cv_fail(vm, "sort needs a list");
    cv_obj *o = a[0].o;
    for (u32 i = 1; i < o->len; i++) {                       /* insertion sort: stable, fine for script-sized lists */
        cv_val x = o->items[i]; u32 j = i;
        while (j > 0) {
            cv_val y = o->items[j - 1]; int c;
            if (x.t == CV_INT && y.t == CV_INT) c = y.i > x.i ? 1 : 0;
            else if (x.t == CV_STR && y.t == CV_STR) c = cmp_str(y, x) > 0 ? 1 : 0;
            else return cv_fail(vm, "sort needs all numbers or all strings");
            if (!c) break;
            o->items[j] = y; j--;
        }
        o->items[j] = x;
    }
    *r = a[0]; return true;
}
static bool b_reverse(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    NEED(1); if (a[0].t != CV_LIST) return cv_fail(vm, "reverse needs a list");
    cv_obj *o = a[0].o;
    for (u32 i = 0; i < o->len / 2; i++) { cv_val t = o->items[i]; o->items[i] = o->items[o->len - 1 - i]; o->items[o->len - 1 - i] = t; }
    *r = a[0]; return true;
}

static void register_core(cv_vm *vm) {
    static const struct { const char *name; cv_native_fn fn; const char *sig; } T[] = {
        { "len", b_len, "len(x)" }, { "str", b_str, "str(x)" }, { "int", b_int, "int(x)" }, { "type", b_type, "type(x)" },
        { "substr", b_substr, "substr(s, start, count)" }, { "find", b_find, "find(s, text)" },
        { "contains", b_contains, "contains(x, item)" }, { "startswith", b_startswith, "startswith(s, p)" },
        { "endswith", b_endswith, "endswith(s, p)" }, { "upper", b_upper, "upper(s)" }, { "lower", b_lower, "lower(s)" },
        { "trim", b_trim, "trim(s)" }, { "replace", b_replace, "replace(s, from, to)" },
        { "split", b_split, "split(s, sep)" }, { "join", b_join, "join(list, sep)" },
        { "chr", b_chr, "chr(n)" }, { "ord", b_ord, "ord(s)" },
        { "push", b_push, "push(list, x)" }, { "pop", b_pop, "pop(list)" }, { "insert", b_insert, "insert(list, i, x)" },
        { "remove", b_remove, "remove(list, i)" }, { "slice", b_slice, "slice(x, from, to)" },
        { "keys", b_keys, "keys(map)" }, { "values", b_values, "values(map)" }, { "has", b_has, "has(map, key)" },
        { "delete", b_delete, "delete(map, key)" }, { "range", b_range, "range(a, b, step)" },
        { "abs", b_abs, "abs(n)" }, { "min", b_min, "min(a, b)" }, { "max", b_max, "max(a, b)" },
        { "clamp", b_clamp, "clamp(n, lo, hi)" }, { "rand", b_rand, "rand(n)" },
        { "sort", b_sort, "sort(list)" }, { "reverse", b_reverse, "reverse(list)" },
    };
    for (u32 i = 0; i < sizeof T / sizeof T[0]; i++) cv_register(vm, T[i].name, T[i].fn, T[i].sig);
}
