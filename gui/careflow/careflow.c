/* gui/careflow/careflow.c -- CareFlow rule model, storage, matching, runner core. */
#include "careflow.h"

static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static void scopy(char *d, const char *s, u32 cap) {
    u32 i = 0;
    if (!cap) return;
    for (; s && s[i] && i + 1 < cap; i++) d[i] = s[i];
    d[i] = 0;
}
static void scat(char *d, const char *s, u32 cap) { u32 n = slen(d); scopy(d + n, s, cap > n ? cap - n : 0); }
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static void ucat(char *d, u32 v, u32 cap) {
    char t[12], r[12]; u32 n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (u32 i = 0; i < n; i++) r[i] = t[n - 1 - i];
    r[n] = 0; scat(d, r, cap);
}
static u32 atou(const char *s) { u32 v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (u32)(*s++ - '0'); return v; }

bool cf_ieq(const char *a, const char *b) {
    u32 i = 0;
    while (a[i] && lc(a[i]) == lc(b[i])) i++;
    return a[i] == b[i];
}
bool cf_icontains(const char *h, const char *n) {
    u32 nl = slen(n);
    if (!nl) return true;
    for (u32 i = 0; h[i]; i++) {
        u32 k = 0;
        while (k < nl && h[i + k] && lc(h[i + k]) == lc(n[k])) k++;
        if (k == nl) return true;
    }
    return false;
}

static const char *ext_of(const char *f) {
    const char *dot = NULL;
    for (const char *p = f; *p; p++) if (*p == '.') dot = p;
    return dot ? dot + 1 : "";
}
bool cf_ext_is(const char *file, const char *exts) {
    const char *e = ext_of(file);
    u32 el = slen(e);
    if (!el) return false;
    const char *p = exts;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '.') p++;
        const char *s = p;
        while (*p && *p != ',' && *p != ' ') p++;
        u32 l = (u32)(p - s);
        if (l == el) { u32 i = 0; while (i < l && lc(s[i]) == lc(e[i])) i++; if (i == l) return true; }
    }
    return false;
}

const char *cf_type_folder(const char *f) {
    if (cf_ext_is(f, "png,jpg,jpeg,gif,bmp,qoi,tga,webp,svg")) return "Images";
    if (cf_ext_is(f, "txt,md,pdf,doc,docx,rtf,odt,csv")) return "Documents";
    if (cf_ext_is(f, "mp3,wav,ogg,flac,m4a")) return "Audio";
    if (cf_ext_is(f, "mp4,mkv,avi,webm,mov")) return "Video";
    if (cf_ext_is(f, "zip,tar,gz,tgz,7z,xz,bz2")) return "Archives";
    if (cf_ext_is(f, "c,h,care,js,py,html,css,json,asm,sh")) return "Code";
    if (cf_ext_is(f, "pkg,carepkg,iso")) return "Packages";
    return "Other";
}

static const char *const TRIG_NAMES[CFT_COUNT] = { "(none)", "A file appears in a folder", "Every day at a time", "An app is launched" };
static const char *const COND_NAMES[CFC_COUNT] = { "(none)", "Extension is", "Name contains", "Name starts with", "Size over (KB)", "Size under (KB)" };
static const char *const ACT_NAMES[CFA_COUNT]  = { "(none)", "Move to folder", "Sort by file type", "Copy to folder", "Show a notification", "Open an app" };
const char *cf_trig_name(u32 k) { return k < CFT_COUNT ? TRIG_NAMES[k] : "?"; }
const char *cf_cond_name(u32 k) { return k < CFC_COUNT ? COND_NAMES[k] : "?"; }
const char *cf_act_name(u32 k)  { return k < CFA_COUNT ? ACT_NAMES[k] : "?"; }

/* ---- rules -------------------------------------------------------------- */
void cf_rule_clear(cf_rule_t *r) { char *p = (char *)r; for (u32 i = 0; i < sizeof *r; i++) p[i] = 0; r->enabled = true; }

int cf_set_add(cf_set_t *s, const cf_rule_t *r) {
    if (s->n >= CF_MAX_RULES) return -1;
    s->rules[s->n] = *r;
    return (int)s->n++;
}
void cf_set_remove(cf_set_t *s, u32 i) {
    if (i >= s->n) return;
    for (u32 j = i + 1; j < s->n; j++) s->rules[j - 1] = s->rules[j];
    s->n--;
}

