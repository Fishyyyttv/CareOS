/* gui/theme.c -- the theme service (see theme.h): keeps what the look is made
 * of, has gui/theme_build.c make the live theme from it, and tells everyone. */
#include "canvas.h"
#include "kernel.h"
#include "gui.h"
#include "window_chrome.h"
#include "ui.h"
#include "theme.h"
#include "theme_build.h"
#include "theme_defaults.h"
#include "shellprefs.h"
#include "font.h"
#include "a11y.h"
#include "motion.h"
#include "flight.h"
#include "perf.h"
#include "resource_cache.h"
#include "widgets.h"

static theme_t s_live;
theme_t *g_theme = &s_live;
tk_radii_t g_tk_r = TK_RADII_DEFAULT;

static u32         s_accent = TK_AC_CARE, s_auto_color;
static bool        s_dark = true, s_hc;
static theme_pkg_t s_pkg;
static bool        s_pkg_on, s_pkg_accent;
static look_t      s_look;
static u32         s_gen, s_palette_us;
static void      (*s_sub[8])(void);

/* ---- the live theme ----------------------------------------------------------- */
const palette_t *theme_palette(void) {
    static palette_t p;
    if (!canvas_on() || !shellprefs_wall_colors()) return NULL;
    return wallpaper_palette(&p, &s_palette_us) ? &p : NULL;
}
u32 theme_palette_us(void) { return s_palette_us; }
u32 theme_generation(void) { return s_gen; }

/* The same theme again costs nothing. A different one: the old picture is kept
 * for the fade, everything drawn from theme colours is dropped, and whoever
 * asked to know is told. */
static void rebuild(void) {
    theme_inputs_t in = { s_accent, s_auto_color, s_pkg_on ? &s_pkg : NULL, s_pkg_accent, theme_palette(), &s_look, s_hc };
    static theme_t t;
    kmemset(&t, 0, sizeof t);                             /* the padding too: they are compared */
    theme_build(&in, s_dark, &t);
    tk_radii_t r = { look_num(&s_look, LK_R_WINDOW), look_num(&s_look, LK_R_PANEL), look_num(&s_look, LK_R_CONTROL) };
    if (s_gen && !kmemcmp(&t, &s_live, sizeof t) && !kmemcmp(&r, &g_tk_r, sizeof r)) return;
    gui_fade_begin();
    s_live = t; g_tk_r = r; s_gen++;
    gfx_wallpaper_cache_invalidate();                     /* the drawn wallpapers use theme colours */
    gfx_desktop_cache_invalidate();
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    for (u32 i = 0; i < sizeof s_sub / sizeof *s_sub && s_sub[i]; i++) s_sub[i]();
}
void theme_refresh(void) {
    const careos_settings_t *c = settings_get();
    if (c && c->theme_mode == 2 && theme_palette()) s_dark = theme_auto_dark();
    rebuild();
}
bool theme_subscribe(void (*changed)(void)) {
    for (u32 i = 0; i < sizeof s_sub / sizeof *s_sub; i++) {
        if (s_sub[i] == changed) return true;
        if (!s_sub[i]) { s_sub[i] = changed; return true; }
    }
    return false;
}

void theme_switch(bool dark) { s_dark = dark; rebuild(); }

bool theme_auto_dark(void) {
    const palette_t *p = theme_palette();
    if (p) return p->dark;
    rtc_time_t t; clock_read_local(&t);
    return settings_auto_theme_dark(t.hour);
}

void theme_wallpaper_changed(void) {
    gui_fade_begin();                                     /* even when no colour changes, the picture does */
    gfx_wallpaper_cache_invalidate();
    u32 c;
    if (s_accent == TK_AC_COUNT && wallpaper_dominant_color(&c)) s_auto_color = c;
    theme_refresh();
}

/* Window chrome: one palette built from the active theme. Focus is carried by
 * the accent edge, never by a different surface colour. */
const wm_chrome_palette_t *theme_window_chrome(void) {
    static wm_chrome_palette_t p;
    p.body = g_theme->surface;      p.bar = g_theme->surface;
    p.border = g_theme->line;       p.border_focus = g_theme->ac_line;
    p.divider = g_theme->line;
    p.title = g_theme->text;        p.muted = g_theme->tx3;
    p.caps = g_theme->card;         p.caps_hover = g_theme->hover2;
    p.glyph = g_theme->dim;         p.glyph_hover = g_theme->text;
    p.close = g_theme->error;
    return &p;
}

/* Next has no glass (blur is used in one place: behind Home); the spatial look
 * does. pct (40..100) thins its tint, "reduce" makes everything solid. */
static u32 s_glass_pct = 100;
void theme_set_glass(u32 pct, bool reduce) {
    s_glass_pct = pct < 40 ? 40 : pct > 100 ? 100 : pct;
    ui_set_reduce_transparency(reduce);
}
theme_glass_t theme_glass(void) {
    u32 w = (u32)look_num(&s_look, LK_GLASS) * 255u / 1000u;
    theme_glass_t g;
    g.window = (u8)(w * s_glass_pct / 100); g.panel = (u8)((w - 10) * s_glass_pct / 100);
    g.rim = g_theme->is_dark ? 26 : 140;
    return g;
}
bool glass_on(void) { return canvas_on() && !ui_reduce_transparency() && !s_hc; }

