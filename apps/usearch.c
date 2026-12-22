/* apps/usearch.c -- Universal Search core (pure; see usearch.h). */
#include "usearch.h"

/* ---- tiny string helpers (no libc in the freestanding build) --------------- */
static u32 s_len(const char *s) { u32 n = 0; while (s && s[n]) n++; return n; }
static char s_lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool s_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void s_cpy(char *dst, u32 cap, const char *src) {
    if (!cap) return;
    u32 i = 0;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}
void us_set(char *dst, u32 cap, const char *src) { s_cpy(dst, cap, src); }

/* ---- providers -------------------------------------------------------------- */
static us_provider_t s_prov[US_MAX_PROVIDERS];
static bool          s_prov_used[US_MAX_PROVIDERS];
static us_nl_hook_t  s_hook;
static void         *s_hook_ctx;
static u32           s_today;

int us_register_provider(const us_provider_t *p) {
    if (!p || !p->search || !p->name) return -1;
    for (int i = 0; i < US_MAX_PROVIDERS; i++) {
        if (!s_prov_used[i]) { s_prov[i] = *p; s_prov_used[i] = true; return i; }
    }
    return -1;
}
void us_unregister_provider(int h) {
    if (h >= 0 && h < US_MAX_PROVIDERS) s_prov_used[h] = false;
}
u32 us_provider_count(void) {
    u32 n = 0;
    for (int i = 0; i < US_MAX_PROVIDERS; i++) if (s_prov_used[i]) n++;
    return n;
}
void us_providers_reset(void) { for (int i = 0; i < US_MAX_PROVIDERS; i++) s_prov_used[i] = false; }
void us_set_nl_hook(us_nl_hook_t hook, void *ctx) { s_hook = hook; s_hook_ctx = ctx; }

/* ---- days ------------------------------------------------------------------- */
u32 us_day_number(u32 y, u32 m, u32 d) {
    /* days from civil (Howard Hinnant), rebased to 2000-01-01. */
    i32 yy = (i32)y - (m <= 2 ? 1 : 0);
    i32 era = (yy >= 0 ? yy : yy - 399) / 400;
    u32 yoe = (u32)(yy - era * 400);
    u32 doy = (153u * (m + (m > 2 ? (u32)-3 : 9u)) + 2u) / 5u + d - 1u;
    u32 doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    i32 days = era * 146097 + (i32)doe - 719468;   /* since 1970-01-01 */
    return (u32)(days - 10957);                    /* 2000-01-01 = 10957 */
}
void us_set_today(u32 d) { s_today = d; }
u32  us_today(void) { return s_today; }

/* ---- fuzzy match ------------------------------------------------------------ */
/* Score one word against target. 0 = no match. */
static i32 word_score(const char *w, u32 wn, const char *t, u32 tn) {
    if (wn == 0) return 1;
    if (wn > tn) return 0;
    /* substring first (best position wins) */
    i32 best = 0;
    for (u32 i = 0; i + wn <= tn; i++) {
        u32 k = 0;
        while (k < wn && s_lc(t[i + k]) == w[k]) k++;
        if (k != wn) continue;
        i32 sc = 220 + (i32)wn * 12;
        if (i == 0) sc += 180;
        else {
            char p = t[i - 1];
            if (p == ' ' || p == '-' || p == '_' || p == '/' || p == '.' || p == ':') sc += 110;
        }
        if (wn == tn) sc += 250;
        if (sc > best) best = sc;
        if (i == 0) break;
    }
    if (best) return best - (i32)(tn - wn);   /* prefer shorter targets */
    /* subsequence: only for 3+ letter words, so "ab" doesn't match half the disk */
    if (wn < 3) return 0;
    u32 ti = 0, wi = 0, run = 0; i32 sc = 60;
    u32 first = 0xFFFFFFFFu;
    while (ti < tn && wi < wn) {
        if (s_lc(t[ti]) == w[wi]) {
            if (first == 0xFFFFFFFFu) first = ti;
            run++; sc += 8 + (i32)run * 6;
            if (ti == 0 || t[ti - 1] == ' ' || t[ti - 1] == '-' || t[ti - 1] == '_') sc += 20;
            wi++;
        } else run = 0;
        ti++;
    }
    if (wi != wn) return 0;
    sc -= (i32)(ti - wn) ;
    return sc > 1 ? sc : 1;
}

i32 us_match(const char *pattern, const char *target) {
    if (!pattern || !target) return 0;
    u32 tn = s_len(target);
    i32 total = 0; u32 words = 0;
    const char *p = pattern;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        u32 n = 0;
        while (p[n] && p[n] != ' ') n++;
        char w[40];
        u32 m = n < sizeof w - 1 ? n : (u32)sizeof w - 1;
        for (u32 i = 0; i < m; i++) w[i] = s_lc(p[i]);
        i32 s = word_score(w, m, target, tn);
        if (s <= 0) return 0;
        total += s; words++;
        p += n;
    }
    if (!words) return 1;
    i32 avg = total / (i32)words;
    return avg > 0 ? avg : 1;
}

