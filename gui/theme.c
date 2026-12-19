/* gui/theme.c -- CareOS Next themes: Dusk (dark) and Daylight (light).
 *
 * Values come from the "Design language" artboard of the CareOS Next page.
 * Dusk lifts closer surfaces by making them lighter; Daylight lifts them with
 * shadow. Chrome is neutral; the single accent belongs to the Flow and shows on
 * the Shelf, the focused window's edge, selection and the main button.
 *
 * The legacy fields (surface, primary, ink, care, ...) are mapped onto the Next
 * roles so every app that still reads COL_* or a v10 token takes on the new
 * palette before its own restyle. */
#include "canvas.h"
#include "kernel.h"
#include "gui.h"
#include "window_chrome.h"
#include "ui.h"
#include "tokens.h"

static theme_t theme_dark = {
    /* Next roles */
    .pane = 0x12151E, .card = 0x1F2433, .field = 0x0F1219, .pop = 0x1C2130,
    .shelf = 0x12151E, .hover2 = 0x283044,
    .line = 0x2A2D37, .line2 = 0x3A3D47,          /* white 8 % / 15 % over the window */
    .tx3 = 0x838AA0,
    .wb = 0x141A28, .wring = 0xFFFFFF, .wring_alpha = 9,
    .term = 0x0C0E14, .scrim = 0x07090F, .scrim_alpha = 153,
    /* Legacy mapping */
    .bg = 0x0F131D, .ground = 0x0F131D,
    .surface = 0x171B26, .window_body = 0x171B26, .winbar = 0x171B26,
    .surface2 = 0x1F2433, .surface3 = 0x283044,
    .surface_alt = 0x12151E, .raised = 0x1F2433, .raised2 = 0x283044,
    .border = 0x2A2D37, .track = 0x3A3D47,
    .hover = 0x252933,                            /* white 6 % over the window */
    .text = 0xE8EAF1, .ink = 0xE8EAF1,
    .dim = 0xA7ADC0, .ink2 = 0xA7ADC0,
    .muted = 0x838AA0,
    .success = 0x4CC38A, .warning = 0xE5B34B, .error = 0xF27F78, .info = 0x8B9BFF,
    .taskbar = 0x12151E, .shadow = 0x000000, .shadow_alpha = 82,
    .input_bg = 0x0F1219, .cursor = 0xE8EAF1,
    .glass_tint = 0x1C2130, .glass_alpha = 255,
    .hairline = 0xFFFFFF, .hairline_alpha = 20,
    .menubar_tint = 0x12151E, .menubar_alpha = 255,
    .dock_tint = 0x12151E, .dock_alpha = 255,
    .panel_tint = 0x1C2130, .panel_alpha = 255,
    .window_alpha = 255,
    .term_green = 0x4CC38A,
    .is_dark = true
};

static theme_t theme_light = {
    .pane = 0xF4F5F8, .card = 0xF2F3F7, .field = 0xFFFFFF, .pop = 0xFFFFFF,
    .shelf = 0xF7F8FA, .hover2 = 0xE6E9F0,
    .line = 0xE8E8E9, .line2 = 0xD5D5D8,          /* ink 10 % / 18 % over the window */
    .tx3 = 0x6B7186,
    .wb = 0xD2D9E7, .wring = 0xFFFFFF, .wring_alpha = 140,
    .term = 0xFBFBFD, .scrim = 0xE1E5EE, .scrim_alpha = 178,
    .bg = 0xDDE2EC, .ground = 0xDDE2EC,
    .surface = 0xFFFFFF, .window_body = 0xFFFFFF, .winbar = 0xFFFFFF,
    .surface2 = 0xF2F3F7, .surface3 = 0xE6E9F0,
    .surface_alt = 0xF4F5F8, .raised = 0xF2F3F7, .raised2 = 0xE6E9F0,
    .border = 0xE8E8E9, .track = 0xD5D5D8,
    .hover = 0xF2F2F3,                            /* ink 5.5 % over the window */
    .text = 0x1A1D27, .ink = 0x1A1D27,
    .dim = 0x555B6E, .ink2 = 0x555B6E,
    .muted = 0x6B7186,
    .success = 0x1E8E5A, .warning = 0x8F6400, .error = 0xC6403A, .info = 0x4A58D9,
    .taskbar = 0xF7F8FA, .shadow = 0x1E2850, .shadow_alpha = 40,
    .input_bg = 0xFFFFFF, .cursor = 0x1A1D27,
    .glass_tint = 0xFFFFFF, .glass_alpha = 255,
    .hairline = 0x141828, .hairline_alpha = 26,
    .menubar_tint = 0xF7F8FA, .menubar_alpha = 255,
    .dock_tint = 0xF7F8FA, .dock_alpha = 255,
    .panel_tint = 0xFFFFFF, .panel_alpha = 255,
    .window_alpha = 255,
    .term_green = 0x1E8E5A,
    .is_dark = false
};