void cf_template_sort_downloads(cf_rule_t *r, const char *dl) {
    cf_rule_clear(r);
    scopy(r->name, "Sort Downloads by type", CF_NAME);
    r->trig = CFT_FILE_APPEARS; scopy(r->targ, dl, CF_ARG);
    r->acts[0].kind = CFA_SORT_BY_TYPE; scopy(r->acts[0].arg, dl, CF_ARG);
    r->acts[1].kind = CFA_NOTIFY; scopy(r->acts[1].arg, "Sorted a new download", CF_ARG);
}
void cf_template_morning_notes(cf_rule_t *r) {
    cf_rule_clear(r);
    scopy(r->name, "Morning notes", CF_NAME);
    r->trig = CFT_TIME_DAILY; r->hour = 9; r->minute = 0;
    r->acts[0].kind = CFA_OPEN_APP; scopy(r->acts[0].arg, "Notes", CF_ARG);
    r->acts[1].kind = CFA_NOTIFY; scopy(r->acts[1].arg, "Good morning - time for your notes", CF_ARG);
}
void cf_template_big_files(cf_rule_t *r, const char *dl) {
    cf_rule_clear(r);
    scopy(r->name, "Flag big downloads", CF_NAME);
    r->trig = CFT_FILE_APPEARS; scopy(r->targ, dl, CF_ARG);
    r->conds[0].kind = CFC_SIZE_OVER_KB; r->conds[0].num = 10240;
    r->acts[0].kind = CFA_NOTIFY; scopy(r->acts[0].arg, "A big file (over 10 MB) arrived in Downloads", CF_ARG);
}

void cf_describe(const cf_rule_t *r, char *out, u32 cap) {
    out[0] = 0;
    scat(out, "When ", cap);
    if (r->trig == CFT_FILE_APPEARS) { scat(out, "a file appears in ", cap); scat(out, r->targ, cap); }
    else if (r->trig == CFT_TIME_DAILY) {
        scat(out, "it is ", cap);
        if (r->hour < 10) { scat(out, "0", cap); } ucat(out, r->hour, cap); scat(out, ":", cap);
        if (r->minute < 10) { scat(out, "0", cap); } ucat(out, r->minute, cap); scat(out, " each day", cap);
    } else if (r->trig == CFT_APP_LAUNCHED) { scat(out, r->targ, cap); scat(out, " is launched", cap); }
    else scat(out, "(no trigger)", cap);
    for (u32 i = 0; i < CF_MAX_CONDS; i++) if (r->conds[i].kind) {
        scat(out, i ? ", and " : ", if ", cap);
        scat(out, cf_cond_name(r->conds[i].kind), cap); scat(out, " ", cap);
        if (r->conds[i].kind >= CFC_SIZE_OVER_KB) ucat(out, r->conds[i].num, cap); else scat(out, r->conds[i].arg, cap);
    }
    bool first = true;
    for (u32 i = 0; i < CF_MAX_ACTIONS; i++) if (r->acts[i].kind) {
        scat(out, first ? ": " : ", then ", cap); first = false;
        scat(out, cf_act_name(r->acts[i].kind), cap);
        if (r->acts[i].arg[0]) { scat(out, " ", cap); scat(out, r->acts[i].arg, cap); }
    }
}

/* ---- matching ------------------------------------------------------------ */
bool cf_conds_match(const cf_rule_t *r, const char *file, u32 size) {
    for (u32 i = 0; i < CF_MAX_CONDS; i++) {
        const cf_cond_item_t *c = &r->conds[i];
        if (!c->kind) continue;
        bool ok = true;
        switch (c->kind) {
        case CFC_EXT_IS: ok = cf_ext_is(file, c->arg); break;
        case CFC_NAME_CONTAINS: ok = cf_icontains(file, c->arg); break;
        case CFC_NAME_STARTS: { u32 l = slen(c->arg), k = 0; while (k < l && lc(file[k]) == lc(c->arg[k])) k++; ok = k == l; break; }
        case CFC_SIZE_OVER_KB: ok = size > c->num * 1024u; break;
        case CFC_SIZE_UNDER_KB: ok = size < c->num * 1024u; break;
        default: break;
        }
        if (!ok) return false;
    }
    return true;
}

