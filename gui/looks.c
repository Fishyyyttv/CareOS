/* gui/looks.c -- see looks.h. */
#include "looks.h"

/* Backgrounds by number: 0 Arc, 1 Dunes, 2 Plain, 3..14 the colours (Red .. Pink),
 * 15 Drift, 16 Mist, 17 Fireflies (gui/care_wallpaper.h). */
static const look_preset_t LOOKS[] = {
    { "Dusk",     "The CareOS look: calm and dark",                   1, 0,  "",        "",
      "clock", true },
    { "Daylight", "Bright, for daytime and sunny rooms",              0, 0,  "",        "",
      "clock", true },
    { "Aurora",   "Slow light behind clear glass",                    1, 15, "Teal",    "radius.window=18 radius.panel=20 color.glass_opacity=0.7",
      "clock visualizer", true },
    { "Ember",    "Warm and close, firm corners",                     1, 4,  "Orange",  "radius.window=10 radius.panel=10 shadow.opacity=1.3",
      "flip stats", true },
    { "Paper",    "Plain and crisp, nothing in the way",              0, 2,  "Blue",    "radius.window=6 radius.panel=8 radius.control=5 color.glass_opacity=1 blur.strength=0 shadow.size=0.6",
      "", true },
    { "Neon",     "Night city: fireflies, magenta and glass",         1, 17, "Magenta", "radius.window=16 color.glass_opacity=0.6 shadow.size=1.4",
      "visualizer media", true },
    { "Forest",   "Soft corners, slower motion, bigger titles",       1, 16, "Green",   "radius.window=20 radius.panel=22 radius.control=12 anim.speed=0.8 font.size.title=28",
      "clock stats", true },
    { "Classic",  "A traditional desktop: no canvas, no widgets",     1, 0,  "",        "font.mono=plex",
      "", false },
};
#define NLOOKS (sizeof LOOKS / sizeof LOOKS[0])

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool same_ci(const char *a, const char *b) { while (*a && low(*a) == low(*b)) { a++; b++; } return !*a && !*b; }
static bool same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static u32 length(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static bool space(char c) { return c == ' ' || c == '\t'; }

u32 looks_count(void) { return NLOOKS; }
const look_preset_t *looks_at(u32 i) { return i < NLOOKS ? &LOOKS[i] : 0; }
int looks_find(const char *name) {
    for (u32 i = 0; name && i < NLOOKS; i++) if (same_ci(LOOKS[i].name, name)) return (int)i;
    return -1;
}

bool looks_next_word(const char **list, char *word, u32 cap) {
    const char *p = *list;
    while (space(*p)) p++;
    if (!*p) { *list = p; return false; }
    u32 n = 0;
    for (; *p && !space(*p); p++) if (n + 1 < cap) word[n++] = *p; else { *list = p; return false; }
    word[n] = 0; *list = p;
    return true;
}

bool looks_next_token(const char **list, char *name, u32 ncap, char *value, u32 vcap) {
    char w[80];
    if (!looks_next_word(list, w, sizeof w)) return false;
    u32 i = 0, n = 0, v = 0;
    for (; w[i] && w[i] != '='; i++) { if (n + 1 >= ncap) return false; name[n++] = w[i]; }
    if (w[i] != '=' || !n || !w[i + 1]) return false;
    for (i++; w[i]; i++) { if (v + 1 >= vcap) return false; value[v++] = w[i]; }
    name[n] = value[v] = 0;
    return true;
}

/* ---- packs ------------------------------------------------------------------------ */
static const char *const KINDS[] = { ".png", ".jpg", ".jpeg", ".webp", ".gif", ".qoi", ".cwidget" };

static bool ends(const char *s, const char *e) {
    u32 a = length(s), b = length(e);
    return a > b && same_ci(s + a - b, e);
}
bool lookpack_file_ok(const char *n) {
    u32 len = length(n);
    if (!len || len > LOOKPACK_NAME || n[0] == '.') return false;
    for (u32 i = 0; i < len; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    }
    for (u32 k = 0; k < sizeof KINDS / sizeof KINDS[0]; k++) if (ends(n, KINDS[k])) return true;
    return false;
}

static bool line_ok(const char *s, u32 max) {       /* a value on one line */
    u32 n = length(s);
    if (n > max) return false;
    for (u32 i = 0; i < n; i++) if (s[i] == '\n' || s[i] == '\r') return false;
    return true;
}
static bool has_file(const lookpack_t *p, const char *name) {
    for (u32 i = 0; i < p->nfile; i++) if (same(p->file[i].name, name)) return true;
    return false;
}
static bool valid(const lookpack_t *p) {
    if (!p->name[0] || !line_ok(p->name, LOOKPACK_NAME) || !line_ok(p->accent, 15) || !line_ok(p->widgets, 159)) return false;
    if (p->nfile > LOOKPACK_FILES || p->look_len > LOOKPACK_FILE_MAX || (p->look_len && !p->look)) return false;
    if (p->wall >= (int)LOOKS_WALLS || (p->wall < 0 && !has_file(p, p->picture))) return false;
    u64 total = p->look_len;
    for (u32 i = 0; i < p->nfile; i++) {
        if (!lookpack_file_ok(p->file[i].name) || p->file[i].len > LOOKPACK_FILE_MAX || (p->file[i].len && !p->file[i].data)) return false;
        for (u32 k = 0; k < i; k++) if (same(p->file[k].name, p->file[i].name)) return false;
        total += p->file[i].len;
    }
    return total <= LOOKPACK_MAX;
}

/* Without a buffer it only counts. */
typedef struct { u8 *b; u32 cap, n; bool full; } out_t;
static void put(out_t *o, const void *d, u32 n) {
    if (o->full || n > o->cap - o->n) { o->full = true; return; }
    if (o->b) for (u32 i = 0; i < n; i++) o->b[o->n + i] = ((const u8 *)d)[i];
    o->n += n;
}
static void text(out_t *o, const char *s) { put(o, s, length(s)); }
static void num(out_t *o, u32 v) {
    char d[12]; u32 n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) put(o, &d[--n], 1);
}
static void kv(out_t *o, const char *k, const char *v) { text(o, k); text(o, "="); text(o, v); text(o, "\n"); }

