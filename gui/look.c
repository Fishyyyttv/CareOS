/* gui/look.c -- the theme tokens by name (see look.h). */
#include "look.h"
#include "theme_pkg.h"

static const look_def_t DEF[LK_COUNT] = {
    [LK_ACCENT]      = { "color.accent",          LT_COLOR, false, 0, 0, 0, 0, "buttons, focus and selection" },
    [LK_ON_ACCENT]   = { "color.on_accent",       LT_COLOR, false, 0, 0, 0, 0, "text on the accent" },
    [LK_SURFACE]     = { "color.surface",         LT_COLOR, false, 0, 0, 0, 0, "windows" },
    [LK_SURFACE_VAR] = { "color.surface_variant", LT_COLOR, false, 0, 0, 0, 0, "cards inside windows" },
    [LK_ON_SURFACE]  = { "color.on_surface",      LT_COLOR, false, 0, 0, 0, 0, "text" },
    [LK_GLASS_TINT]  = { "color.glass_tint",      LT_COLOR, false, 0, 0, 0, 0, "panels and popovers" },
    [LK_GLASS]       = { "color.glass_opacity",   LT_RATIO, false, 840, 300, 1000, 0, "how solid glass is" },
    [LK_BORDER]      = { "color.border",          LT_COLOR, false, 0, 0, 0, 0, "lines and edges" },
    [LK_SHADOW]      = { "color.shadow",          LT_COLOR, false, 0, 0, 0, 0, "what shadows are made of" },
    [LK_SUCCESS]     = { "color.success",         LT_COLOR, false, 0, 0, 0, 0, "done, on, safe" },
    [LK_WARNING]     = { "color.warning",         LT_COLOR, false, 0, 0, 0, 0, "take care" },
    [LK_ERROR]       = { "color.error",           LT_COLOR, false, 0, 0, 0, 0, "failed, or cannot be undone" },
    [LK_R_WINDOW]    = { "radius.window",         LT_WHOLE, false, 12, 2, 28, 0, "corners of windows" },
    [LK_R_PANEL]     = { "radius.panel",          LT_WHOLE, false, 14, 2, 28, 0, "corners of panels and dialogs" },
    [LK_R_CONTROL]   = { "radius.control",        LT_WHOLE, false, 8, 4, 16, 0, "corners of buttons and fields" },
    [LK_BLUR]        = { "blur.strength",         LT_RATIO, false, 1000, 0, 1000, 0, "how soft the picture behind glass is" },
    [LK_SHADOW_SIZE] = { "shadow.size",           LT_RATIO, false, 1000, 0, 1500, 0, "how far shadows reach" },
    [LK_SHADOW_OP]   = { "shadow.opacity",        LT_RATIO, false, 1000, 0, 1500, 0, "how dark shadows are" },
    [LK_FONT_UI]     = { "font.ui",               LT_TEXT,  false, 0, 0, 0, "", "typeface of the interface" },
    [LK_FONT_MONO]   = { "font.mono",             LT_WORD,  false, 0, 0, 0, "jetbrains plex", "typeface of code" },
    [LK_FONT_BASE]   = { "font.size.base",        LT_WORD,  false, 0, 0, 0, "13 15 17", "size of ordinary text" },
    [LK_FONT_TITLE]  = { "font.size.title",       LT_WHOLE, false, 24, 18, 40, 0, "size of page titles" },
    [LK_SPACE]       = { "space.unit",            LT_WHOLE, true,  4, 4, 4, 0, "step of the spacing grid" },
    [LK_SPEED]       = { "anim.speed",            LT_RATIO, false, 1000, 250, 4000, 0, "how fast everything moves" },
    [LK_OMEGA]       = { "anim.spring_omega",     LT_RATIO, false, 12000, 4000, 40000, 0, "how eagerly the canvas flies" },
    [LK_WALL_PATH]   = { "wallpaper.path",        LT_TEXT,  false, 0, 0, 0, "", "a picture of your own" },
    [LK_WALL_MODE]   = { "wallpaper.mode",        LT_WORD,  false, 0, 0, 0, "fill fit tile procedural", "how the picture is laid out" },
};