static bool folder_eq(const char *a, const char *b) {
    u32 la = slen(a), lb = slen(b);
    while (la > 1 && a[la - 1] == '/') la--;
    while (lb > 1 && b[lb - 1] == '/') lb--;
    if (la != lb) return false;
    for (u32 i = 0; i < la; i++) if (a[i] != b[i]) return false;
    return true;
}

bool cf_match(cf_rule_t *r, const cf_event_t *e) {
    if (!r->enabled || r->trig != e->trig) return false;
    switch (r->trig) {
    case CFT_FILE_APPEARS:
        return e->folder && e->file && folder_eq(r->targ, e->folder) && cf_conds_match(r, e->file, e->size);
    case CFT_APP_LAUNCHED:
        return e->app && cf_ieq(r->targ, e->app);
    case CFT_TIME_DAILY: {
        if (r->last_day == e->day) return false;
        u32 want = (u32)r->hour * 60u + r->minute, now = e->hour * 60u + e->minute;
        if (now < want) return false;
        r->last_day = e->day;
        return true;
    }
    default: return false;
    }
}

void cf_time_prime(cf_set_t *s, u32 hour, u32 minute, u32 day) {
    for (u32 i = 0; i < s->n; i++) {
        cf_rule_t *r = &s->rules[i];
        if (r->trig == CFT_TIME_DAILY && (u32)r->hour * 60u + r->minute <= hour * 60u + minute) r->last_day = day;
    }
}

/* ---- storage -------------------------------------------------------------
 * One rule per line, '|' separated:
 *   enabled|trig|targ|hour|minute|name|ck0|ca0|cn0|ck1|ca1|cn1|ak0|aa0|ak1|aa1|ak2|aa2
 * Lines starting with '#' are comments. '|' and newlines are stripped from text. */
static void put(char *out, u32 cap, const char *s) {
    char t[CF_ARG + 1]; u32 n = 0;
    for (u32 i = 0; s[i] && n < CF_ARG; i++) if (s[i] != '|' && s[i] != '\n' && s[i] != '\r') t[n++] = s[i];
    t[n] = 0;
    scat(out, t, cap);
}
u32 cf_save(const cf_set_t *s, char *out, u32 cap) {
    out[0] = 0;
    scat(out, "# CareFlow rules v1\n", cap);
    for (u32 i = 0; i < s->n; i++) {
        const cf_rule_t *r = &s->rules[i];
        scat(out, r->enabled ? "1|" : "0|", cap); ucat(out, r->trig, cap); scat(out, "|", cap);
        put(out, cap, r->targ); scat(out, "|", cap);
        ucat(out, r->hour, cap); scat(out, "|", cap); ucat(out, r->minute, cap); scat(out, "|", cap);
        put(out, cap, r->name);
        for (u32 c = 0; c < CF_MAX_CONDS; c++) {
            scat(out, "|", cap); ucat(out, r->conds[c].kind, cap); scat(out, "|", cap);
            put(out, cap, r->conds[c].arg); scat(out, "|", cap); ucat(out, r->conds[c].num, cap);
        }
        for (u32 a = 0; a < CF_MAX_ACTIONS; a++) {
            scat(out, "|", cap); ucat(out, r->acts[a].kind, cap); scat(out, "|", cap); put(out, cap, r->acts[a].arg);
        }
        scat(out, "\n", cap);
    }
    return slen(out);
}