void theme_set_high_contrast(bool on) { s_hc = on; rebuild(); }
bool theme_high_contrast(void) { return s_hc; }

/* ---- accent ------------------------------------------------------------------- */
void theme_set_accent(u32 idx) {
    u32 c;
    s_accent = idx > TK_AC_COUNT ? 0 : idx;
    if (s_accent == TK_AC_COUNT && wallpaper_dominant_color(&c)) s_auto_color = c;
    s_pkg_accent = false;                                 /* the last choice counts */
    rebuild();
}
u32         theme_get_accent(void)       { return s_accent; }
u32         theme_accent_count(void)     { return TK_AC_COUNT + 1u; }          /* + Auto */
const char *theme_accent_name(u32 idx)   { return theme_accent_title(idx); }
u32         theme_accent_swatch(u32 idx) { return theme_accent_color(idx, g_theme->is_dark); }
/* The fill colour of accent idx in a given theme, for Flow dots and swatches. */
u32 theme_accent_color(u32 idx, bool dark) { return idx >= TK_AC_COUNT && s_auto_color ? s_auto_color : theme_accent_fill(idx, dark); }

/* Accent tints over a surface other than the window (panes, popovers, Shelf). */
u32 tk_soft(u32 under) { return theme_color_mix(under, g_theme->ac, g_theme->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT); }
u32 tk_line(u32 under) { return theme_color_mix(under, g_theme->ac, TK_LINE_ALPHA); }
/* Neutral hover over any surface: white 6 % (Dusk) or ink 5.5 % (Daylight). */
u32 tk_hover(u32 under) { return theme_color_mix(under, g_theme->is_dark ? CD_WHITE : CD_HOVER_INK, g_theme->is_dark ? 15 : 14); }
/* A panel colour of its own, as the theme in force would have it. */
u32 theme_neutral(u32 designed) {
    static struct { u32 gen, in, out; } memo[16];
    u32 i = (designed ^ designed >> 8 ^ designed >> 16) & 15u;
    if (memo[i].gen != s_gen + 1 || memo[i].in != designed) {
        const palette_t *p = s_pkg_on && s_pkg.dark == s_dark ? NULL : theme_palette();
        memo[i].gen = s_gen + 1; memo[i].in = designed; memo[i].out = p ? palette_tint(designed, p) : designed;
    }
    return memo[i].out;
}
/* Hairlines over any surface: 8 % / 15 % (Dusk), 10 % / 18 % (Daylight). */
u32 tk_hair(u32 under)  { return theme_color_mix(under, g_theme->hairline, g_theme->hairline_alpha); }
u32 tk_hair2(u32 under) { return theme_color_mix(under, g_theme->hairline, g_theme->is_dark ? 38 : 46); }

/* ---- tokens ------------------------------------------------------------------- */
i32 theme_num(int id) {
    const theme_t *t = g_theme;
    switch (id) {
    case LK_ACCENT: return (i32)t->ac;              case LK_ON_ACCENT: return (i32)t->ac_ink;
    case LK_SURFACE: return (i32)t->surface;        case LK_SURFACE_VAR: return (i32)t->card;
    case LK_ON_SURFACE: return (i32)t->text;        case LK_GLASS_TINT: return (i32)t->glass_tint;
    case LK_BORDER: return (i32)t->line;            case LK_SHADOW: return (i32)t->shadow;
    case LK_SUCCESS: return (i32)t->success;        case LK_WARNING: return (i32)t->warning;
    case LK_ERROR: return (i32)t->error;
    case LK_FONT_BASE: { u32 p = a11y_text_scale(); return p >= 130 ? 2 : p >= 115 ? 1 : 0; }
    default: return look_num(&s_look, id);
    }
}
const char *theme_text(int id) {
    return id == LK_FONT_UI ? font_choice_label(font_choice_pos(font_active_index())) : look_text(&s_look, id);
}

bool theme_get(const char *name, theme_value_t *out) {
    int id = look_find(name);
    if (id < 0) return false;
    *out = (theme_value_t){ look_def(id)->type, theme_num(id), theme_text(id) };
    return true;
}
bool theme_changed(const char *name) { return look_is_set(&s_look, look_find(name)); }

/* The typeface and the text size have homes of their own (Settings); a pack only
 * passes them on. False: no such typeface. */
static bool fonts_out(look_t *k, bool apply) {
    if (look_is_set(k, LK_FONT_UI)) {
        u32 i = 0, n = font_choice_count();
        while (i < n && kstrcmp(font_choice_label(i), k->font)) i++;
        if (i == n) return false;
        if (apply) { settings_set_font_family(font_choice_reg(i)); look_clear(k, LK_FONT_UI); }
    }
    if (apply && look_is_set(k, LK_FONT_BASE)) {
        static const u32 PCT[3] = { 100, 115, 130 };
        a11y_set_text_scale(PCT[look_num(k, LK_FONT_BASE)]);
        look_clear(k, LK_FONT_BASE);
    }
    return true;
}