i32 us_match_any(const char *pattern, const char *const *targets) {
    i32 best = 0;
    for (u32 i = 0; targets && targets[i]; i++) {
        i32 s = us_match(pattern, targets[i]);
        /* later targets (keywords) count a little less than the title */
        if (i) s = s * 3 / 4;
        if (s > best) best = s;
    }
    return best;
}

/* ---- sink / ranking --------------------------------------------------------- */
struct us_sink {
    us_result_t *items;
    u32          n, max;
    u8           provider;
    i32          boost;
    const us_query_t *q;
};

void us_result_init(us_result_t *r, u8 kind) {
    r->kind = kind; r->provider = 0; r->nact = 1; r->glyph = US_GLYPH_NONE;
    r->act[0] = "Open"; r->act[1] = NULL; r->act[2] = NULL;
    r->score = 0; r->id = 0;
    r->title[0] = r->subtitle[0] = r->payload[0] = '\0';
}

static bool same_target(const us_result_t *a, const us_result_t *b) {
    if (a->kind != b->kind) return false;
    if (a->payload[0] || b->payload[0]) return s_eq(a->payload, b->payload);
    return s_eq(a->title, b->title);
}

void us_emit(us_sink_t *s, const us_result_t *r) {
    if (!s || !r || r->score <= 0 || r->kind >= US_K_COUNT) return;
    /* A kind the grammar did not ask for is dropped -- except an action whose
     * title holds every typed word: "new note" reads as a text-file filter
     * ("note"), but the user clearly means the "New note" command. */
    if (!(s->q->kinds & US_KIND_BIT(r->kind)) &&
        !(r->kind == US_K_ACTION && us_match(s->q->raw, r->title) > 0)) return;
    i32 sc = r->score + s->boost;
    if (s->q->restricted) sc += 300;   /* the user asked for this kind */
    if (sc < 1) sc = 1;
    for (u32 i = 0; i < s->n; i++) {
        if (same_target(&s->items[i], r)) {
            if (sc <= s->items[i].score) return;
            /* better duplicate: drop the old one, re-insert below */
            for (u32 j = i; j + 1 < s->n; j++) s->items[j] = s->items[j + 1];
            s->n--;
            break;
        }
    }
    u32 pos = s->n;
    while (pos > 0 && s->items[pos - 1].score < sc) pos--;
    if (pos >= s->max) return;
    u32 last = s->n < s->max ? s->n : s->max - 1;
    for (u32 j = last; j > pos; j--) s->items[j] = s->items[j - 1];
    s->items[pos] = *r;
    s->items[pos].score = sc;
    s->items[pos].provider = s->provider;
    if (s->items[pos].nact == 0) { s->items[pos].nact = 1; s->items[pos].act[0] = "Open"; }
    if (s->n < s->max) s->n++;
}

/* ---- parser ----------------------------------------------------------------- */
#define MAXW 16
#define WLEN 24
typedef struct { char s[WLEN]; bool used; } word_t;

static bool w_is(const word_t *w, const char *a) { return !w->used && s_eq(w->s, a); }
static bool w_in(const word_t *w, const char *const *list) {
    if (w->used) return false;
    for (u32 i = 0; list[i]; i++) if (s_eq(w->s, list[i])) return true;
    return false;
}
static bool w_num(const word_t *w, i32 *out) {
    if (w->used || !w->s[0]) return false;
    i32 v = 0;
    for (u32 i = 0; w->s[i]; i++) {
        if (w->s[i] < '0' || w->s[i] > '9' || i > 3) return false;
        v = v * 10 + (w->s[i] - '0');
    }
    *out = v; return true;
}

static const char *const K_SET[]  = { "settings", "setting", "preferences", "prefs", "options", NULL };
static const char *const K_APP[]  = { "app", "apps", "application", "applications", "program", "programs", NULL };
static const char *const K_FILE[] = { "file", "files", "folder", "folders", NULL };
static const char *const K_HIST[] = { "history", "visited", "websites", "website", "sites", "pages", NULL };
static const char *const K_CMD[]  = { "command", "commands", "cmd", "cmds", NULL };
static const char *const X_IMG[]  = { "image", "images", "picture", "pictures", "photo", "photos", "pics", "pic", "screenshots", NULL };
static const char *const X_CODE[] = { "code", "source", "script", "scripts", NULL };
static const char *const X_TEXT[] = { "text", "txt", "notes", "note", NULL };
static const char *const X_DOC[]  = { "document", "documents", "doc", "docs", NULL };
static const char *const VERBS[]  = { "open", "launch", "start", "run", "show", "find", "search", "look", "go", "goto", "switch", NULL };
static const char *const OPENV[]  = { "open", "launch", "start", "go", "goto", "switch", NULL };
static const char *const STOPS[]  = { "from", "the", "my", "me", "of", "for", "in", "on", "a", "an", "all", "since", "that", "were", "was",
                                      "created", "modified", "edited", "made", "opened", "to", "up", "with", "named", "called", "i", "visited", NULL };

