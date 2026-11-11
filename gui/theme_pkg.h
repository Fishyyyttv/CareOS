/* gui/theme_pkg.h -- shareable theme packages (pure; host-tested).
 *
 * A theme package is an ordinary .care package (kind=theme) that ships one
 * file, theme.ctheme. CareStudio's Theme Studio exports them; CareHub installs
 * them. The payload is a few colours plus the dock, glass and widget choices:
 *
 *   CARETHEME 1
 *   name=Sunset
 *   mode=dark            (dark | light)
 *   primary=ff7a59       (accent: buttons, focus, selection)
 *   bg=0b1020            (desktop and window ground)
 *   surface=151b2e       (panels, dock, title bars)
 *   text=eef1fa
 *   dock=bottom          (bottom | left | right)
 *   autohide=0
 *   glass=100            (40..100, how see-through glass is)
 *   widgets=7            (bit 0 clock, 1 calendar, 2 system) */
#ifndef CAREOS_THEME_PKG_H
#define CAREOS_THEME_PKG_H
#include "pure.h"

#define THEME_WIDGET_CLOCK    1u
#define THEME_WIDGET_CALENDAR 2u
#define THEME_WIDGET_SYSTEM   4u
#define THEME_WIDGET_ALL      7u

typedef struct {
    char name[32];
    char author[32];
    bool dark;
    u32  primary, bg, surface, text;     /* 0xRRGGBB */
    u32  dock_pos;                       /* 0 bottom, 1 left, 2 right */
    bool dock_autohide;
    u32  glass_pct;                      /* 40..100 */
    u32  widgets;                        /* THEME_WIDGET_* mask */
} theme_pkg_t;

/* The built-in dark (or light) look, used as the editor's starting point. */
void theme_pkg_default(theme_pkg_t *t, bool dark);
/* "ff7a59" or "#FF7A59" -> 0xFF7A59. False on anything else. */
bool theme_color_parse(const char *s, u32 *out);
void theme_color_hex(u32 c, char out[7]);
/* Blend a toward b by amt/255 (per channel). */
u32  theme_color_mix(u32 a, u32 b, u32 amt);
/* Relative luminance 0..255 (integer approximation). */
u32  theme_color_luma(u32 c);
/* WCAG-style contrast ratio x10 (e.g. 45 = 4.5:1), 10..210. */
u32  theme_contrast_x10(u32 a, u32 b);

bool theme_pkg_parse(const char *text, u32 len, theme_pkg_t *t);
u32  theme_pkg_serialize(const theme_pkg_t *t, char *buf, u32 cap);

/* Wrap a theme into a complete .care package ready to install; the package
 * id is the lower-cased name with spaces turned into dashes. */
u32  theme_pkg_make_care(const theme_pkg_t *t, const char *version, char *buf, u32 cap);
/* Pull the theme.ctheme payload back out of a .care package's text. */
bool theme_pkg_from_care(const char *text, u32 len, theme_pkg_t *t);
/* "Sunset Glow" -> "sunset-glow" (a-z, 0-9, dash; max cap-1 chars). */
void theme_pkg_id(const char *name, char *out, u32 cap);

#endif
