/* gui/pip/pip_look.c -- see pip_look.h. */
#include "pip_look.h"
#include "../looks.h"
#include "../theme_defaults.h"

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool letter(char c) { c = low(c); return (c >= 'a' && c <= 'z') || c == '-'; }

/* The phrase in lower case, words split by single spaces, with a space at both ends. */
static char s_text[200];
static void prepare(const char *s) {
    u32 n = 0; bool gap = true;
    s_text[n++] = ' ';
    for (; s && *s && n + 2 < sizeof s_text; s++) {
        if (letter(*s)) { s_text[n++] = low(*s); gap = false; }
        else if (!gap) { s_text[n++] = ' '; gap = true; }
    }
    if (!gap) s_text[n++] = ' ';
    s_text[n] = 0;
}
/* A whole word or words: "word" or "two words". */
static bool has(const char *w) {
    for (const char *p = s_text; *p; p++) {
        if (*p != ' ') continue;
        u32 i = 0;
        while (w[i] && p[1 + i] == w[i]) i++;
        if (!w[i] && p[1 + i] == ' ') return true;
    }
    return false;
}
/* Any of "a|b|c". */
static bool any(const char *list) {
    char w[32]; u32 n = 0;
    for (const char *p = list;; p++) {
        if (*p == '|' || !*p) { w[n] = 0; if (n && has(w)) return true; n = 0; if (!*p) return false; }
        else if (n + 1 < sizeof w) w[n++] = *p;
    }
}

static const struct { const char *words; const char *name; } COLOURS[] = {
    { "red|crimson|scarlet", "Red" }, { "orange|amber", "Orange" }, { "yellow|gold|golden", "Yellow" }, { "lime", "Lime" },
    { "green|emerald|mint", "Green" }, { "teal|turquoise", "Teal" }, { "cyan|aqua", "Cyan" }, { "blue|navy|azure", "Blue" },
    { "indigo", "Indigo" }, { "purple|violet|lavender|lilac", "Purple" }, { "magenta|fuchsia", "Magenta" }, { "pink|rose", "Pink" },
};
static bool in_list(const char *w, u32 n, const char *list) {
    for (const char *p = list; *p; ) {
        u32 k = 0; while (p[k] && p[k] != '|') k++;
        if (k == n) { u32 i = 0; while (i < n && p[i] == w[i]) i++; if (i == n) return true; }
        p += k; if (*p) p++;
    }
    return false;
}
/* Every word of the phrase is one of these, or a colour. */
static bool only_known(void) {
    static const char KNOWN[] = "please|pip|the|a|an|bit|little|more|less|much|very|it|go|so|too|and|"
        "darker|dark|dim|dimmer|moodier|lighter|light|brighter|bright|daylight|calmer|calm|quieter|quiet|relaxed|gentler|"
        "peaceful|chill|slower|livelier|lively|snappier|snappy|faster|quicker|energetic|zippy|rounder|round|rounded|softer|"
        "curvier|sharper|square|squarer|crisper|boxy|boxier|see-through|transparent|clearer|glassier|glassy|translucent|"
        "solid|opaque|blurrier|blur|flatter|flat|deeper|bigger|larger|smaller";
    const char *p = s_text;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        u32 n = 0; while (p[n] && p[n] != ' ') n++;
        bool ok = in_list(p, n, KNOWN);
        for (u32 i = 0; !ok && i < 12; i++) ok = in_list(p, n, COLOURS[i].words);
        if (!ok) return false;
        p += n;
    }
    return true;
}
static void copy(char *d, u32 cap, const char *s) { u32 i = 0; for (; s[i] && i + 1 < cap; i++) d[i] = s[i]; d[i] = 0; }
static void add_text(char *d, u32 cap, const char *s) { u32 i = 0; while (d[i]) i++; copy(d + i, cap - i, s); }

static pip_look_plan_t *P;
static const pip_look_now_t *NOW;
static u32 s_said;