void us_parse(const char *raw, us_query_t *q) {
    kmemset(q, 0, sizeof *q);
    q->kinds = US_KIND_ALL;
    q->day_lo = q->day_hi = US_DAY_ANY;
    s_cpy(q->raw, sizeof q->raw, raw ? raw : "");

    word_t w[MAXW]; u32 nw = 0;
    {
        const char *p = q->raw;
        while (*p && nw < MAXW) {
            while (*p == ' ') p++;
            if (!*p) break;
            u32 n = 0;
            while (p[n] && p[n] != ' ') n++;
            u32 m = n < WLEN - 1 ? n : WLEN - 1;
            for (u32 i = 0; i < m; i++) w[nw].s[i] = s_lc(p[i]);
            w[nw].s[m] = '\0'; w[nw].used = false;
            nw++; p += n;
        }
        /* anything past MAXW words is kept verbatim as text */
    }
    const char *tail = NULL;
    if (nw == MAXW) { /* find the raw tail after the 16th word */
        const char *p = q->raw; u32 c = 0;
        while (*p && c < MAXW) { while (*p == ' ') p++; while (*p && *p != ' ') p++; c++; }
        tail = p;
    }

    bool structured = false, verb = false;
    u32 struct_words = 0, time_hits = 0;
    bool sole_struct_reverts = false; (void)sole_struct_reverts;
    u32 kinds = 0; u32 exts = 0; bool implied_file = false;
    i32 lo = US_DAY_ANY, hi = US_DAY_ANY;
    u32 doc_words = 0;

    /* verb at the front */
    if (nw > 1 && w_in(&w[0], VERBS)) {
        verb = true; q->verb_open = w_in(&w[0], OPENV) || w_is(&w[0], "run");
        w[0].used = true;
    }

    /* time expressions */
    for (u32 i = 0; i < nw; i++) {
        i32 n;
        if (w_is(&w[i], "today"))     { lo = hi = 0; w[i].used = true; time_hits++; }
        else if (w_is(&w[i], "yesterday")) { lo = hi = 1; w[i].used = true; time_hits++; }
        else if ((w_is(&w[i], "last") || w_is(&w[i], "past") || w_is(&w[i], "this")) && i + 1 < nw) {
            if (w_is(&w[i + 1], "week"))  { lo = 0; hi = 7;  w[i].used = w[i + 1].used = true; time_hits++; }
            else if (w_is(&w[i + 1], "month")) { lo = 0; hi = 30; w[i].used = w[i + 1].used = true; time_hits++; }
            else if (w_is(&w[i + 1], "day"))   { lo = 0; hi = 1;  w[i].used = w[i + 1].used = true; time_hits++; }
            else if (w_num(&w[i + 1], &n) && i + 2 < nw &&
                     (w_is(&w[i + 2], "days") || w_is(&w[i + 2], "day") || w_is(&w[i + 2], "weeks") || w_is(&w[i + 2], "week"))) {
                bool wk = w[i + 2].s[0] == 'w' && w[i + 2].s[1] == 'e';
                lo = 0; hi = wk ? n * 7 : n;
                w[i].used = w[i + 1].used = w[i + 2].used = true; time_hits++;
            }
        } else if (w_num(&w[i], &n) && i + 2 < nw &&
                   (w_is(&w[i + 1], "days") || w_is(&w[i + 1], "day")) && w_is(&w[i + 2], "ago")) {
            lo = hi = n; w[i].used = w[i + 1].used = w[i + 2].used = true; time_hits++;
        } else if (w_in(&w[i], (const char *const[]){ "recent", "recently", "latest", "newest", NULL })) {
            q->recent = true; w[i].used = true; struct_words++;
        }
    }

    /* kind and type words */
    for (u32 i = 0; i < nw; i++) {
        if (w_in(&w[i], K_SET))  { kinds |= US_KIND_BIT(US_K_SETTING); w[i].used = true; struct_words++; }
        else if (w_in(&w[i], K_APP))  { kinds |= US_KIND_BIT(US_K_APP); w[i].used = true; struct_words++; }
        else if (w_in(&w[i], K_FILE)) { kinds |= US_KIND_BIT(US_K_FILE); w[i].used = true; struct_words++; }
        else if (w_in(&w[i], K_HIST)) { kinds |= US_KIND_BIT(US_K_HISTORY); w[i].used = true; struct_words++;
            if (w_is(&w[i], "history")) kinds |= US_KIND_BIT(US_K_COMMAND); }
        else if (w_in(&w[i], K_CMD))  { kinds |= US_KIND_BIT(US_K_COMMAND); w[i].used = true; struct_words++; }
        else if (w_in(&w[i], X_IMG))  { exts |= US_X_IMAGE; implied_file = true; w[i].used = true; struct_words++; }
        else if (w_in(&w[i], X_CODE)) { exts |= US_X_CODE;  implied_file = true; w[i].used = true; struct_words++; }
        else if (w_in(&w[i], X_TEXT)) { exts |= US_X_TEXT;  implied_file = true; w[i].used = true; struct_words++; }
        else if (w_in(&w[i], X_DOC))  { exts |= US_X_DOC | US_X_TEXT; implied_file = true; w[i].used = true; struct_words++; doc_words++; }
    }
    (void)doc_words;
    for (u32 i = 0; i < nw; i++) {               /* "terminal commands", "browser history" */
        bool c = (kinds & US_KIND_BIT(US_K_COMMAND)) && (w_is(&w[i], "terminal") || w_is(&w[i], "shell"));
        bool h = (kinds & US_KIND_BIT(US_K_HISTORY)) && (w_is(&w[i], "browser") || w_is(&w[i], "web"));
        if (c || h) { w[i].used = true; struct_words++; }
    }
    if (implied_file) kinds |= US_KIND_BIT(US_K_FILE);
    if (time_hits && !(kinds & ~US_KIND_BIT(US_K_FILE)) ) kinds |= US_KIND_BIT(US_K_FILE);
    if (time_hits && !kinds) kinds = US_KIND_BIT(US_K_FILE) | US_KIND_BIT(US_K_HISTORY);

    /* stop words only matter once some grammar fired */
    u32 plain = 0;
    for (u32 i = 0; i < nw; i++) if (!w[i].used && !w_in(&w[i], STOPS)) plain++;

    /* A lone "settings"/"files"/"photos"/... is an app name, not grammar. */
    if (plain == 0 && time_hits == 0 && struct_words == 1 && !q->recent) {
        for (u32 i = 0; i < nw; i++) w[i].used = false;
        w[0].used = verb;           /* the verb stays stripped */
        kinds = 0; exts = 0; struct_words = 0;
    } else if (q->recent) {
        /* "recent" with nothing else: files by recency */
        if (!kinds) kinds = US_KIND_BIT(US_K_FILE) | US_KIND_BIT(US_K_HISTORY);
    }
    structured = (kinds != 0) || time_hits || q->recent || exts;
    if (structured) {
        for (u32 i = 0; i < nw; i++) if (!w[i].used && w_in(&w[i], STOPS)) w[i].used = true;
    } else if (verb) {
        for (u32 i = 0; i < nw; i++) if (!w[i].used && w_in(&w[i], STOPS) && i == 1) w[i].used = true;   /* "go to X" */
    }

    /* "files that mention X" etc. are out of scope; remaining words are text. */
    u32 o = 0;
    for (u32 i = 0; i < nw; i++) {
        if (w[i].used) continue;
        u32 n = s_len(w[i].s);
        if (o + n + 2 >= sizeof q->text) break;
        if (o) q->text[o++] = ' ';
        for (u32 k = 0; k < n; k++) q->text[o++] = w[i].s[k];
        q->text[o] = '\0';
    }
    if (tail && *tail) {
        u32 n = s_len(tail);
        if (o && o + 1 < sizeof q->text) q->text[o++] = ' ';
        for (u32 k = 0; k < n && o + 1 < sizeof q->text; k++) q->text[o++] = s_lc(tail[k]);
        q->text[o] = '\0';
    }

    q->exts = exts;
    q->day_lo = lo; q->day_hi = hi;
    if (kinds) { q->kinds = kinds; q->restricted = true; }
    q->nl = structured || verb;
    if (!structured && !verb) s_cpy(q->text, sizeof q->text, q->raw);   /* untouched, keeps case */

    if (s_hook) {
        if (s_hook(q->raw, q, s_hook_ctx)) q->nl = true;
        if (!q->kinds) q->kinds = US_KIND_ALL;
    }
}

