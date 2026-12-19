/* gui/theme_build.c -- makes the live theme (see theme_build.h). */
#define THEME_TABLES
#include "theme_defaults.h"
#include "theme_build.h"

#define mix  theme_color_mix
#define AA   450u                 /* WCAG AA for text: 4.5:1 */

static u32 luma(u32 c) { return ((c >> 16 & 255) * 2 + (c >> 8 & 255) * 5 + (c & 255)) / 8; }
static u32 ensure_bright(u32 c) {
    u32 r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    u32 mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    if (mx >= 140 || !mx) return c;
    u32 sc = 140u * 255u / mx;
    return r * sc / 255 << 16 | g * sc / 255 << 8 | b * sc / 255;
}

u32 theme_accent_fill(u32 a, bool dark) { return a >= TK_AC_COUNT ? CD_AUTO_SWATCH : dark ? ACCENTS[a].d_ac : ACCENTS[a].l_ac; }
const char *theme_accent_title(u32 a) { return a >= TK_AC_COUNT ? "Auto" : ACCENTS[a].name; }

/* Everything that follows from ac / ac_ink / ac_tx. */
static void derive(theme_t *t) {
    t->ac_soft = mix(t->surface, t->ac, t->is_dark ? TK_SOFT_DARK : TK_SOFT_LIGHT);
    t->ac_line = mix(t->surface, t->ac, TK_LINE_ALPHA);
    t->primary = t->care = t->calm = t->ac;
    t->accent = t->care_soft = t->ac_tx;
    t->on_care = t->ac_ink;
    t->selection = t->ac_soft;
}
static void accent_set(theme_t *t, u32 ac, u32 ink, u32 tx) { t->ac = ac; t->ac_ink = ink; t->ac_tx = tx; }

static void accent_from(theme_t *t, const theme_inputs_t *in) {
    bool d = t->is_dark;
    if (in->accent < TK_AC_COUNT) {
        const accent_t *a = &ACCENTS[in->accent];
        if (d) accent_set(t, a->d_ac, a->d_ink, a->d_tx); else accent_set(t, a->l_ac, a->l_ink, a->l_tx);
        return;
    }
    u32 c = ensure_bright(in->auto_color ? in->auto_color : CD_AUTO_FILL);
    if (!d) c = mix(c, CD_BLACK, 80);
    accent_set(t, c, luma(c) > 150 ? CD_INK : CD_WHITE, d ? mix(c, CD_WHITE, 60) : mix(c, CD_BLACK, 30));
}

/* The in-between neutrals, from a window colour, a ground and a text colour. */
static void neutrals(theme_t *t, u32 bg, u32 sf, u32 tx) {
    t->surface = t->window_body = t->winbar = sf;
    t->pop = t->panel_tint = t->glass_tint = mix(sf, tx, 6);
    t->shelf = t->taskbar = t->dock_tint = t->menubar_tint = t->pane = t->surface_alt = mix(sf, bg, 110);
    t->card = t->surface2 = t->raised = mix(sf, tx, 14);
    t->hover2 = t->surface3 = t->raised2 = mix(sf, tx, 28);
    t->hover = mix(sf, tx, 15);
    t->field = t->input_bg = mix(sf, bg, 150);
    t->line = t->border = mix(sf, tx, 22);
    t->line2 = t->track = mix(sf, tx, 40);
}
static void ink(theme_t *t, u32 tx, u32 bg) {
    t->text = t->ink = t->cursor = tx;
    t->dim = t->ink2 = mix(tx, bg, 70);
    t->muted = t->tx3 = mix(tx, bg, 100);
    t->hairline = tx;
}
static void package(theme_t *t, const theme_pkg_t *p) {
    t->bg = t->ground = p->bg;
    neutrals(t, p->bg, p->surface, p->text);
    ink(t, p->text, p->bg);
    t->wb = mix(p->bg, p->text, 8);
}

/* Move a text colour until it reads on every surface it can stand on. */
static u32 on_all(const theme_t *t, u32 c) {
    const u32 bg[] = { t->surface, t->card, t->pane, t->pop, t->shelf, t->field };
    for (u32 round = 0; round < 2; round++) for (u32 i = 0; i < sizeof bg / sizeof *bg; i++) c = palette_readable(c, bg[i], AA);
    return c;
}
static void text_readable(theme_t *t) {
    t->text = t->ink = t->cursor = on_all(t, t->text);
    t->dim = t->ink2 = on_all(t, t->dim);
    t->muted = t->tx3 = on_all(t, t->muted);
}
static void status_readable(theme_t *t) {
    t->success = t->term_green = on_all(t, t->success);
    t->warning = on_all(t, t->warning);
    t->error = on_all(t, t->error);
    t->info = on_all(t, t->info);
}

static void wallpaper_tint(theme_t *t, const palette_t *p) {
    u32 *const role[] = { &t->bg, &t->surface, &t->surface2, &t->surface3, &t->border, &t->hover, &t->text, &t->dim, &t->muted, &t->taskbar, &t->winbar,
        &t->input_bg, &t->cursor, &t->glass_tint, &t->ground, &t->surface_alt, &t->raised, &t->raised2, &t->track, &t->ink, &t->ink2, &t->hairline,
        &t->menubar_tint, &t->dock_tint, &t->panel_tint, &t->window_body, &t->pane, &t->card, &t->field, &t->pop, &t->shelf, &t->hover2, &t->line,
        &t->line2, &t->tx3, &t->wb, &t->term, &t->scrim };
    for (u32 i = 0; i < sizeof role / sizeof *role; i++) *role[i] = palette_tint(*role[i], p);
    text_readable(t);
    status_readable(t);
}