static void apply(const look_t *now) {
    bool wall = look_num(&s_look, LK_WALL_MODE) != look_num(now, LK_WALL_MODE) || kstrcmp(look_text(&s_look, LK_WALL_PATH), look_text(now, LK_WALL_PATH));
    bool drawn = false;
    static const u8 DRAWN[] = { LK_GLASS, LK_BLUR, LK_SHADOW_SIZE, LK_SHADOW_OP, LK_FONT_MONO, LK_FONT_TITLE };
    for (u32 i = 0; i < sizeof DRAWN; i++) if (look_num(&s_look, DRAWN[i]) != look_num(now, DRAWN[i])) drawn = true;
    if (drawn) { gui_fade_begin(); gfx_frost_drop(); gfx_desktop_cache_invalidate(); gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); }
    s_look = *now;
    motion_set_speed((u32)look_num(&s_look, LK_SPEED));
    flight_set_omega((u32)look_num(&s_look, LK_OMEGA) * (u32)look_num(&s_look, LK_SPEED) / 1000u);
    if (wall) theme_wallpaper_changed(); else rebuild();
    if (drawn) s_gen++;                                   /* windows carry the glass in their pictures */
}
static void keep(void) {
    fs_node_t *f = carehub_home_file(".look", s_look.n_set != 0);
    if (!f) return;                                       /* guests keep theirs until they leave */
    if (!s_look.n_set) { vfs_delete(f); return; }
    static char b[LOOK_FILE_MAX];
    u32 n = look_serialize(&s_look, b, sizeof b);
    if (n) vfs_write_atomic(f, b, n);
}
static bool take(look_t *k) {
    if (!fonts_out(k, false)) return false;
    fonts_out(k, true);
    apply(k); keep();
    return true;
}

bool theme_set(const char *name, const char *value) {
    static look_t k; k = s_look;
    int id = look_find(name);
    if (id == LK_WALL_PATH && value[0] && !res_image(value)) return false;      /* no picture there */
    return look_put(&k, id, value) && take(&k);
}
bool theme_unset(const char *name) {
    static look_t k; k = s_look;
    int id = look_find(name);
    if (!kstrcmp(name, "all")) look_init(&k);
    else if (id < 0) return false;
    if (id == LK_FONT_UI || !kstrcmp(name, "all")) settings_set_font_family(font_choice_reg(0));
    if (id == LK_FONT_BASE || !kstrcmp(name, "all")) a11y_set_text_scale(100);
    look_clear(&k, id);
    apply(&k); keep();
    return true;
}
bool theme_load(const char *pack, u32 len) {
    static look_t k;
    return look_parse(pack, len, &k) && take(&k);
}
u32 theme_save(char *buf, u32 cap) {
    static look_t k; k = s_look;
    if (font_choice_pos(font_active_index())) look_put(&k, LK_FONT_UI, theme_text(LK_FONT_UI));
    if (theme_num(LK_FONT_BASE)) look_put(&k, LK_FONT_BASE, theme_num(LK_FONT_BASE) == 1 ? "15" : "17");
    return look_serialize(&k, buf, cap);
}
void theme_look_login(void) {
    static look_t k;
    fs_node_t *f = carehub_home_file(".look", false);
    if (!f || !f->size || f->size > LOOK_FILE_MAX || !look_parse(vfs_file_str(f), (u32)f->size, &k)) look_init(&k);
    look_clear(&k, LK_FONT_UI); look_clear(&k, LK_FONT_BASE);         /* those are in Settings */
    apply(&k);
}

/* ---- theme packages (Theme Studio / CareHub) ------------------------------------
 * A package recolours its own mode, light or dark. The applied one is kept in
 * ~/.theme.ctheme and applied again at sign-in. */
void theme_apply_custom(const theme_pkg_t *t) {
    s_pkg = *t; s_pkg_on = s_pkg_accent = true;
    widgets_set_mask(t->widgets);
    settings_set_theme_mode(t->dark ? 0u : 1u);
    theme_switch(t->dark);
}
void theme_custom_reset(void) {
    if (!s_pkg_on) return;
    s_pkg_on = false;
    widgets_set_mask(7u);
    rebuild();
    fs_node_t *f = carehub_home_file(".theme.ctheme", false);
    if (f) vfs_delete(f);
}
bool theme_custom_active(void) { return s_pkg_on; }

void theme_custom_remember(const theme_pkg_t *t) {
    fs_node_t *f = carehub_home_file(".theme.ctheme", true);
    if (!f) return;
    char b[512]; u32 n = theme_pkg_serialize(t, b, sizeof b);
    vfs_write_atomic(f, b, n);
}
void theme_custom_restore(void) {
    fs_node_t *f = carehub_home_file(".theme.ctheme", false);
    theme_pkg_t t;
    if (f && f->size && f->size <= 1024 && theme_pkg_parse(vfs_file_str(f), f->size, &t)) { theme_apply_custom(&t); return; }
    if (s_pkg_on) { s_pkg_on = false; widgets_set_mask(7u); rebuild(); }       /* the one before belonged to somebody else */
}