/* ---- search driver ---------------------------------------------------------- */
u32 us_search(const char *raw, us_result_t *out, u32 max, us_query_t *parsed) {
    us_query_t q;
    us_parse(raw, &q);
    if (parsed) *parsed = q;
    if (max > US_MAX_RESULTS) max = US_MAX_RESULTS;
    us_sink_t sink = { out, 0, max, 0, 0, &q };
    for (int i = 0; i < US_MAX_PROVIDERS; i++) {
        if (!s_prov_used[i]) continue;
        sink.provider = (u8)i;
        sink.boost = s_prov[i].boost;
        s_prov[i].search(&q, &sink, s_prov[i].ctx);
    }
    return sink.n;
}

bool us_activate(const us_result_t *r, u32 act) {
    if (!r || r->provider >= US_MAX_PROVIDERS || !s_prov_used[r->provider]) return false;
    const us_provider_t *p = &s_prov[r->provider];
    if (!p->activate) return false;
    if (act >= r->nact) act = 0;
    return p->activate(r, act, p->ctx);
}

/* ---- file index -------------------------------------------------------------- */
typedef struct {
    char name[US_NAME_MAX];
    char path[US_PATH_MAX];
    u8   is_dir, ext, seen, pad;
    i32  first_day;
} idx_t;
static idx_t s_idx[US_INDEX_MAX];
static u32   s_idx_n, s_idx_hint;