static u32 emit(const lookpack_t *p, out_t *o) {
    text(o, "CARELOOK 1\n");
    kv(o, "name", p->name);
    kv(o, "mode", p->dark ? "dark" : "light");
    if (p->wall >= 0) { text(o, "wallpaper="); num(o, (u32)p->wall); text(o, "\n"); }
    else kv(o, "picture", p->picture);
    if (p->accent[0]) kv(o, "accent", p->accent);
    kv(o, "layout", p->spatial ? "spatial" : "classic");
    kv(o, "widgets", p->widgets);
    if (p->look_len) { text(o, "look="); num(o, p->look_len); text(o, "\n"); put(o, p->look, p->look_len); text(o, "\n"); }
    for (u32 i = 0; i < p->nfile; i++) {
        text(o, "file="); text(o, p->file[i].name); text(o, " "); num(o, p->file[i].len); text(o, "\n");
        put(o, p->file[i].data, p->file[i].len); text(o, "\n");
    }
    text(o, "end\n");
    return o->full ? 0 : o->n;
}
u32 lookpack_size(const lookpack_t *p) {
    if (!valid(p)) return 0;
    out_t o = { 0, 0xFFFFFFFFu, 0, false };
    return emit(p, &o);
}
u32 lookpack_write(const lookpack_t *p, u8 *buf, u32 cap) {
    if (!valid(p) || !buf) return 0;
    out_t o = { buf, cap, 0, false };
    return emit(p, &o);
}

/* ---- reading ---------------------------------------------------------------------- */
typedef struct { const u8 *b; u32 n, at; } in_t;
/* The next line without its newline; false when no newline ends it. */
static bool line(in_t *in, const char **s, u32 *len) {
    u32 e = in->at;
    while (e < in->n && in->b[e] != '\n') e++;
    if (e >= in->n) return false;
    *s = (const char *)in->b + in->at; *len = e - in->at;
    in->at = e + 1;
    return true;
}
static bool starts(const char *s, u32 n, const char *k) { u32 m = length(k); if (n < m) return false; for (u32 i = 0; i < m; i++) if (s[i] != k[i]) return false; return true; }
static bool is(const char *s, u32 n, const char *k) { return n == length(k) && starts(s, n, k); }
static bool copy(char *dst, u32 cap, const char *s, u32 n) {
    if (n + 1 > cap) return false;
    for (u32 i = 0; i < n; i++) { if (!s[i] || s[i] == '\r') return false; dst[i] = s[i]; }
    dst[n] = 0;
    return true;
}
static bool number(const char *s, u32 n, u32 *out) {
    u32 v = 0;
    if (!n || n > 9) return false;
    for (u32 i = 0; i < n; i++) { if (s[i] < '0' || s[i] > '9') return false; v = v * 10 + (u32)(s[i] - '0'); }
    *out = v;
    return true;
}
/* size bytes, then a newline */
static bool body(in_t *in, u32 size, const u8 **at) {
    u32 left = in->n - in->at;
    if (size >= left || in->b[in->at + size] != '\n') return false;
    *at = in->b + in->at; in->at += size + 1;
    return true;
}