theme_t *g_theme = &theme_dark;

/* High contrast (Settings > Accessibility): g_theme points at a copy of the
 * active palette with stronger text, lines and focus edges. The copies are
 * rebuilt from theme_dark / theme_light whenever those change (accent, custom
 * theme), so every other path keeps editing the base palettes. */
static theme_t theme_dark_hc, theme_light_hc;
static bool    s_hc;
static void theme_hc_refresh(void);

void theme_set_accent(u32 idx);
static u32 g_accent_idx = TK_AC_CARE;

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
    bool d = g_theme->is_dark;
    theme_glass_t g = { 214, 204, d ? 26 : 140 };
    g.window = (u8)(g.window * s_glass_pct / 100); g.panel = (u8)(g.panel * s_glass_pct / 100);
    return g;
}
bool glass_on(void) { return canvas_on() && !ui_reduce_transparency() && !s_hc; }

void theme_switch(bool dark) {
    if (!theme_dark.ac) theme_set_accent(g_accent_idx);   /* first use: fill the accent roles */
    if (s_hc) { theme_hc_refresh(); g_theme = dark ? &theme_dark_hc : &theme_light_hc; }
    else g_theme = dark ? &theme_dark : &theme_light;
    /* The procedural wallpaper is drawn from theme colours, so a theme change
     * must drop the cached backdrop. */
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
}

/* ── Accent engine ─────────────────────────────────────────────────────────
 * One accent drives ac / ac_ink / ac_tx plus the soft tint and the 50 % edge,
 * and the legacy primary / accent / selection / care tokens. Both theme structs
 * are updated so the choice survives a Dusk / Daylight toggle. */
typedef struct {
    const char *name;
    u32 d_ac, d_ink, d_tx;      /* Dusk: fill, text on fill, accent text */
    u32 l_ac, l_ink, l_tx;      /* Daylight */
} accent_t;

static const accent_t ACCENTS[TK_AC_COUNT] = {
    [TK_AC_CARE]    = { "Care",    0xFF8562, 0x2E1108, 0xFFA387,  0xC8461F, 0xFFFFFF, 0xB53C17 },
    [TK_AC_DEVELOP] = { "Develop", 0x8B9BFF, 0x10142E, 0xAAB6FF,  0x4A58D9, 0xFFFFFF, 0x3F4CC4 },
    [TK_AC_STUDY]   = { "Study",   0xE9B04F, 0x2B1C00, 0xF0C273,  0xA66300, 0xFFFFFF, 0x8F5500 },
    [TK_AC_CREATE]  = { "Create",  0xEE82AA, 0x33091C, 0xF5A0C0,  0xC43A72, 0xFFFFFF, 0xB02F64 },
    [TK_AC_FRESH]   = { "Fresh",   0x52C7B2, 0x052A24, 0x7ADBC9,  0x0F8573, 0xFFFFFF, 0x0C7262 },
};
/* Fixed accents, plus one trailing "Auto" slot that pulls its colour from a
 * photo wallpaper. ACCENT_DYNAMIC is that last index. */
