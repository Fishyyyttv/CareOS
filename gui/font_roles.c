/* gui/font_roles.c -- type roles over the generated Figtree / Bricolage /
 * JetBrains Mono tables. The pure part maps role + slot to design pixels; the
 * kernel part picks the face and draws through gfx_str_face(). */
#include "font_roles.h"

static const u8 PX[3][5] = { {11,13,15,17,20}, {17,22,28,52,64}, {11,13,14,16,20} };
static const u8 LEGACY[5] = { 11, 13, 16, 20, 28 };   /* FONT_CAPTION .. FONT_H1 */

static u32 nearest_legacy(u32 px) {
    u32 best = 0, bd = 0xFFFFFFFFu;
    for (u32 i = 0; i < 5; i++) {
        u32 d = px > LEGACY[i] ? px - LEGACY[i] : LEGACY[i] - px;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

u32 font_role_px(u32 role, u32 slot) {
    if (role > 2) role = 0;
    if (slot > 4) slot = 4;
    return PX[role][slot];
}

u32 font_role_fallback_size(u32 role, u32 slot) { return nearest_legacy(font_role_px(role, slot)); }

/* Settings > Accessibility > Text size. UI text has its own generated faces at
 * 115 % and 130 % (gui/fonts/font_onest*_s115/_s130.c, qa/next/gen-onest-scaled.sh),
 * so it stays crisp; headings take the nearest larger cut. Display (large
 * numerals, the clock) and Mono (terminal and code grids) keep their sizes. */
static const u8 UI_SCALED[3][5] = { {11,13,15,17,20}, {13,15,17,20,23}, {14,17,20,22,26} };
u32 font_scale_index(u32 pct) { return pct >= 130 ? 2u : pct >= 115 ? 1u : 0u; }
u32 font_scale_snap(u32 pct)  { static const u8 P[3] = { 100, 115, 130 }; return P[font_scale_index(pct)]; }
u32 font_role_px_scaled(u32 role, u32 slot, u32 pct) {
    if (role != 0) return font_role_px(role, slot);
    if (slot > 4) slot = 4;
    return UI_SCALED[font_scale_index(pct)][slot];
}
u32 font_head_px_scaled(u32 px, u32 pct) { return px * font_scale_snap(pct) / 100u; }

static u32 s_text_pct = 100;
void font_roles_set_scale(u32 pct) { s_text_pct = font_scale_snap(pct); }
u32  font_roles_scale(void) { return s_text_pct; }

#ifndef HOST_TEST
#include "gui.h"
#include "font.h"
#include "theme.h"
#include "look.h"
#include "vtext.h"

extern const font_family_t font_onest, font_onest_bold;        /* UI: Onest 500 / 700 */
extern const font_family_t font_onest_semibold;                /* UI strong: Onest 600 */
extern const font_family_t font_onest_s115, font_onest_semibold_s115, font_onest_bold_s115;
extern const font_family_t font_onest_s130, font_onest_semibold_s130, font_onest_bold_s130;
extern const font_family_t font_bricolage_bold, font_bricolage_xbold;
extern const font_family_t font_jetbrains_mono, font_jetbrains_mono_bold;
extern const font_family_t font_bricolage_clock;     /* digits, ':' and AM/PM only */

extern const font_family_t font_classic;
extern const font_family_t font_ibm_plex_mono, font_ibm_plex_mono_bold;
extern const font_family_t font_ibm_plex_sans, font_ibm_plex_sans_bold;

/* Settings > Font picks the typeface for the UI role (and for Display text up to
 * 28 px). Registry 0 is the designed default: Figtree, with Bricolage headings.
 * Every other family is a legacy fixed-size table, so it is looked up by the
 * nearest legacy size. Large Display slots (clock-sized) always stay Bricolage. */
static const font_face_t *alt_face(u32 reg, font_weight_t w, u32 px) {
    u32 sz = 0, best = 0xFFFFFFFFu;
    static const u8 L[5] = { 11, 13, 16, 20, 28 };
    for (u32 i = 0; i < 5; i++) {
        u32 d = px > L[i] ? px - L[i] : L[i] - px;
        if (d < best) { best = d; sz = i; }
    }
    const font_family_t *f;
    switch (reg) {
    case 1:  f = w == FONT_W_BOLD ? &font_jetbrains_mono_bold : &font_jetbrains_mono; break;
    case 2:  f = &font_classic; break;
    case 3: case 4: f = w == FONT_W_BOLD ? &font_ibm_plex_mono_bold : &font_ibm_plex_mono; break;
    case 5: case 6: f = w == FONT_W_BOLD ? &font_ibm_plex_sans_bold : &font_ibm_plex_sans; break;
    default: return NULL;
    }
    return &f->faces[sz];
}

static const font_face_t *font_role_face(font_role_t role, u32 slot, font_weight_t w) {
    if (slot > 4) slot = 4;
    u32 reg = font_active_index();
    if (reg != 0 && role != FONT_ROLE_MONO) {
        u32 px = font_role_px_scaled((u32)role, slot, s_text_pct);
        if (role == FONT_ROLE_UI || px <= 28) {
            const font_face_t *f = alt_face(reg, w, px);
            if (f) return f;
        }
    }
    switch (role) {
    case FONT_ROLE_DISPLAY:
        return &(w == FONT_W_BOLD ? &font_bricolage_xbold : &font_bricolage_bold)->faces[slot];
    case FONT_ROLE_MONO:
        if (theme_num(LK_FONT_MONO) == 1)
            return &(w == FONT_W_BOLD ? &font_ibm_plex_mono_bold : &font_ibm_plex_mono)->faces[font_role_fallback_size(FONT_ROLE_MONO, slot)];
        return &(w == FONT_W_BOLD ? &font_jetbrains_mono_bold : &font_jetbrains_mono)
                    ->faces[font_role_fallback_size(FONT_ROLE_MONO, slot)];
    default:
        /* CareOS Next type: Body 500, Strong 600, Label 11 / 700 caps. So bold
         * UI text is Onest 600, except the 11 px slot, which is the caps label. */
        switch (font_scale_index(s_text_pct)) {
        case 1:
            if (w != FONT_W_BOLD) return &font_onest_s115.faces[slot];
            return &(slot == 0 ? &font_onest_bold_s115 : &font_onest_semibold_s115)->faces[slot];
        case 2:
            if (w != FONT_W_BOLD) return &font_onest_s130.faces[slot];
            return &(slot == 0 ? &font_onest_bold_s130 : &font_onest_semibold_s130)->faces[slot];
        default: break;
        }
        if (w != FONT_W_BOLD) return &font_onest.faces[slot];
        return &(slot == 0 ? &font_onest_bold : &font_onest_semibold)->faces[slot];
    }
}

bool font_outline(const font_face_t *f, u32 *vf) {
    bool plex = theme_num(LK_FONT_MONO) == 1;                 /* what VF_MONO is then: gui/vtext.c */
    const struct { const font_family_t *f; u32 vf; bool ok; } OF[] = {
        { &font_onest, VF_UI, true }, { &font_onest_s115, VF_UI, true }, { &font_onest_s130, VF_UI, true },
        { &font_onest_semibold, VF_UI_BOLD, true }, { &font_onest_semibold_s115, VF_UI_BOLD, true }, { &font_onest_semibold_s130, VF_UI_BOLD, true },
        { &font_onest_bold, VF_UI_BOLD, true }, { &font_onest_bold_s115, VF_UI_BOLD, true }, { &font_onest_bold_s130, VF_UI_BOLD, true },
        { &font_bricolage_bold, VF_DISPLAY, true }, { &font_bricolage_xbold, VF_DISPLAY, true }, { &font_bricolage_clock, VF_DISPLAY_BIG, true },
        { &font_jetbrains_mono, VF_MONO, !plex }, { &font_jetbrains_mono_bold, VF_MONO_BOLD, !plex },
        { &font_ibm_plex_mono, VF_MONO, plex }, { &font_ibm_plex_mono_bold, VF_MONO_BOLD, plex },
    };
    for (u32 i = 0; i < sizeof OF / sizeof *OF; i++)
        if (OF[i].ok && f >= OF[i].f->faces && f < OF[i].f->faces + FONT_FACES) { *vf = OF[i].vf; return true; }
    return false;
}

void gfx_str_role(i32 x, i32 y, const char *s, u32 fg, font_role_t role, u32 slot, font_weight_t w) {
    gfx_str_face(x, y, s, fg, font_role_face(role, slot, w));
}
i32 gfx_str_role_width(const char *s, font_role_t role, u32 slot, font_weight_t w) {
    return gfx_str_face_width_n(s, 0xFFFFFFFFu, font_role_face(role, slot, w));
}
i32 gfx_str_role_width_n(const char *s, u32 n, font_role_t role, u32 slot, font_weight_t w) {
    return gfx_str_face_width_n(s, n, font_role_face(role, slot, w));
}
i32 gfx_role_line_h(font_role_t role, u32 slot) {
    return (i32)font_role_face(role, slot, FONT_W_REGULAR)->line_h * (i32)GFX_FONT_SCALE;
}

/* Draw at most maxw px of s, ending in "..." when it does not fit. */
void gfx_str_role_fit(i32 x, i32 y, i32 maxw, const char *s, u32 fg,
                      font_role_t role, u32 slot, font_weight_t w) {
    const font_face_t *f = font_role_face(role, slot, w);
    if (gfx_str_face_width_n(s, 0xFFFFFFFFu, f) <= maxw) { gfx_str_face(x, y, s, fg, f); return; }
    i32 dots = gfx_str_face_width_n("...", 3, f);
    char buf[128];
    u32 n = 0;
    while (s[n] && n < sizeof(buf) - 4 && gfx_str_face_width_n(s, n + 1, f) + dots <= maxw) n++;
    kmemcpy(buf, s, n);
    buf[n] = '.'; buf[n + 1] = '.'; buf[n + 2] = '.'; buf[n + 3] = '\0';
    gfx_str_face(x, y, buf, fg, f);
}

/* Clock digits (Bricolage Bold, -0.04 em): slots 0..4 = 72 96 120 144 168 px. */
static const font_face_t *clock_face(u32 slot) { return &font_bricolage_clock.faces[slot > 4 ? 4 : slot]; }
void gfx_str_clock(i32 x, i32 y, const char *s, u32 fg, u32 slot) { gfx_str_face(x, y, s, fg, clock_face(slot)); }
i32  gfx_str_clock_width(const char *s, u32 slot) { return gfx_str_face_width_n(s, 0xFFFFFFFFu, clock_face(slot)); }
/* Top of the digits below the line top, and their height, for tight layout. */
i32  gfx_clock_cap_top(u32 slot) {
    const font_face_t *f = clock_face(slot);
    const glyph_t *g = &f->glyphs['0' - FONT_FIRST_CH];
    return ((i32)f->baseline - (i32)g->bearing_y) * (i32)GFX_FONT_SCALE;
}
i32  gfx_clock_cap_h(u32 slot) { return (i32)clock_face(slot)->glyphs['0' - FONT_FIRST_CH].h * (i32)GFX_FONT_SCALE; }
void gfx_str_huge(i32 x, i32 y, const char *s, u32 fg) { gfx_str_clock(x, y, s, fg, 2); }
i32  gfx_str_huge_width(const char *s) { return gfx_str_clock_width(s, 2); }

/* Word-wrap s into lines no wider than maxw (explicit '\n' breaks too) and
 * draw them; returns the height used. fg == COL_TRANSPARENT only measures. */
i32 gfx_str_role_wrap(i32 x, i32 y, i32 maxw, const char *s, u32 fg,
                      font_role_t role, u32 slot, font_weight_t w, i32 gap) {
    const font_face_t *f = font_role_face(role, slot, w);
    i32 lh = (i32)f->line_h * (i32)GFX_FONT_SCALE + gap, yy = y;
    char line[160];
    while (s && *s) {
        u32 n = 0, brk = 0;
        while (s[n] && s[n] != '\n' && n < sizeof(line) - 1) {
            if (gfx_str_face_width_n(s, n + 1, f) > maxw && n > 0) break;
            if (s[n] == ' ') brk = n;
            n++;
        }
        u32 take = n;
        if (s[n] && s[n] != '\n' && brk > 0) take = brk;   /* break at the last space */
        kmemcpy(line, s, take);
        line[take] = '\0';
        if (fg != COL_TRANSPARENT) gfx_str_face(x, yy, line, fg, f);
        yy += lh;
        s += take;
        while (*s == ' ') s++;
        if (*s == '\n') s++;
    }
    return yy - y;
}

/* v0.10 exact drawing: the y to draw a label at so its ink -- cap height down
 * to the baseline, the part of a label the eye centres -- sits in the middle
 * of [box_y, box_y + box_h). Rounded once. Centring the font cell instead put
 * labels a pixel or two high or low depending on the face's line gap. */
i32 gfx_role_label_y(i32 box_y, i32 box_h, font_role_t role, u32 slot, font_weight_t w) {
    const font_face_t *f = font_role_face(role, slot, w);
    const glyph_t *g = &f->glyphs['H' - FONT_FIRST_CH];
    i32 S = (i32)GFX_FONT_SCALE;
    i32 cap = (i32)g->h * S;
    i32 cap_top = ((i32)f->baseline - (i32)g->bearing_y) * S;   /* line top to cap top */
    return box_y + (box_h - cap) / 2 - cap_top;
}

/* Line top to baseline for a role, in pixels: to set two sizes on one baseline. */
i32 gfx_role_baseline(font_role_t role, u32 slot, font_weight_t w) {
    return (i32)font_role_face(role, slot, w)->baseline * (i32)GFX_FONT_SCALE;
}

/* CareOS Next headings at the canvas's exact sizes (Bricolage 700, -0.02 em):
 * 24 (Settings page titles), 26 (empty Flow, Rest), 30, 34 (boot), 36 (Home
 * greeting). Any other px takes the nearest. Follows Settings > Font like the
 * Display role does for text up to 28 px. */
extern const font_family_t font_bricolage_head;
static const font_face_t *head_face(u32 px) {
    static const u8 H[5] = { 24, 26, 30, 34, 36 };
    px = font_head_px_scaled(px, s_text_pct);
    u32 best = 0, bd = 0xFFFFFFFFu;
    for (u32 i = 0; i < 5; i++) {
        u32 d = px > H[i] ? px - H[i] : H[i] - px;
        if (d < bd) { bd = d; best = i; }
    }
    u32 reg = font_active_index();
    if (reg != 0 && px <= 28) { const font_face_t *f = alt_face(reg, FONT_W_BOLD, px); if (f) return f; }
    return &font_bricolage_head.faces[best];
}
void gfx_str_head(i32 x, i32 y, const char *s, u32 fg, u32 px) { gfx_str_face(x, y, s, fg, head_face(px)); }
i32  gfx_str_head_width(const char *s, u32 px) { return gfx_str_face_width_n(s, 0xFFFFFFFFu, head_face(px)); }
i32  gfx_head_line_h(u32 px) { return (i32)head_face(px)->line_h * (i32)GFX_FONT_SCALE; }
i32  gfx_head_baseline(u32 px) { return (i32)head_face(px)->baseline * (i32)GFX_FONT_SCALE; }
/* Page titles: font.size.title. 24 px is there ready-made, the others are drawn when needed. */
static vstyle_t title_style(void) { return (vstyle_t){ VF_DISPLAY, (i32)font_head_px_scaled((u32)theme_num(LK_FONT_TITLE), s_text_pct), -20 }; }
static bool title_made(const char *s) { return (theme_num(LK_FONT_TITLE) == 24 && vtext_plain(s)) || !vtext_ready(VF_DISPLAY); }
void gfx_title(i32 x, i32 y, const char *s, u32 fg) { if (title_made(s)) gfx_str_head(x, y, s, fg, 24); else vtext_at(title_style(), x, y, s, fg); }
i32  gfx_title_h(void) { return title_made("") ? gfx_head_line_h(24) : vtext_line_h(title_style()); }
#endif /* HOST_TEST */
