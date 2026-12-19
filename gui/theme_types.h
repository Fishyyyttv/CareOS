/* gui/theme_types.h -- the live theme: every colour role the interface draws
 * with. Filled by gui/theme_build.c; read through g_theme. Pure. */
#ifndef CAREOS_THEME_TYPES_H
#define CAREOS_THEME_TYPES_H
#include "pure.h"

typedef struct {
    u32 bg, surface, surface2, surface3, border;
    u32 primary, accent, hover, selection;
    u32 text, dim, muted;
    u32 success, warning, error, info;
    u32 taskbar, winbar, shadow;
    u32 input_bg, cursor, glass_tint;
    u8  glass_alpha, shadow_alpha;
    /* v10 design tokens (docs/superpowers/specs/2026-10-03-careos-visual-system-shell-design.md §1) */
    u32 ground, surface_alt, raised, raised2, track;
    u32 ink, ink2, care, on_care, care_soft, calm;
    u32 hairline;         u8 hairline_alpha;
    u32 menubar_tint;     u8 menubar_alpha;
    u32 dock_tint;        u8 dock_alpha;
    u32 panel_tint;       u8 panel_alpha;
    u32 window_body;      u8 window_alpha;
    u32 term_green;
    /* CareOS Next roles (gui/tokens.h). Lines and accent tints are stored already
     * composited over the window surface; tk_soft()/tk_line() recompose them. */
    u32 pane, card, field, pop, shelf, hover2;
    u32 line, line2, tx3;
    u32 ac, ac_ink, ac_tx, ac_soft, ac_line;
    u32 wb, wring;        u8 wring_alpha;
    u32 term, scrim;      u8 scrim_alpha;
    bool is_dark;
} theme_t;

#endif