u32 us_ext_class(const char *name) {
    u32 n = s_len(name), dot = n;
    for (u32 i = 0; i < n; i++) if (name[i] == '.') dot = i;
    if (dot >= n) return 0;
    char e[8]; u32 m = 0;
    for (u32 i = dot + 1; i < n && m < 7; i++) e[m++] = s_lc(name[i]);
    e[m] = '\0';
    static const char *const img[]  = { "png", "bmp", "qoi", "tga", "jpg", "jpeg", "gif", "svg", NULL };
    static const char *const text[] = { "txt", "md", "log", "cfg", "ini", "conf", "csv", NULL };
    static const char *const code[] = { "c", "h", "cl", "js", "py", "asm", "sh", "json", "html", "css", "care", NULL };
    static const char *const doc[]  = { "doc", "pdf", "rtf", "odt", "note", NULL };
    for (u32 i = 0; img[i]; i++)  if (s_eq(e, img[i]))  return US_X_IMAGE;
    for (u32 i = 0; text[i]; i++) if (s_eq(e, text[i])) return US_X_TEXT;
    for (u32 i = 0; code[i]; i++) if (s_eq(e, code[i])) return US_X_CODE;
    for (u32 i = 0; doc[i]; i++)  if (s_eq(e, doc[i]))  return US_X_DOC;
    return 0;
}

void us_index_reset(void) { s_idx_n = 0; s_idx_hint = 0; }
void us_index_begin(void) { for (u32 i = 0; i < s_idx_n; i++) s_idx[i].seen = 0; s_idx_hint = 0; }

bool us_index_add(const char *path, const char *name, bool is_dir, i32 day) {
    if (!path || !name || !path[0]) return false;
    u32 found = US_INDEX_MAX;
    for (u32 k = 0; k < s_idx_n && k < 4; k++) {            /* DFS order: usually right at the hint */
        u32 i = s_idx_hint + k;
        if (i < s_idx_n && s_eq(s_idx[i].path, path)) { found = i; break; }
    }
    if (found == US_INDEX_MAX)
        for (u32 i = 0; i < s_idx_n; i++) if (s_eq(s_idx[i].path, path)) { found = i; break; }
    if (found == US_INDEX_MAX) {
        if (s_idx_n >= US_INDEX_MAX) return false;
        found = s_idx_n++;
        idx_t *e = &s_idx[found];
        s_cpy(e->path, sizeof e->path, path);
        e->first_day = day < 0 ? (i32)s_today : day;
    }
    idx_t *e = &s_idx[found];
    s_cpy(e->name, sizeof e->name, name);
    e->is_dir = is_dir ? 1 : 0;
    e->ext = (u8)(is_dir ? 0 : us_ext_class(name));
    e->seen = 1;
    s_idx_hint = found + 1;
    return true;
}

void us_index_end(void) {
    u32 o = 0;
    for (u32 i = 0; i < s_idx_n; i++) if (s_idx[i].seen) { if (o != i) s_idx[o] = s_idx[i]; o++; }
    s_idx_n = o; s_idx_hint = 0;
}
u32 us_index_count(void) { return s_idx_n; }

void us_index_search(const us_query_t *q, us_sink_t *out) {
    bool has_text = q->text[0] != '\0';
    bool filtered = q->exts || q->day_lo != US_DAY_ANY || q->recent;
    bool asked = (q->kinds & US_KIND_BIT(US_K_FILE)) && q->restricted;
    if (!has_text && !filtered && !asked) {
        /* idle: offer the 4 most recently seen files so the box isn't blank */
        if (q->raw[0]) return;
    }
    u32 emitted_idle = 0;
    for (u32 pass = 0; pass < 1; pass++)
    for (u32 ri = 0; ri < s_idx_n; ri++) {
        /* newest first: later entries were discovered later */
        const idx_t *e = &s_idx[s_idx_n - 1 - ri];
        i32 age = (i32)s_today - e->first_day; if (age < 0) age = 0;
        if (q->exts) { if (e->is_dir || !(q->exts & e->ext)) continue; }
        if (q->day_lo != US_DAY_ANY && (age < q->day_lo || age > q->day_hi)) continue;
        i32 sc;
        if (has_text) {
            sc = us_match(q->text, e->name);
            i32 sp = us_match(q->text, e->path) / 3;
            if (sp > sc) sc = sp;
            if (sc <= 0) continue;
        } else if (filtered || asked) {
            sc = 60;
        } else {
            if (e->is_dir || emitted_idle >= 4) continue;
            emitted_idle++; sc = 20;
        }
        if (q->recent || q->day_lo != US_DAY_ANY) { i32 b = 160 - age * 12; if (b > 0) sc += b; }
        if (e->is_dir) sc -= 15;
        us_result_t r; us_result_init(&r, US_K_FILE);
        s_cpy(r.title, sizeof r.title, e->name);
        s_cpy(r.subtitle, sizeof r.subtitle, e->path);
        s_cpy(r.payload, sizeof r.payload, e->path);
        r.id = (u32)(s_idx_n - 1 - ri);
        r.score = sc > 0 ? sc : 1;
        if (e->is_dir) { r.nact = 2; r.act[0] = "Open"; r.act[1] = "Copy Path"; }
        else { r.nact = 3; r.act[0] = "Open"; r.act[1] = "Reveal in Files"; r.act[2] = "Copy Path"; }
        us_emit(out, &r);
    }
}