static bool same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static u32 length(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

void look_init(look_t *k) { __builtin_memset(k, 0, sizeof *k); }
int look_find(const char *name) { for (int i = 0; i < LK_COUNT; i++) if (same(DEF[i].name, name)) return i; return -1; }
const look_def_t *look_def(int id) { return id >= 0 && id < LK_COUNT ? &DEF[id] : 0; }
bool look_is_set(const look_t *k, int id) { return id >= 0 && id < LK_COUNT && k->set[id]; }
i32 look_num(const look_t *k, int id) { return look_is_set(k, id) ? k->num[id] : DEF[id].def; }
static char *text_slot(look_t *k, int id) { return id == LK_WALL_PATH ? k->path : k->font; }
const char *look_text(const look_t *k, int id) {
    if (DEF[id].type != LT_TEXT) return "";
    return k->set[id] ? text_slot((look_t *)k, id) : DEF[id].words;
}

/* "12", "0.25": thousandths, at most three places. */
static bool number(const char *s, bool ratio, i32 *out) {
    i32 v = 0; u32 digits = 0, places = 0; bool dot = false;
    for (; *s; s++) {
        if (*s == '.' && ratio && !dot) { dot = true; continue; }
        if (*s < '0' || *s > '9' || ++digits > 6 || (dot && ++places > 3)) return false;
        v = v * 10 + (*s - '0');
    }
    if (!digits) return false;
    if (ratio) for (; places < 3; places++) v *= 10;
    *out = v;
    return true;
}
static int word(const char *words, const char *s) {
    u32 n = length(s); int at = 0;
    if (!n) return -1;
    for (const char *w = words; *w; at++) {
        u32 i = 0; while (w[i] && w[i] != ' ') i++;
        if (i == n) { u32 j = 0; while (j < n && w[j] == s[j]) j++; if (j == n) return at; }
        w += i; while (*w == ' ') w++;
    }
    return -1;
}

bool look_put(look_t *k, int id, const char *value) {
    const look_def_t *d = look_def(id); i32 v = 0; u32 c, n = length(value);
    if (!d || d->fixed) return false;
    switch (d->type) {
    case LT_COLOR: if (!theme_color_parse(value, &c)) return false; v = (i32)c; break;
    case LT_WORD:  if ((v = word(d->words, value)) < 0) return false; break;
    case LT_TEXT:
        if (!n || n >= LOOK_TEXT_MAX) return false;
        for (u32 i = 0; i < n; i++) if ((u8)value[i] < ' ') return false;
        __builtin_memset(text_slot(k, id), 0, LOOK_TEXT_MAX);
        __builtin_memcpy(text_slot(k, id), value, n);
        break;
    default: if (!number(value, d->type == LT_RATIO, &v) || v < d->lo || v > d->hi) return false;
    }
    k->num[id] = v;
    if (!k->set[id]) { k->set[id] = true; k->n_set++; }
    return true;
}
void look_clear(look_t *k, int id) {
    if (!look_is_set(k, id)) return;
    k->set[id] = false; k->num[id] = 0; k->n_set--;
    if (DEF[id].type == LT_TEXT) __builtin_memset(text_slot(k, id), 0, LOOK_TEXT_MAX);
}

typedef struct { char *p; u32 n, cap; } out_t;
static void put(out_t *o, char c) { if (o->n + 1 < o->cap) o->p[o->n] = c; o->n++; }
static void puts_(out_t *o, const char *s) { while (*s) put(o, *s++); }
static void put_num(out_t *o, u32 v) { char t[12]; u32 n = 0; do t[n++] = (char)('0' + v % 10); while (v /= 10); while (n) put(o, t[--n]); }
static void put_value(out_t *o, int id, i32 num, const char *text) {
    const look_def_t *d = &DEF[id];
    if (d->type == LT_TEXT) puts_(o, text);
    else if (d->type == LT_COLOR) { char h[7]; theme_color_hex((u32)num, h); puts_(o, h); }
    else if (d->type == LT_WORD) {
        const char *w = d->words;
        for (i32 i = 0; i < num; i++) { while (*w && *w != ' ') w++; while (*w == ' ') w++; }
        while (*w && *w != ' ') put(o, *w++);
    } else if (d->type == LT_RATIO) {
        u32 v = (u32)num, f = v % 1000;
        put_num(o, v / 1000);
        if (f) { put(o, '.'); for (u32 u = 100; f; u /= 10) { put(o, (char)('0' + f / u)); f %= u; } }
    } else put_num(o, (u32)num);
}
void look_show(int id, i32 num, const char *text, char *out, u32 cap) {
    out_t o = { out, 0, cap };
    if (!cap) return;
    put_value(&o, id, num, text);
    out[o.n < cap ? o.n : cap - 1] = 0;
}

#define MAGIC "CARELOOK 1"
u32 look_serialize(const look_t *k, char *buf, u32 cap) {
    out_t o = { buf, 0, cap };
    puts_(&o, MAGIC "\n");
    for (int i = 0; i < LK_COUNT; i++) if (k->set[i]) {
        puts_(&o, DEF[i].name); put(&o, '='); put_value(&o, i, k->num[i], look_text(k, i)); put(&o, '\n');
    }
    if (o.n >= cap) return 0;
    buf[o.n] = 0;
    return o.n;
}
bool look_parse(const char *t, u32 len, look_t *out) {
    look_t k; look_init(&k); bool first = true;
    for (u32 i = 0; i < len && t[i];) {
        char line[LOOK_TEXT_MAX + 40]; u32 n = 0;
        while (i < len && t[i] && t[i] != '\n') { if (n + 1 >= sizeof line) return false; line[n++] = t[i++]; }
        if (i < len && t[i] == '\n') i++;
        if (n && line[n - 1] == '\r') n--;
        line[n] = 0;
        if (first) { if (!same(line, MAGIC)) return false; first = false; continue; }
        if (!n || line[0] == '#') continue;
        u32 e = 0; while (line[e] && line[e] != '=') e++;
        if (!line[e]) return false;
        line[e] = 0;
        int id = look_find(line);
        if (id >= 0 && !DEF[id].fixed && !look_put(&k, id, line + e + 1)) return false;
    }
    if (first) return false;
    *out = k;
    return true;
}
