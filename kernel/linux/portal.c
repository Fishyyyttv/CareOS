/* CareOS kernel/linux/portal.c -- see portal.h. A D-Bus connection: a few lines
 * of text to say who we are, then messages, each a header (its fields an array
 * of code and value) and a body whose types a signature gives. */
#include "portal.h"

#define IN_MAX   262144u
#define OUT_MAX  65536u
#define ASKS     8u
#define BUS      "org.freedesktop.DBus"
#define NAME     "org.freedesktop.portal.Desktop"
#define CHOOSER  "org.freedesktop.portal.FileChooser"
#define REQUEST  "org.freedesktop.portal.Request"
#define VERSION  4u                                         /* 4: a folder to begin in, for opening too. VS Code takes no less */
#define OBJ      "/org/freedesktop/portal/desktop"

enum { CALL = 1, REPLY = 2, ERROR = 3, SIGNAL = 4 };
enum { AUTH, HELLO, NAMING, UP, DEAD };
typedef struct { u32 id; char to[64], path[256]; } want_t;

static const po_ops_t *O;
static u8 s_in[IN_MAX], s_out[OUT_MAX]; static u32 s_nin, s_nout, s_state = DEAD, s_serial, s_ids;
static want_t s_want[ASKS];

static bool eq(const char *a, const char *b) { return a && b && !kstrcmp(a, b); }
static void copy(char *to, u32 cap, const char *s) { u32 n = 0; while (s && s[n] && n + 1 < cap) { to[n] = s[n]; n++; } to[n] = 0; }