/* ---- command + history rings ------------------------------------------------ */
#define CMD_N 64
#define URL_N 64
static char s_cmd[CMD_N][128];
static u32  s_cmd_n;                         /* valid entries, newest at index 0 */
static char s_url[URL_N][US_PAYLOAD_MAX];
static char s_ttl[URL_N][48];
static i32  s_uday[URL_N];
static u32  s_url_n;

void us_note_command(const char *line) {
    if (!line) return;
    while (*line == ' ') line++;
    if (!*line) return;
    u32 at = s_cmd_n;
    for (u32 i = 0; i < s_cmd_n; i++) if (s_eq(s_cmd[i], line)) { at = i; break; }
    if (at == s_cmd_n) { if (s_cmd_n < CMD_N) s_cmd_n++; at = s_cmd_n - 1; }
    for (u32 i = at; i > 0; i--) s_cpy(s_cmd[i], sizeof s_cmd[i], s_cmd[i - 1]);
    s_cpy(s_cmd[0], sizeof s_cmd[0], line);
}

void us_note_url(const char *url, const char *title) {
    if (!url || !*url) return;
    u32 len = 0; while (url[len]) len++;
    if (len >= US_PAYLOAD_MAX) return;                  /* half an address opens another page */
    u32 at = s_url_n;
    for (u32 i = 0; i < s_url_n; i++) if (s_eq(s_url[i], url)) { at = i; break; }
    if (at == s_url_n) { if (s_url_n < URL_N) s_url_n++; at = s_url_n - 1; }
    for (u32 i = at; i > 0; i--) {
        s_cpy(s_url[i], sizeof s_url[i], s_url[i - 1]);
        s_cpy(s_ttl[i], sizeof s_ttl[i], s_ttl[i - 1]);
        s_uday[i] = s_uday[i - 1];
    }
    s_cpy(s_url[0], sizeof s_url[0], url);
    s_cpy(s_ttl[0], sizeof s_ttl[0], title ? title : "");
    s_uday[0] = (i32)s_today;
}

void us_command_search(const us_query_t *q, us_sink_t *out) {
    bool has_text = q->text[0] != '\0';
    if (!has_text && !q->restricted) return;            /* idle: not worth the noise */
    for (u32 i = 0; i < s_cmd_n; i++) {
        i32 sc = has_text ? us_match(q->text, s_cmd[i]) : 40;
        if (sc <= 0) continue;
        sc += (i32)(CMD_N - i) / 4;                     /* recency */
        us_result_t r; us_result_init(&r, US_K_COMMAND);
        s_cpy(r.title, sizeof r.title, s_cmd[i]);
        s_cpy(r.subtitle, sizeof r.subtitle, "Recent terminal command");
        s_cpy(r.payload, sizeof r.payload, s_cmd[i]);
        r.nact = 2; r.act[0] = "Run in Terminal"; r.act[1] = "Copy";
        r.id = i; r.score = sc;
        us_emit(out, &r);
    }
}

void us_history_search(const us_query_t *q, us_sink_t *out) {
    bool has_text = q->text[0] != '\0';
    if (!has_text && !q->restricted && q->day_lo == US_DAY_ANY) return;
    for (u32 i = 0; i < s_url_n; i++) {
        i32 age = (i32)s_today - s_uday[i]; if (age < 0) age = 0;
        if (q->day_lo != US_DAY_ANY && (age < q->day_lo || age > q->day_hi)) continue;
        i32 sc;
        if (has_text) {
            sc = us_match(q->text, s_ttl[i]);
            i32 s2 = us_match(q->text, s_url[i]);
            if (s2 > sc) sc = s2;
        } else sc = 40;
        if (sc <= 0) continue;
        sc += (i32)(URL_N - i) / 4;
        us_result_t r; us_result_init(&r, US_K_HISTORY);
        s_cpy(r.title, sizeof r.title, s_ttl[i][0] ? s_ttl[i] : s_url[i]);
        s_cpy(r.subtitle, sizeof r.subtitle, s_url[i]);
        s_cpy(r.payload, sizeof r.payload, s_url[i]);
        r.nact = 2; r.act[0] = "Open in Browser"; r.act[1] = "Copy URL";
        r.id = i; r.score = sc;
        us_emit(out, &r);
    }
}