static void change(const char *token, const char *value) {
    for (u32 i = 0; i < P->n; i++) if (!__builtin_strcmp(P->c[i].token, token)) { copy(P->c[i].value, sizeof P->c[i].value, value); return; }
    if (P->n >= PIP_LOOK_MAX) return;
    copy(P->c[P->n].token, sizeof P->c[P->n].token, token);
    copy(P->c[P->n].value, sizeof P->c[P->n].value, value);
    P->n++;
}
static void say(const char *what) {
    add_text(P->say, sizeof P->say, s_said++ ? ", " : "");
    add_text(P->say, sizeof P->say, what);
}
/* A number as a token is written: whole, or thousandths as "0.75". */
static void show(i32 v, bool ratio, char *out) {
    char d[16]; u32 n = 0, k = 0;
    if (v < 0) v = 0;
    if (!ratio) { do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) out[k++] = d[--n]; out[k] = 0; return; }
    u32 whole = (u32)v / 1000, frac = (u32)v % 1000;
    do { d[n++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
    while (n) out[k++] = d[--n];
    if (frac) {
        out[k++] = '.';
        char f[3] = { (char)('0' + frac / 100), (char)('0' + frac / 10 % 10), (char)('0' + frac % 10) };
        u32 last = 2; while (f[last] == '0') last--;
        for (u32 i = 0; i <= last; i++) out[k++] = f[i];
    }
    out[k] = 0;
}
/* Moves a number token by delta, or to scale thousandths of it, inside its limits. False: no change. */
static bool nudge(int id, i32 delta, i32 scale) {
    const look_def_t *d = look_def(id);
    i32 v = NOW->num[id], to = scale ? (i32)((i64)v * scale / 1000) : v + delta;
    if (to < d->lo) to = d->lo;
    if (to > d->hi) to = d->hi;
    if (to == v) return false;
    char s[16]; show(to, d->type == LT_RATIO, s);
    change(d->name, s);
    return true;
}


bool pip_look_plan(const char *phrase, const pip_look_now_t *now, pip_look_plan_t *out) {
    static pip_look_plan_t plan;
    __builtin_memset(&plan, 0, sizeof plan);
    plan.preset = -1;
    P = &plan; NOW = now; s_said = 0;
    prepare(phrase);

    /* A whole Look, or back to the design. */
    bool asking = any("use|switch|apply|try|change|set|want|give|make|go") || any("look|style|theme");
    for (u32 i = 0; i < looks_count(); i++) {
        char w[24]; copy(w, sizeof w, looks_at(i)->name);
        for (u32 k = 0; w[k]; k++) w[k] = low(w[k]);
        if (has(w) && asking && !has("mode")) {
            plan.preset = (int)i;
            add_text(plan.say, sizeof plan.say, "Here is ");
            add_text(plan.say, sizeof plan.say, looks_at(i)->name);
            add_text(plan.say, sizeof plan.say, ".");
            *out = plan;
            return true;
        }
    }
    if (any("reset|default|original|undo") && any("look|theme|appearance|colors|colours|style|everything")) {
        plan.reset = true;
        copy(plan.say, sizeof plan.say, "Back to how CareOS looks out of the box.");
        *out = plan;
        return true;
    }

    /* A wish names the look ("make", "accent", "corners"...), or is made only of words
     * about it ("teal please", "a bit rounder"): "play green day" is not one. */
    bool about = any("make|set|change|switch|use|turn|want|look|theme|mode|accent|colour|color|appearance|style|desktop|"
                     "corners|panels|glass|windows|animations|animation|motion|shadows|titles|headings|text|everything");
    if (!about && !only_known()) return false;

    if (any("darker|dark|dim|dimmer|moodier")) { change("mode", "dark"); say("dark"); }
    else if (any("lighter|light|brighter|bright|daylight")) { change("mode", "light"); say("light"); }

    if (any("calmer|calm|quieter|quiet|relaxed|gentler|peaceful|chill")) {
        nudge(LK_SPEED, 0, 750);
        nudge(LK_SHADOW_OP, 0, 800);
        nudge(LK_BLUR, 150, 0);
        say("calmer motion and softer shadows");
    } else if (any("slower")) { if (nudge(LK_SPEED, 0, 750)) say("slower motion"); }
    if (any("livelier|lively|snappier|snappy|faster|quicker|energetic|zippy")) { if (nudge(LK_SPEED, 0, 1300)) say("quicker motion"); }

    if (any("rounder|round|rounded|softer corners|soft corners|curvier")) {
        bool a = nudge(LK_R_WINDOW, 4, 0), b = nudge(LK_R_PANEL, 4, 0), c = nudge(LK_R_CONTROL, 2, 0);
        if (a || b || c) say("rounder corners");
    } else if (any("sharper|square|squarer|crisper|boxy|boxier")) {
        bool a = nudge(LK_R_WINDOW, -4, 0), b = nudge(LK_R_PANEL, -4, 0), c = nudge(LK_R_CONTROL, -2, 0);
        if (a || b || c) say("sharper corners");
    }

    if (any("see-through|transparent|clearer|more glass|glassier|glassy|translucent")) { if (nudge(LK_GLASS, -150, 0)) say("clearer glass"); }
    else if (any("solid|opaque|less glass|no glass|less transparent")) { if (nudge(LK_GLASS, 150, 0)) say("more solid panels"); }

    if (any("blurrier|more blur|softer background")) { if (nudge(LK_BLUR, 250, 0)) say("more blur"); }
    if (any("deeper shadows|more shadow|bigger shadows|stronger shadows")) { nudge(LK_SHADOW_SIZE, 250, 0); nudge(LK_SHADOW_OP, 200, 0); say("deeper shadows"); }
    else if (any("flatter|flat|no shadows|less shadow")) { nudge(LK_SHADOW_SIZE, -400, 0); say("flatter shadows"); }

    if (any("bigger titles|larger titles|bigger headings|bigger text|larger text")) { if (nudge(LK_FONT_TITLE, 4, 0)) say("bigger titles"); }
    else if (any("smaller titles|smaller headings|smaller text")) { if (nudge(LK_FONT_TITLE, -4, 0)) say("smaller titles"); }

    for (u32 i = 0; i < sizeof COLOURS / sizeof COLOURS[0]; i++)
        if (any(COLOURS[i].words)) {
            change("accent", COLOURS[i].name);
            char w[24]; copy(w, sizeof w, COLOURS[i].name); w[0] = low(w[0]);
            say(w);
            break;
        }

    if (!plan.n) return false;
    plan.say[0] = plan.say[0] >= 'a' && plan.say[0] <= 'z' ? (char)(plan.say[0] - 32) : plan.say[0];
    add_text(plan.say, sizeof plan.say, ".");
    *out = plan;
    return true;
}