/* ── reading ──────────────────────────────────────────────────────────────── */
typedef struct { const u8 *p; u32 n, at; bool bad; } rd_t;
static void ral(rd_t *r, u32 a) { u32 t = (r->at + a - 1) & ~(a - 1); if (t > r->n) r->bad = true; else r->at = t; }
static const u8 *rget(rd_t *r, u32 k) { if (r->bad || k > r->n - r->at) { r->bad = true; return 0; } const u8 *p = r->p + r->at; r->at += k; return p; }
static u32 r32(rd_t *r) { ral(r, 4); const u8 *p = rget(r, 4); return p ? (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24 : 0; }
static const char *text(rd_t *r, u32 len) {
    if (r->bad || len >= r->n - r->at) { r->bad = true; return ""; }
    const u8 *p = rget(r, len + 1);
    if (!p || p[len]) { r->bad = true; return ""; }
    return (const char *)p;
}
static const char *rstr(rd_t *r) { u32 n = r32(r); return text(r, n); }
static const char *rsig(rd_t *r) { const u8 *p = rget(r, 1); return p ? text(r, *p) : ""; }
static u32 align_of(char t) {
    switch (t) { case 'n': case 'q': return 2; case 'x': case 't': case 'd': case '(': case '{': return 8; case 'y': case 'g': case 'v': return 1; default: return 4; }
}
static const char *one(const char *s, u32 deep) {           /* past one whole type; NULL: nonsense */
    if (deep > 32 || !*s) return 0;
    if (*s == 'a') return one(s + 1, deep + 1);
    if (*s == '(' || *s == '{') {
        char end = *s == '(' ? ')' : '}';
        for (s++; *s != end;) if (!(s = one(s, deep + 1))) return 0;
        return s + 1;
    }
    return *s == ')' || *s == '}' ? 0 : s + 1;
}
static void skip(rd_t *r, const char *s, u32 deep) {        /* one value of the type s begins with */
    if (deep > 16 || !one(s, 0)) { r->bad = true; return; }
    switch (*s) {
    case 'y': rget(r, 1); break;
    case 'n': case 'q': ral(r, 2); rget(r, 2); break;
    case 'b': case 'i': case 'u': case 'h': r32(r); break;
    case 'x': case 't': case 'd': ral(r, 8); rget(r, 8); break;
    case 's': case 'o': rstr(r); break;
    case 'g': rsig(r); break;
    case 'v': { const char *v = rsig(r); if (!r->bad) skip(r, v, deep + 1); break; }
    case 'a': { u32 n = r32(r); ral(r, align_of(s[1])); rget(r, n); break; }
    case '(': ral(r, 8); for (s++; *s && *s != ')' && !r->bad; s = one(s, 0)) skip(r, s, deep + 1); break;
    default: r->bad = true;
    }
}

/* ── writing ──────────────────────────────────────────────────────────────── */
typedef struct { u8 b[16384]; u32 n; bool full; } wr_t;
static void wal(wr_t *w, u32 a) { while (w->n % a) { if (w->n >= sizeof w->b) { w->full = true; return; } w->b[w->n++] = 0; } }
static void wput(wr_t *w, const void *p, u32 k) { if (k > sizeof w->b - w->n) { w->full = true; return; } kmemcpy(w->b + w->n, p, k); w->n += k; }
static void w8(wr_t *w, u32 v) { u8 b = (u8)v; wput(w, &b, 1); }
static void w32(wr_t *w, u32 v) { wal(w, 4); u8 b[4] = { (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) }; wput(w, b, 4); }
static void set32(wr_t *w, u32 at, u32 v) { for (u32 i = 0; i < 4 && at + i < w->n; i++) w->b[at + i] = (u8)(v >> 8 * i); }
static void wstr(wr_t *w, const char *s) { u32 n = (u32)kstrlen(s); w32(w, n); wput(w, s, n + 1); }
static void wsig(wr_t *w, const char *s) { u32 n = (u32)kstrlen(s); w8(w, n); wput(w, s, n + 1); }

static void flush(void) {
    u32 at = 0;
    while (at < s_nout) { i64 r = O->send(s_out + at, s_nout - at); if (r < 0) { s_state = DEAD; return; } if (!r) break; at += (u32)r; }
    if (at) { kmemmove(s_out, s_out + at, s_nout - at); s_nout -= at; }
}
static void out(const void *b, u32 n) {
    if (s_state == DEAD) return;
    if (n > OUT_MAX - s_nout) { s_state = DEAD; return; }   /* the bus does not read any more */
    kmemcpy(s_out + s_nout, b, n); s_nout += n;
    flush();
}
static void field(wr_t *w, u32 code, const char *type, const char *s) {
    if (!s) return;
    wal(w, 8); w8(w, code); wsig(w, type);
    if (*type == 'g') wsig(w, s); else wstr(w, s);
}
/* to: a connection. serial: of the call this answers. */
static void emit(u32 type, const char *to, u32 serial, const char *path, const char *iface, const char *member, const char *err, const char *sig, const wr_t *body) {
    static wr_t h; h.n = 0; h.full = false;
    u32 n = body ? body->n : 0;
    w8(&h, 'l'); w8(&h, type); w8(&h, type == CALL ? 0 : 1); w8(&h, 1); w32(&h, n);
    if (!++s_serial) s_serial = 1;
    w32(&h, s_serial); w32(&h, 0);
    u32 from = h.n;
    field(&h, 1, "o", path); field(&h, 2, "s", iface); field(&h, 3, "s", member); field(&h, 4, "s", err);
    if (serial) { wal(&h, 8); w8(&h, 5); wsig(&h, "u"); w32(&h, serial); }
    field(&h, 6, "s", to); field(&h, 8, "g", sig);
    set32(&h, from - 4, h.n - from);
    wal(&h, 8);
    if (h.full || (body && body->full)) return;
    out(h.b, h.n);
    if (n) out(body->b, n);
}
static wr_t s_body;
static wr_t *body(void) { s_body.n = 0; s_body.full = false; return &s_body; }
static void refuse(const char *to, u32 serial, const char *err, const char *why) { wr_t *w = body(); wstr(w, why); emit(ERROR, to, serial, 0, 0, 0, err, "s", w); }

/* ── questions ────────────────────────────────────────────────────────────── */
static void line(char *to, u32 cap, const char *s) {        /* + s and a new line, if all of it fits */
    u32 n = (u32)kstrlen(to), k = (u32)kstrlen(s);
    if (n + k + 2 > cap) return;
    kmemcpy(to + n, s, k); to[n + k] = '\n'; to[n + k + 1] = 0;
}
static void filter(rd_t *r, po_ask_t *a) {                  /* (sa(us)): a name and its patterns */
    ral(r, 8);
    copy(a->kind, sizeof a->kind, rstr(r)); a->pats[0] = 0;
    u32 n = r32(r); ral(r, 8);
    bool any = false;
    for (u32 end = r->at + n; !r->bad && r->at < end;) { ral(r, 8); r32(r); const char *p = rstr(r); if (eq(p, "*") || eq(p, "*.*") || eq(p, "*/*")) any = true; else line(a->pats, sizeof a->pats, p); }
    if (any) a->pats[0] = 0;
}
static void options(rd_t *r, po_ask_t *a, char *token, u32 cap) {
    u32 n = r32(r); ral(r, 8);
    if (r->bad || n > r->n - r->at) { r->bad = true; return; }
    bool chosen = false;
    for (u32 end = r->at + n; !r->bad && r->at < end;) {
        ral(r, 8);
        const char *k = rstr(r), *t = rsig(r);
        if (r->bad) break;
        if (eq(k, "handle_token") && eq(t, "s")) copy(token, cap, rstr(r));
        else if (eq(k, "accept_label") && eq(t, "s")) copy(a->accept, sizeof a->accept, rstr(r));
        else if (eq(k, "current_name") && eq(t, "s")) copy(a->name, sizeof a->name, rstr(r));
        else if (eq(k, "current_folder") && eq(t, "ay")) {
            u32 m = r32(r); const u8 *b = rget(r, m);
            if (b && m && m <= sizeof a->at && !b[m - 1]) copy(a->at, sizeof a->at, (const char *)b);
        } else if (eq(k, "multiple") && eq(t, "b")) a->many = r32(r) != 0;
        else if (eq(k, "directory") && eq(t, "b")) a->folder = r32(r) != 0;
        else if (eq(k, "current_filter") && eq(t, "(sa(us))")) { filter(r, a); chosen = true; }
        else if (eq(k, "filters") && eq(t, "a(sa(us))")) {
            u32 m = r32(r); ral(r, 8);
            if (r->bad || m > r->n - r->at) { r->bad = true; break; }
            u32 to = r->at + m;
            if (m && !chosen) filter(r, a);                 /* the first one is what it wants */
            if (!r->bad) r->at = to;
        } else skip(r, t, 0);
    }
}
static void question(rd_t *r, bool save, const char *from, u32 serial) {
    static po_ask_t a; char token[64] = "";
    kmemset(&a, 0, sizeof a);
    rstr(r);                                                /* the window it is for */
    copy(a.title, sizeof a.title, rstr(r));
    options(r, &a, token, sizeof token);
    if (r->bad || !from) { refuse(from, serial, "org.freedesktop.DBus.Error.InvalidArgs", "not understood"); return; }
    a.save = save;
    if (save) a.many = a.folder = false;
    for (char *p = a.name; *p; p++) if (*p == '/' || (u8)*p < 32) *p = '_';
    want_t *w = 0;
    for (u32 i = 0; i < ASKS && !w; i++) if (!s_want[i].id) w = &s_want[i];
    if (!w) { refuse(from, serial, "org.freedesktop.DBus.Error.LimitsExceeded", "too many questions at once"); return; }
    if (!++s_ids) s_ids = 1;
    a.id = w->id = s_ids; copy(w->to, sizeof w->to, from);
    char me[64]; copy(me, sizeof me, from + (*from == ':'));
    for (char *p = me; *p; p++) if (*p == '.') *p = '_';
    for (char *p = token; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))) *p = '_';
    if (!*token) ksprintf(token, "careos%u", a.id);
    ksprintf(w->path, OBJ "/request/%s/%s", me, token);
    wr_t *b = body(); wstr(b, w->path);
    emit(REPLY, from, serial, 0, 0, 0, 0, "o", b);
    O->ask(&a);
}
u32 po_uri(const char *path, u32 n, char *out, u32 cap) {
    static const char HEX[] = "0123456789ABCDEF"; u32 k = 7;
    if (cap < 8) return 0;
    kmemcpy(out, "file://", 7);
    for (u32 i = 0; i < n; i++) {
        u8 c = (u8)path[i];
        if (k + 4 > cap) return 0;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '-' || c == '_' || c == '~') out[k++] = (char)c;
        else { out[k++] = '%'; out[k++] = HEX[c >> 4]; out[k++] = HEX[c & 15]; }
    }
    out[k] = 0;
    return k;
}
void po_answer(u32 id, const char *paths) {
    want_t *w = 0;
    for (u32 i = 0; i < ASKS; i++) if (id && s_want[i].id == id) w = &s_want[i];
    if (!w) return;
    wr_t *b = body();
    bool yes = paths && *paths;
    w32(b, yes ? 0 : 1);
    w32(b, 0); u32 opts = b->n; wal(b, 8); u32 from = b->n;
    if (yes) {
        wstr(b, "uris"); wsig(b, "as"); w32(b, 0); u32 list = b->n;
        for (const char *p = paths; *p;) {
            u32 n = 0; while (p[n] && p[n] != '\n') n++;
            if (n) {
                static char u[2048]; u32 k = po_uri(p, n, u, sizeof u); w32(b, 0); u32 at = b->n; wput(b, u, k);
                set32(b, at - 4, b->n - at); w8(b, 0);
            }
            p += n; if (*p) p++;
        }
        set32(b, list - 4, b->n - list);
    }
    set32(b, opts - 4, b->n - from);
    emit(SIGNAL, w->to, 0, w->path, REQUEST, "Response", 0, "ua{sv}", b);
    w->id = 0;
}
bool po_dead(void) { return s_state == DEAD; }
bool po_ready(void) { return s_state == UP; }