bool cf_load(cf_set_t *s, const char *text, u32 len) {
    s->n = 0;
    u32 pos = 0;
    while (pos < len && s->n < CF_MAX_RULES) {
        char line[512]; u32 ln = 0;
        while (pos < len && text[pos] != '\n') { if (ln < sizeof line - 1) line[ln++] = text[pos]; pos++; }
        pos++;
        line[ln] = 0;
        if (ln && line[ln - 1] == '\r') line[--ln] = 0;
        if (!ln || line[0] == '#') continue;
        char *f[18]; u32 nf = 0;
        f[nf++] = line;
        for (u32 i = 0; i < ln && nf < 18; i++) if (line[i] == '|') { line[i] = 0; f[nf++] = &line[i + 1]; }
        if (nf != 18) continue;                                    /* damaged line: skip it */
        cf_rule_t r; cf_rule_clear(&r);
        r.enabled = f[0][0] == '1';
        u32 t = atou(f[1]); if (t >= CFT_COUNT) continue;
        r.trig = (u8)t;
        scopy(r.targ, f[2], CF_ARG);
        r.hour = (u8)(atou(f[3]) % 24); r.minute = (u8)(atou(f[4]) % 60);
        scopy(r.name, f[5], CF_NAME);
        for (u32 c = 0; c < CF_MAX_CONDS; c++) {
            u32 k = atou(f[6 + c * 3]); r.conds[c].kind = (u8)(k < CFC_COUNT ? k : 0);
            scopy(r.conds[c].arg, f[7 + c * 3], sizeof r.conds[c].arg); r.conds[c].num = atou(f[8 + c * 3]);
        }
        for (u32 a = 0; a < CF_MAX_ACTIONS; a++) {
            u32 k = atou(f[12 + a * 2]); r.acts[a].kind = (u8)(k < CFA_COUNT ? k : 0);
            scopy(r.acts[a].arg, f[13 + a * 2], CF_ARG);
        }
        cf_set_add(s, &r);
    }
    return true;
}

/* ---- runner core ---------------------------------------------------------- */
static void join(char *out, u32 cap, const char *base, const char *leaf) {
    scopy(out, base, cap);
    u32 n = slen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = 0;
    if (leaf && leaf[0]) { if (n != 1) scat(out, "/", cap); scat(out, leaf, cap); }
}
static void resolve_dir(char *out, u32 cap, const char *arg, const char *home) {
    if (arg[0] == '/') scopy(out, arg, cap);
    else join(out, cap, home, arg);
}

u32 cf_execute(const cf_rule_t *r, const cf_event_t *e, const cf_ops_t *ops, const char *home) {
    u32 done = 0;
    char dest[CF_ARG + 40];
    const char *folder = e->folder;
    const char *file = e->file;
    bool file_gone = false;
    for (u32 i = 0; i < CF_MAX_ACTIONS; i++) {
        const cf_act_item_t *a = &r->acts[i];
        switch (a->kind) {
        case CFA_MOVE_TO:
        case CFA_COPY_TO:
            if (r->trig != CFT_FILE_APPEARS || !folder || !file || file_gone || !a->arg[0]) break;
            resolve_dir(dest, sizeof dest, a->arg, home);
            if (a->kind == CFA_MOVE_TO ? (ops->move_file && ops->move_file(folder, file, dest, ops->ctx))
                                       : (ops->copy_file && ops->copy_file(folder, file, dest, ops->ctx))) {
                done++;
                if (a->kind == CFA_MOVE_TO) file_gone = true;
            }
            break;
        case CFA_SORT_BY_TYPE: {
            if (r->trig != CFT_FILE_APPEARS || !folder || !file || file_gone) break;
            char base[CF_ARG + 8];
            if (a->arg[0]) resolve_dir(base, sizeof base, a->arg, home); else scopy(base, folder, sizeof base);
            join(dest, sizeof dest, base, cf_type_folder(file));
            if (ops->move_file && ops->move_file(folder, file, dest, ops->ctx)) { done++; file_gone = true; }
            break;
        }
        case CFA_NOTIFY:
            if (ops->notify && a->arg[0]) { ops->notify(a->arg, ops->ctx); done++; }
            break;
        case CFA_OPEN_APP:
            if (ops->open_app && a->arg[0] && ops->open_app(a->arg, ops->ctx)) done++;
            break;
        default: break;
        }
    }
    return done;
}

u32 cf_hash(const char *s) { u32 h = 2166136261u; while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; } return h ? h : 1; }

bool cf_known_new(cf_known_t *k, const char *name) {
    u32 h = cf_hash(name);
    for (u32 i = 0; i < k->n; i++) if (k->h[i] == h) return false;
    if (k->n < CF_KNOWN_MAX) k->h[k->n++] = h;
    else { for (u32 i = 1; i < CF_KNOWN_MAX; i++) k->h[i - 1] = k->h[i]; k->h[CF_KNOWN_MAX - 1] = h; }
    return true;
}
void cf_known_reset(cf_known_t *k) { k->n = 0; k->primed = false; }
