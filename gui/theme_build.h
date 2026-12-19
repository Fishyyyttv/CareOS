/* gui/theme_build.h -- makes the live theme. Pure, host-tested.
 *
 * In this order, each on top of the one before: the designed colours; a theme
 * package, or else the wallpaper's hue; the accent; the user's own tokens; what
 * follows from all that; high contrast. With none of them set the result is
 * exactly the designed Dusk or Daylight. */
#ifndef CAREOS_THEME_BUILD_H
#define CAREOS_THEME_BUILD_H
#include "theme_types.h"
#include "palette.h"
#include "look.h"
#include "theme_pkg.h"

typedef struct {
    u32 accent;                    /* TK_AC_*; TK_AC_COUNT: take auto_color */
    u32 auto_color;                /* 0: none yet */
    const theme_pkg_t *custom;     /* NULL: none. It speaks for its own mode only */
    bool custom_accent;            /* the package's accent is still wanted */
    const palette_t *palette;      /* NULL: the designed colours */
    const look_t *look;            /* NULL: nothing changed */
    bool high_contrast;
} theme_inputs_t;

void theme_build(const theme_inputs_t *in, bool dark, theme_t *out);
u32  theme_accent_fill(u32 accent, bool dark);
const char *theme_accent_title(u32 accent);

#endif