static void own_surfaces(theme_t *t, const look_t *k) {
    if (look_is_set(k, LK_SURFACE) || look_is_set(k, LK_ON_SURFACE)) {
        u32 sf = (u32)(look_is_set(k, LK_SURFACE) ? look_num(k, LK_SURFACE) : (i32)t->surface);
        u32 tx = look_is_set(k, LK_ON_SURFACE) ? (u32)look_num(k, LK_ON_SURFACE) : palette_readable(t->text, sf, 3 * AA / 2);
        /* A window colour from the other side of the scale: its panes stay near it. */
        u32 a = palette_lightness(sf), b = palette_lightness(t->bg), bg = t->bg;
        if ((a > b ? a - b : b - a) > 300) bg = mix(sf, palette_lightness(tx) > a ? CD_BLACK : CD_WHITE, 60);
        neutrals(t, bg, sf, tx);
        t->term = t->field;
        if (look_is_set(k, LK_ON_SURFACE)) ink(t, tx, sf);
    }
    if (look_is_set(k, LK_SURFACE_VAR)) t->card = t->surface2 = t->raised = (u32)look_num(k, LK_SURFACE_VAR);
    if (look_is_set(k, LK_GLASS_TINT))  t->pop = t->glass_tint = t->panel_tint = (u32)look_num(k, LK_GLASS_TINT);
    if (look_is_set(k, LK_BORDER))      t->line = t->border = (u32)look_num(k, LK_BORDER);
    if (look_is_set(k, LK_SHADOW))      t->shadow = (u32)look_num(k, LK_SHADOW);
    if (look_is_set(k, LK_SURFACE) || look_is_set(k, LK_SURFACE_VAR) || look_is_set(k, LK_GLASS_TINT) || look_is_set(k, LK_ON_SURFACE)) {
        u32 said = t->text;
        text_readable(t); status_readable(t);
        if (look_is_set(k, LK_ON_SURFACE)) t->text = t->ink = t->cursor = said;
    }
    if (look_is_set(k, LK_SUCCESS)) t->success = t->term_green = (u32)look_num(k, LK_SUCCESS);
    if (look_is_set(k, LK_WARNING)) t->warning = (u32)look_num(k, LK_WARNING);
    if (look_is_set(k, LK_ERROR))   t->error = (u32)look_num(k, LK_ERROR);
}
static void own_accent(theme_t *t, const look_t *k) {
    if (look_is_set(k, LK_ACCENT)) {
        u32 a = (u32)look_num(k, LK_ACCENT);
        accent_set(t, a, palette_readable(luma(a) > 150 ? CD_INK : CD_WHITE, a, AA), on_all(t, a));
    } else if (k->n_set) t->ac_tx = on_all(t, t->ac_tx);
    if (look_is_set(k, LK_ON_ACCENT)) t->ac_ink = (u32)look_num(k, LK_ON_ACCENT);
}

/* Built from the palette: the same roles, pushed apart. Text is pure white or
 * black, secondary text keeps about 7:1 against the window, hairlines become
 * visible lines, and the focus edge is the full accent instead of a blend. */
static void contrast(theme_t *t) {
    const contrast_t *c = &CONTRAST[t->is_dark ? 0 : 1];
    t->text = t->ink = t->cursor = c->ink;
    t->dim = t->ink2 = c->ink2;
    t->muted = t->tx3 = c->ink3;
    t->surface = t->window_body = t->winbar = t->field = t->input_bg = t->pop = t->panel_tint = t->glass_tint = c->win;
    t->bg = t->ground = c->ground;
    t->pane = t->shelf = t->taskbar = t->dock_tint = t->menubar_tint = t->surface_alt = c->pane;
    t->card = t->surface2 = t->raised = c->card;
    t->hover = t->hover2 = t->surface3 = t->raised2 = c->hover;
    t->line = t->border = c->line;
    t->line2 = t->track = c->line2;
    t->hairline = c->ink; t->hairline_alpha = c->hair;
    t->wring = c->ink; t->wring_alpha = c->ring;
    t->success = c->success; t->warning = c->warning; t->error = c->error;
    t->ac_tx = t->is_dark ? mix(t->ac, CD_WHITE, 110) : mix(t->ac, CD_BLACK, 90);
    derive(t);
    t->ac_line = t->ac;
}

void theme_build(const theme_inputs_t *in, bool dark, theme_t *t) {
    const theme_pkg_t *pkg = in->custom && in->custom->dark == dark ? in->custom : 0;
    const palette_t *pal = pkg ? 0 : in->palette;
    *t = dark ? THEME_DARK : THEME_LIGHT;
    if (pkg) package(t, pkg);
    else if (pal) wallpaper_tint(t, pal);
    if (pkg && in->custom_accent)
        accent_set(t, pkg->primary, theme_color_luma(pkg->primary) > 150 ? CD_INK : CD_WHITE, mix(pkg->primary, dark ? CD_WHITE : CD_BLACK, dark ? 60 : 40));
    else if (pal) {
        palette_accent_t a = palette_accent(pal, dark, t->surface);
        accent_set(t, a.ac, a.ink, on_all(t, a.tx));
    } else accent_from(t, in);
    if (in->look && in->look->n_set) { own_surfaces(t, in->look); own_accent(t, in->look); }
    derive(t);
    if (in->high_contrast) contrast(t);
}