/* ── messages ─────────────────────────────────────────────────────────────── */
static void called(const char *path, const char *iface, const char *m, const char *from, u32 serial, const char *sig, rd_t *r, bool quiet) {
    if (eq(m, "OpenFile") && eq(iface, CHOOSER) && eq(sig, "ssa{sv}")) { question(r, false, from, serial); return; }
    if (eq(m, "SaveFile") && eq(iface, CHOOSER) && eq(sig, "ssa{sv}")) { question(r, true, from, serial); return; }
    if (eq(m, "Close") && eq(iface, REQUEST)) {
        for (u32 i = 0; i < ASKS; i++) if (s_want[i].id && eq(s_want[i].path, path) && eq(s_want[i].to, from)) { u32 id = s_want[i].id; s_want[i].id = 0; O->withdraw(id); }
        if (!quiet) emit(REPLY, from, serial, 0, 0, 0, 0, 0, 0);
        return;
    }
    if (quiet) return;
    if (eq(iface, "org.freedesktop.DBus.Properties") && (eq(m, "Get") || eq(m, "GetAll"))) {
        const char *i = rstr(r), *p = *m && m[3] ? "" : rstr(r); wr_t *b = body();
        if (r->bad || !eq(i, CHOOSER)) { refuse(from, serial, "org.freedesktop.DBus.Error.UnknownInterface", "CareOS does not have that"); return; }
        if (m[3]) { w32(b, 0); u32 at = b->n; wal(b, 8); u32 s = b->n; wstr(b, "version"); wsig(b, "u"); w32(b, VERSION); set32(b, at - 4, b->n - s); emit(REPLY, from, serial, 0, 0, 0, 0, "a{sv}", b); return; }
        if (!eq(p, "version")) { refuse(from, serial, "org.freedesktop.DBus.Error.UnknownProperty", "CareOS does not have that"); return; }
        wsig(b, "u"); w32(b, VERSION); emit(REPLY, from, serial, 0, 0, 0, 0, "v", b);
        return;
    }
    /* A program says which one it is. */
    if (eq(iface, "org.freedesktop.host.portal.Registry") && eq(m, "Register") && eq(sig, "sa{sv}")) { emit(REPLY, from, serial, 0, 0, 0, 0, 0, 0); return; }
    if (eq(iface, "org.freedesktop.DBus.Peer") && eq(m, "Ping")) { emit(REPLY, from, serial, 0, 0, 0, 0, 0, 0); return; }
    if (eq(iface, "org.freedesktop.DBus.Introspectable") && eq(m, "Introspect")) {
        wr_t *b = body();
        wstr(b, eq(path, OBJ) ? "<node><interface name=\"" CHOOSER "\"><method name=\"OpenFile\"><arg type=\"s\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"a{sv}\" direction=\"in\"/><arg type=\"o\" direction=\"out\"/></method>"
                 "<method name=\"SaveFile\"><arg type=\"s\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"a{sv}\" direction=\"in\"/><arg type=\"o\" direction=\"out\"/></method><property name=\"version\" type=\"u\" access=\"read\"/></interface></node>" : "<node/>");
        emit(REPLY, from, serial, 0, 0, 0, 0, "s", b);
        return;
    }
    refuse(from, serial, "org.freedesktop.DBus.Error.UnknownMethod", "CareOS does not have that");
}
static void message(const u8 *m, u32 head, u32 n) {
    const char *path = 0, *iface = 0, *member = 0, *from = 0, *sig = ""; u32 answers = 0;
    rd_t h = { m, head, 12, false };
    u32 len = r32(&h);
    for (u32 end = h.at + len; !h.bad && h.at < end;) {
        ral(&h, 8);
        const u8 *c = rget(&h, 1); const char *t = rsig(&h);
        if (h.bad) break;
        if (*c == 1 && eq(t, "o")) path = rstr(&h);
        else if (*c == 2 && eq(t, "s")) iface = rstr(&h);
        else if (*c == 3 && eq(t, "s")) member = rstr(&h);
        else if (*c == 5 && eq(t, "u")) answers = r32(&h);
        else if (*c == 7 && eq(t, "s")) from = rstr(&h);
        else if (*c == 8 && eq(t, "g")) sig = rsig(&h);
        else skip(&h, t, 0);
    }
    if (h.bad) { s_state = DEAD; return; }
    rd_t s = { m, head, 8, false }; u32 serial = r32(&s);
    rd_t r = { m + head, n - head, 0, false };
    if (m[1] == CALL && member) called(path, iface, member, from, serial, sig, &r, m[2] & 1);
    if (m[1] == ERROR && s_state != UP) s_state = DEAD;
    if (m[1] != REPLY) return;
    if (s_state == HELLO && answers == 1) {
        s_state = NAMING;
        wr_t *b = body(); wstr(b, NAME); w32(b, 4);         /* or not at all */
        emit(CALL, BUS, 0, "/org/freedesktop/DBus", BUS, "RequestName", 0, "su", b);
    } else if (s_state == NAMING && answers == 2) { u32 got = r32(&r); s_state = got == 1 || got == 4 ? UP : DEAD; }
}
void po_start(const po_ops_t *ops, u32 uid) {
    O = ops; s_nin = s_nout = s_serial = 0; s_state = AUTH;
    for (u32 i = 0; i < ASKS; i++) if (s_want[i].id) { u32 id = s_want[i].id; s_want[i].id = 0; O->withdraw(id); }
    char me[16], hex[32], l[64]; ksprintf(me, "%u", uid);
    u32 n = 0; for (u32 i = 0; me[i]; i++) { hex[n++] = '3'; hex[n++] = me[i]; }      /* the digits' own codes */
    hex[n] = 0;
    out("", 1);
    ksprintf(l, "AUTH EXTERNAL %s\r\n", hex);
    out(l, (u32)kstrlen(l));
}
void po_run(void) { if (s_state != DEAD && s_nout) flush(); }
void po_input(const u8 *b, u32 n) {
    while (n && s_state != DEAD) {
        u32 k = n < IN_MAX - s_nin ? n : IN_MAX - s_nin;
        if (!k) { s_state = DEAD; return; }                 /* a message nobody has a use for */
        kmemcpy(s_in + s_nin, b, k); s_nin += k; b += k; n -= k;
        u32 at = 0;
        if (s_state == AUTH) {
            u32 e = 0; while (e < s_nin && s_in[e] != '\n') e++;
            if (e == s_nin) { if (s_nin > 1024) s_state = DEAD; continue; }
            if (s_nin < 3 || s_in[0] != 'O' || s_in[1] != 'K') { s_state = DEAD; return; }
            at = e + 1; s_state = HELLO;
            out("BEGIN\r\n", 7);
            emit(CALL, BUS, 0, "/org/freedesktop/DBus", BUS, "Hello", 0, 0, 0);
        }
        while (s_state != DEAD && s_nin - at >= 16) {
            const u8 *m = s_in + at; rd_t r = { m, 16, 4, false };
            u32 body = r32(&r); r.at = 12; u32 fields = r32(&r);
            if (m[0] != 'l' || m[3] != 1 || body > IN_MAX || fields > IN_MAX) { s_state = DEAD; return; }
            u32 head = (16 + fields + 7) & ~7u;
            if (head + body > IN_MAX) { s_state = DEAD; return; }
            if (s_nin - at < head + body) break;
            message(m, head, head + body);
            at += head + body;
        }
        kmemmove(s_in, s_in + at, s_nin - at); s_nin -= at;
    }
}