/* ---- calculator --------------------------------------------------------------- */
typedef struct { const char *p; bool err; u32 depth; } cp_t;
static void c_ws(cp_t *c) { while (*c->p == ' ') c->p++; }
static i64 c_expr(cp_t *c);
static i64 c_atom(cp_t *c) {
    c_ws(c);
    if (*c->p == '-') { c->p++; return -c_atom(c); }
    if (*c->p == '+') { c->p++; return c_atom(c); }
    if (*c->p == '(') {
        if (++c->depth > 16) { c->err = true; return 0; }
        c->p++; i64 v = c_expr(c); c_ws(c);
        if (*c->p != ')') c->err = true; else c->p++;
        c->depth--; return v;
    }
    if (*c->p < '0' || *c->p > '9') { c->err = true; return 0; }
    i64 v = 0; u32 digits = 0;
    while (*c->p >= '0' && *c->p <= '9') { v = v * 10 + (*c->p - '0'); c->p++; if (++digits > 15) { c->err = true; return 0; } }
    return v;
}
static i64 c_term(cp_t *c) {
    i64 v = c_atom(c);
    for (;;) {
        c_ws(c);
        char o = *c->p;
        if (o != '*' && o != '/' && o != '%' && o != 'x') return v;
        c->p++;
        i64 r = c_atom(c);
        if (o == '*' || o == 'x') v *= r;
        else { if (r == 0) { c->err = true; return 0; } v = (o == '/') ? v / r : v % r; }
        if (v > 4000000000000000LL || v < -4000000000000000LL) { c->err = true; return 0; }
    }
}
static i64 c_expr(cp_t *c) {
    i64 v = c_term(c);
    for (;;) {
        c_ws(c);
        char o = *c->p;
        if (o != '+' && o != '-') return v;
        c->p++;
        i64 r = c_term(c);
        v = (o == '+') ? v + r : v - r;
    }
}
bool us_calc(const char *expr, i64 *out) {
    if (!expr) return false;
    bool op = false, digit = false;
    for (const char *p = expr; *p; p++) {
        if (*p >= '0' && *p <= '9') digit = true;
        else if (*p == '+' || *p == '*' || *p == '/' || *p == '%' || *p == 'x' || (*p == '-' && digit)) op = true;
        else if (*p != ' ' && *p != '(' && *p != ')' && *p != '-') return false;
    }
    if (!op || !digit) return false;
    cp_t c = { expr, false, 0 };
    i64 v = c_expr(&c);
    c_ws(&c);
    if (c.err || *c.p) return false;
    *out = v;
    return true;
}

/* ---- decimal calculator (fixed point, 6 decimals) ----------------------------- */
#define DC_S   1000000LL                     /* scale: 1.0 */
#define DC_LIM 1000000000000000000LL         /* 1e12 in fixed point */
typedef struct { const char *p; bool err; u32 depth; } dp_t;
static void d_ws(dp_t *c) { while (*c->p == ' ') c->p++; }
static i64 d_chk(dp_t *c, i64 v) { if (v > DC_LIM || v < -DC_LIM) c->err = true; return v; }
static u64 d_abs(i64 v) { return v < 0 ? (u64)(-v) : (u64)v; }