bool lookpack_read(const u8 *buf, u32 len, lookpack_t *out, const char **why) {
    static lookpack_t p;
    const char *msg = "This is not a look pack";
    in_t in = { buf, len, 0 };
    const char *s; u32 n; u64 total = 0;
    for (u32 i = 0; i < sizeof p; i++) ((u8 *)&p)[i] = 0;
    p.dark = p.spatial = true; p.wall = -2;
    if (!buf || !line(&in, &s, &n) || n != 10 || !starts(s, n, "CARELOOK ")) goto bad;
    if (s[9] != '1') { msg = "This look pack is from a newer CareOS"; goto bad; }
    msg = "This look pack is damaged";
    for (;;) {
        if (!line(&in, &s, &n)) goto bad;
        if (is(s, n, "end")) break;
        if (starts(s, n, "name=")) { if (!copy(p.name, sizeof p.name, s + 5, n - 5)) goto bad; }
        else if (starts(s, n, "mode=")) {
            if (is(s, n, "mode=dark")) p.dark = true; else if (is(s, n, "mode=light")) p.dark = false; else goto bad;
        }
        else if (starts(s, n, "layout=")) {
            if (is(s, n, "layout=spatial")) p.spatial = true; else if (is(s, n, "layout=classic")) p.spatial = false; else goto bad;
        }
        else if (starts(s, n, "wallpaper=")) { u32 w; if (!number(s + 10, n - 10, &w) || w >= LOOKS_WALLS) goto bad; p.wall = (int)w; }
        else if (starts(s, n, "picture=")) { if (!copy(p.picture, sizeof p.picture, s + 8, n - 8) || !lookpack_file_ok(p.picture)) goto bad; p.wall = -1; }
        else if (starts(s, n, "accent=")) { if (!copy(p.accent, sizeof p.accent, s + 7, n - 7)) goto bad; }
        else if (starts(s, n, "widgets=")) { if (!copy(p.widgets, sizeof p.widgets, s + 8, n - 8)) goto bad; }
        else if (starts(s, n, "look=")) {
            u32 size; const u8 *at;
            if (p.look || !number(s + 5, n - 5, &size) || size > LOOKPACK_FILE_MAX || !body(&in, size, &at)) goto bad;
            p.look = (const char *)at; p.look_len = size; total += size;
        }
        else if (starts(s, n, "file=")) {
            u32 sp = 5; while (sp < n && s[sp] != ' ') sp++;
            u32 size; const u8 *at;
            if (p.nfile >= LOOKPACK_FILES) { msg = "This look pack has too many files"; goto bad; }
            lookpack_file_t *f = &p.file[p.nfile];
            if (sp >= n || !copy(f->name, sizeof f->name, s + 5, sp - 5) || !lookpack_file_ok(f->name)) goto bad;
            for (u32 k = 0; k < p.nfile; k++) if (same(p.file[k].name, f->name)) goto bad;
            if (!number(s + sp + 1, n - sp - 1, &size) || size > LOOKPACK_FILE_MAX || !body(&in, size, &at)) goto bad;
            f->data = at; f->len = size; total += size; p.nfile++;
            if (total > LOOKPACK_MAX) { msg = "This look pack is too large"; goto bad; }
        }
        /* any other key: from a newer CareOS, skipped */
    }
    if (!p.name[0] || p.wall == -2 || (p.wall == -1 && !has_file(&p, p.picture))) goto bad;
    *out = p;
    if (why) *why = 0;
    return true;
bad:
    if (why) *why = msg;
    return false;
}