/* ── patterns ─────────────────────────────────────────────────────────────── */
static u8 low(u8 c) { return c >= 'A' && c <= 'Z' ? (u8)(c + 32) : c; }
/* p up to pe: *, ?, [abc], [a-z], [!x]; a capital is as good as a small letter */
static bool glob(const char *p, const char *pe, const char *s) {
    const char *star = 0, *back = 0;
    for (;;) {
        if (p < pe && *p == '*') { star = ++p; back = s; continue; }
        if (!*s) { while (p < pe && *p == '*') p++; if (p == pe) return true; return false; }
        bool ok = false; const char *q = p;
        if (p < pe) {
            if (*p == '?') { ok = true; q = p + 1; }
            else if (*p == '[') {
                const char *e = p + 1; bool no = e < pe && (*e == '!' || *e == '^'); if (no) e++;
                bool in = false, first = true;
                while (e < pe && (first || *e != ']')) { first = false; u8 a = low((u8)*e), b = a; if (e + 2 < pe && e[1] == '-' && e[2] != ']') { b = low((u8)e[2]); e += 2; } u8 c = low((u8)*s); in |= c >= a && c <= b; e++; }
                if (e < pe) { ok = in != no; q = e + 1; }
                else { ok = *s == '['; q = p + 1; }
            } else { if (*p == '\\' && p + 1 < pe) p++; ok = low((u8)*p) == low((u8)*s); q = p + 1; }
        }
        if (ok) { p = q; s++; continue; }
        if (!star) return false;
        p = star; s = ++back;
    }
}
bool po_fits(const char *pats, const char *name, const char *mime) {
    if (!pats || !*pats) return true;
    for (const char *p = pats; *p;) {
        const char *e = p; bool type = false;
        while (*e && *e != '\n') { if (*e == '/') type = true; e++; }
        if (e > p && glob(p, e, type ? (mime ? mime : "") : name)) return true;
        p = *e ? e + 1 : e;
    }
    return false;
}