static i64 d_mul(dp_t *c, i64 a, i64 b) {
    bool neg = (a < 0) != (b < 0);
    u64 x = d_abs(a), y = d_abs(b);
    u64 xi = x / DC_S, xf = x % DC_S, yi = y / DC_S, yf = y % DC_S;
    /* x*y/S = xi*yi*S + xi*yf + xf*yi + xf*yf/S, each term bounded by 1e18 */
    if (xi && yi > (u64)DC_LIM / DC_S / xi) { c->err = true; return 0; }
    u64 r = xi * yi * DC_S;
    u64 t1 = xi * yf, t2 = xf * yi, t3 = (xf * yf + DC_S / 2) / DC_S;
    r += t1 + t2 + t3;
    if (r > (u64)DC_LIM) { c->err = true; return 0; }
    return neg ? -(i64)r : (i64)r;
}
static i64 d_div(dp_t *c, i64 a, i64 b) {
    if (b == 0) { c->err = true; return 0; }
    bool neg = (a < 0) != (b < 0);
    u64 x = d_abs(a), y = d_abs(b);
    u64 q = x / y, r = x % y;
    if (q > (u64)DC_LIM / DC_S) { c->err = true; return 0; }
    u64 f = 0;
    for (int k = 0; k < 6; k++) { r *= 10; f = f * 10 + r / y; r %= y; }
    r *= 10; if (r / y >= 5) f++;            /* round the 7th digit */
    u64 v = q * DC_S + f;
    if (v > (u64)DC_LIM) { c->err = true; return 0; }
    return neg ? -(i64)v : (i64)v;
}
static i64 d_expr(dp_t *c);
static i64 d_atom(dp_t *c) {
    d_ws(c);
    if (*c->p == '-') { c->p++; return -d_atom(c); }
    if (*c->p == '+') { c->p++; return d_atom(c); }
    if (*c->p == '(') {
        if (++c->depth > 16) { c->err = true; return 0; }
        c->p++; i64 v = d_expr(c); d_ws(c);
        if (*c->p != ')') c->err = true; else c->p++;
        c->depth--; return v;
    }
    if ((*c->p < '0' || *c->p > '9') && *c->p != '.') { c->err = true; return 0; }
    u64 ip = 0, fp = 0; u32 id = 0, fd = 0;
    while (*c->p >= '0' && *c->p <= '9') { ip = ip * 10 + (u64)(*c->p - '0'); c->p++; if (++id > 13) { c->err = true; return 0; } }
    if (*c->p == '.') {
        c->p++;
        while (*c->p >= '0' && *c->p <= '9') { if (fd < 6) { fp = fp * 10 + (u64)(*c->p - '0'); fd++; } c->p++; }
    }
    if (!id && !fd) { c->err = true; return 0; }
    while (fd < 6) { fp *= 10; fd++; }
    if (ip > 1000000000000ULL) { c->err = true; return 0; }
    return (i64)(ip * DC_S + fp);
}
static i64 d_pow(dp_t *c) {                  /* a ^ n, n a whole number 0..64 (or negative) */
    i64 b = d_atom(c);
    d_ws(c);
    if (*c->p != '^') return b;
    c->p++;
    i64 e = d_pow(c);                        /* right associative */
    if (c->err) return 0;
    if (e % DC_S) { c->err = true; return 0; }
    i64 n = e / DC_S; bool inv = n < 0; if (inv) n = -n;
    if (n > 64) { c->err = true; return 0; }
    i64 r = DC_S;
    for (i64 k = 0; k < n && !c->err; k++) r = d_mul(c, r, b);
    return inv ? d_div(c, DC_S, r) : r;
}
static i64 d_term(dp_t *c) {
    i64 v = d_pow(c);
    for (;;) {
        d_ws(c);
        char o = *c->p;
        if (o != '*' && o != '/' && o != '%' && o != 'x' && o != 'X') return v;
        c->p++;
        i64 r = d_pow(c);
        if (c->err) return 0;
        if (o == '*' || o == 'x' || o == 'X') v = d_mul(c, v, r);
        else if (o == '/') v = d_div(c, v, r);
        else { if (r == 0) { c->err = true; return 0; } v = v % r; }
        if (c->err) return 0;
    }
}
static i64 d_expr(dp_t *c) {
    i64 v = d_term(c);
    for (;;) {
        d_ws(c);
        char o = *c->p;
        if (o != '+' && o != '-') return v;
        c->p++;
        i64 r = d_term(c);
        v = d_chk(c, (o == '+') ? v + r : v - r);
        if (c->err) return 0;
    }
}

bool us_calc_str(const char *expr, char *out, u32 cap, bool group) {
    if (!out || cap < 2) return false;
    out[0] = '\0';
    if (!expr) return false;
    while (*expr == ' ' || *expr == '=') expr++;
    /* Only calculator characters, at least one digit and one binary operator
     * after a digit (so "-5" or "42" alone are not answers). */
    bool op = false, digit = false;
    for (const char *p = expr; *p; p++) {
        char ch = *p;
        if (ch >= '0' && ch <= '9') digit = true;
        else if (ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%' || ch == '^' || ch == 'x' || ch == 'X') { if (digit) op = true; }
        else if (ch != ' ' && ch != '(' && ch != ')' && ch != '.') return false;
    }
    if (!op || !digit) return false;
    dp_t c = { expr, false, 0 };
    i64 v = d_expr(&c);
    d_ws(&c);
    if (c.err || *c.p) return false;
    bool neg = v < 0;
    u64 a = d_abs(v), ip = a / DC_S, fp = a % DC_S;
    char ib[32]; u32 n = 0;
    do {
        if (group && n && (n % 4) == 3) ib[n++] = ',';
        ib[n++] = (char)('0' + ip % 10); ip /= 10;
    } while (ip && n < 30);
    char fb[8]; u32 fn = 0;
    if (fp) {
        u64 d = DC_S / 10;
        while (d && fp) { fb[fn++] = (char)('0' + fp / d); fp %= d; d /= 10; }
    }
    u32 o = 0;
    if (neg && (a / DC_S || fn)) { if (o + 1 < cap) out[o++] = '-'; }
    while (n && o + 1 < cap) out[o++] = ib[--n];
    if (fn && o + 1 < cap) { out[o++] = '.'; for (u32 k = 0; k < fn && o + 1 < cap; k++) out[o++] = fb[k]; }
    out[o] = '\0';
    return true;
}