#define ACCENT_STATIC  ((u32)TK_AC_COUNT)
#define ACCENT_DYNAMIC ACCENT_STATIC

static u32  g_dyn_color  = 0xFF8562;
static bool g_dyn_valid  = false;

static u32 mix(u32 c, u32 t, u32 amt) {
    u32 inv = 255 - amt;
    u32 r = (((c >> 16) & 0xFF) * inv + ((t >> 16) & 0xFF) * amt) / 255;
    u32 g = (((c >>  8) & 0xFF) * inv + ((t >>  8) & 0xFF) * amt) / 255;
    u32 b = (( c        & 0xFF) * inv + ( t        & 0xFF) * amt) / 255;
    return (r << 16) | (g << 8) | b;
}
static u32 luma(u32 c) { return (((c >> 16) & 0xFF) * 2 + ((c >> 8) & 0xFF) * 5 + (c & 0xFF)) / 8; }
static u32 ensure_bright(u32 c) {
    u32 r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    u32 mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (mx >= 140 || mx == 0) return c;
    u32 sc = 140u * 255u / mx;
    r = r * sc / 255; if (r > 255) r = 255;
    g = g * sc / 255; if (g > 255) g = 255;
    b = b * sc / 255; if (b > 255) b = 255;
    return (r << 16) | (g << 8) | b;
}

/* Everything that follows from ac / ac_ink / ac_tx. */
static void derive(theme_t *t) {
    t->ac_soft = mix(t->surface, t->ac, t->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT);
    t->ac_line = mix(t->surface, t->ac, TK_LINE_ALPHA);
    t->primary = t->care = t->calm = t->ac;
    t->accent = t->care_soft = t->ac_tx;
    t->on_care = t->ac_ink;
    t->selection = t->ac_soft;
}

static void set_triplet(theme_t *t, u32 ac, u32 ink, u32 tx) {
    t->ac = ac; t->ac_ink = ink; t->ac_tx = tx;
    derive(t);
}

static void apply_dynamic(void) {
    u32 c;
    if (wallpaper_dominant_color(&c)) { g_dyn_color = c; g_dyn_valid = true; }
    u32 d = ensure_bright(g_dyn_valid ? g_dyn_color : ACCENTS[0].d_ac);
    u32 l = mix(d, 0x000000, 80);
    set_triplet(&theme_dark, d, luma(d) > 150 ? 0x14161Eu : 0xFFFFFFu, mix(d, 0xFFFFFF, 60));
    set_triplet(&theme_light, l, luma(l) > 150 ? 0x14161Eu : 0xFFFFFFu, mix(l, 0x000000, 30));
}

void theme_set_accent(u32 idx) {
    if (idx > ACCENT_DYNAMIC) idx = 0;
    g_accent_idx = idx;
    if (idx == ACCENT_DYNAMIC) {
        apply_dynamic();
    } else {
        const accent_t *a = &ACCENTS[idx];
        set_triplet(&theme_dark, a->d_ac, a->d_ink, a->d_tx);
        set_triplet(&theme_light, a->l_ac, a->l_ink, a->l_tx);
    }
    theme_hc_refresh();
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

u32         theme_get_accent(void)        { return g_accent_idx; }
u32         theme_accent_count(void)       { return ACCENT_STATIC + 1u; }   /* + Auto */
const char *theme_accent_name(u32 idx)     { return idx >= ACCENT_STATIC ? "Auto" : ACCENTS[idx].name; }
u32         theme_accent_swatch(u32 idx)   { return theme_accent_color(idx, g_theme->is_dark); }
/* The fill colour of accent idx in a given theme, for Flow dots and swatches. */
u32 theme_accent_color(u32 idx, bool dark) {
    if (idx >= ACCENT_STATIC) return g_dyn_valid ? g_dyn_color : 0x8A99BA;
    return dark ? ACCENTS[idx].d_ac : ACCENTS[idx].l_ac;
}

/* Accent tints over a surface other than the window (panes, popovers, Shelf). */
u32 tk_soft(u32 under) { return mix(under, g_theme->ac, g_theme->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT); }
u32 tk_line(u32 under) { return mix(under, g_theme->ac, TK_LINE_ALPHA); }
/* Neutral hover over any surface: white 6 % (Dusk) or ink 5.5 % (Daylight). */
u32 tk_hover(u32 under) { return mix(under, g_theme->is_dark ? 0xFFFFFFu : 0x141828u, g_theme->is_dark ? 15 : 14); }
/* Hairlines over any surface: 8 % / 15 % (Dusk), 10 % / 18 % (Daylight). */
u32 tk_hair(u32 under)  { return mix(under, g_theme->hairline, g_theme->hairline_alpha); }
u32 tk_hair2(u32 under) { return mix(under, g_theme->hairline, g_theme->is_dark ? 38 : 46); }

/* ── Custom themes (Theme Studio / CareHub theme packages) ────────────────
 * A theme package recolours the active light or dark theme (primary, ground,
 * surface, text). The designed palettes are snapshotted first so "Reset" can
 * bring them back. The applied package is kept in ~/.theme.ctheme and
 * re-applied at sign-in. */
#include "theme_pkg.h"
#include "widgets.h"

static theme_t s_snap_dark, s_snap_light;
static bool    s_snapped, s_custom_on;

static void theme_snapshot(void) {
    if (s_snapped) return;
    s_snap_dark = theme_dark; s_snap_light = theme_light; s_snapped = true;
}

static void recolour(theme_t *th, const theme_pkg_t *t) {
    u32 p = t->primary, bg = t->bg, sf = t->surface, tx = t->text;
    th->bg = th->ground = bg;
    th->surface = th->window_body = th->winbar = sf;
    th->pop = th->panel_tint = th->glass_tint = theme_color_mix(sf, tx, 6);
    th->shelf = th->taskbar = th->dock_tint = th->menubar_tint = th->pane = th->surface_alt = theme_color_mix(sf, bg, 110);
    th->card = th->surface2 = th->raised = theme_color_mix(sf, tx, 14);
    th->hover2 = th->surface3 = th->raised2 = theme_color_mix(sf, tx, 28);
    th->hover = theme_color_mix(sf, tx, 15);
    th->field = th->input_bg = theme_color_mix(sf, bg, 150);
    th->line = th->border = theme_color_mix(sf, tx, 22);
    th->line2 = th->track = theme_color_mix(sf, tx, 40);
    th->text = th->ink = th->cursor = tx;
    th->dim = th->ink2 = theme_color_mix(tx, bg, 70);
    th->muted = th->tx3 = theme_color_mix(tx, bg, 100);
    th->hairline = tx;
    th->wb = theme_color_mix(bg, tx, 8);
    set_triplet(th, p, theme_color_luma(p) > 150 ? 0x14161Eu : 0xFFFFFFu,
                theme_color_mix(p, t->dark ? 0xFFFFFF : 0x000000, t->dark ? 60 : 40));
}

void theme_apply_custom(const theme_pkg_t *t) {
    theme_snapshot();
    theme_t *th = t->dark ? &theme_dark : &theme_light;
    *th = t->dark ? s_snap_dark : s_snap_light;       /* start from the designed palette each time */
    recolour(th, t);
    theme_hc_refresh();
    s_custom_on = true;
    widgets_set_mask(t->widgets);
    settings_set_theme_mode(t->dark ? 0u : 1u);
    theme_switch(t->dark);
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}

void theme_custom_reset(void) {
    if (!s_snapped) return;
    theme_dark = s_snap_dark; theme_light = s_snap_light; s_custom_on = false;
    theme_hc_refresh();
    widgets_set_mask(7u);
    theme_set_accent(g_accent_idx);
    theme_switch(g_theme->is_dark);
    fs_node_t *f = carehub_home_file(".theme.ctheme", false);
    if (f) vfs_delete(f);
}

bool theme_custom_active(void) { return s_custom_on; }

void theme_custom_remember(const theme_pkg_t *t) {
    fs_node_t *f = carehub_home_file(".theme.ctheme", true);
    if (!f) return;
    char b[512]; u32 n = theme_pkg_serialize(t, b, sizeof b);
    vfs_write_atomic(f, b, n);
}

void theme_custom_restore(void) {
    fs_node_t *f = carehub_home_file(".theme.ctheme", false);
    if (!f || !f->size || f->size > 1024) return;
    theme_pkg_t t;
    if (theme_pkg_parse(vfs_file_str(f), f->size, &t)) theme_apply_custom(&t);
}

/* ── High contrast ───────────────────────────────────────────────────────────
 * Built from the base palette: the same roles, pushed apart. Text is pure
 * white / near black, secondary text keeps at least ~7:1 against the window,
 * hairlines become visible lines, and the accent edge used for focus and
 * selection is the full accent colour instead of a 50 % blend. */
static void hc_apply(theme_t *t) {
    bool d = t->is_dark;
    u32 ink   = d ? 0xFFFFFFu : 0x000000u;
    u32 ink2  = d ? 0xE4E7EFu : 0x1B1F2Bu;
    u32 ink3  = d ? 0xC8CCD8u : 0x323849u;
    u32 win   = d ? 0x05070Bu : 0xFFFFFFu;
    u32 pane  = d ? 0x000000u : 0xF2F3F6u;
    u32 card  = d ? 0x141821u : 0xE8EAF0u;
    u32 hov   = d ? 0x262C3Bu : 0xD9DDE7u;
    u32 line  = d ? 0xA3A9BAu : 0x444B60u;
    u32 line2 = d ? 0xD0D4DFu : 0x252A3Au;
    t->text = t->ink = t->cursor = ink;
    t->dim = t->ink2 = ink2;
    t->muted = t->tx3 = ink3;
    t->surface = t->window_body = t->winbar = t->field = t->input_bg = t->pop = t->panel_tint = t->glass_tint = win;
    t->bg = t->ground = d ? 0x000000u : 0xD5DAE5u;
    t->pane = t->shelf = t->taskbar = t->dock_tint = t->menubar_tint = t->surface_alt = pane;
    t->card = t->surface2 = t->raised = card;
    t->hover = t->hover2 = t->surface3 = t->raised2 = hov;
    t->line = t->border = line;
    t->line2 = t->track = line2;
    t->hairline = ink; t->hairline_alpha = d ? 120 : 140;
    t->wring = ink; t->wring_alpha = d ? 90 : 120;
    t->success = d ? 0x5FE0A0u : 0x0B6B3Fu;
    t->warning = d ? 0xFFD060u : 0x6E4A00u;
    t->error   = d ? 0xFF9A93u : 0xA3241Fu;
    /* Accent text must read on the window; the accent edge is the full colour. */
    t->ac_tx = d ? mix(t->ac, 0xFFFFFF, 110) : mix(t->ac, 0x000000, 90);
    derive(t);
    t->ac_line = t->ac;
}

static void theme_hc_refresh(void) {
    if (!s_hc) return;
    bool was_dark = g_theme->is_dark;
    theme_dark_hc = theme_dark;   hc_apply(&theme_dark_hc);
    theme_light_hc = theme_light; hc_apply(&theme_light_hc);
    g_theme = was_dark ? &theme_dark_hc : &theme_light_hc;
}

void theme_set_high_contrast(bool on) {
    if (on == s_hc) return;
    bool dark = g_theme->is_dark;
    s_hc = on;
    if (on) theme_hc_refresh();
    else g_theme = dark ? &theme_dark : &theme_light;
    gfx_wallpaper_cache_invalidate();
    gfx_desktop_cache_invalidate();
    gfx_dirty(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
}
bool theme_high_contrast(void) { return s_hc; }
