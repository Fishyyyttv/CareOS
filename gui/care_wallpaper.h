/* gui/care_wallpaper.h -- the CareOS Next backgrounds ("Arc", "Dunes", "Plain").
 *
 * Rendered procedurally from the Next prototype (flat shapes one step off the
 * ground colour plus a soft glow in the Flow accent) at the exact screen size,
 * so it needs no archive space, follows Dusk / Daylight for free and picks up
 * a little of the Flow colour. Integer only; pure, host-tested. */
#ifndef CAREOS_CARE_WALLPAPER_H
#define CAREOS_CARE_WALLPAPER_H
#include "pure.h"

/* Settings wallpaper index of the first Care background. 0..5 are the baked
 * photos of earlier versions; the drawn ones keep their numbers: 6 Arc, 7 Dunes,
 * 8 Plain, then the colours, then the ones that move. */
#define WALLPAPER_CARE 6u

enum { CARE_WALL_ARC = 0, CARE_WALL_DUNES, CARE_WALL_PLAIN,
       CARE_WALL_COLORS,                                     /* the first colour: CD_WALLS, theme_defaults.h */
       CARE_WALL_LIVE = CARE_WALL_COLORS + 12,               /* the first that moves: gui/livewall.h */
       CARE_WALL_COUNT = CARE_WALL_LIVE + 3 };

const char *care_wallpaper_name(u32 style);
u32 care_wallpaper_style(u32 setting);          /* what the saved number means; Arc for one of the old photos */
u32 care_wallpaper_color(u32 style);            /* 0 for those that take the Flow's accent */

/* Fill dst (w x h, row stride `stride` pixels, 0xRRGGBB) with a Next
 * background: dark = Dusk, otherwise Daylight; accent = the Flow accent the
 * glow takes; style = CARE_WALL_*. Layout scales from the 1440x900 artboard. */
void care_wallpaper_render(u32 *dst, u32 w, u32 h, u32 stride, bool dark, u32 accent, u32 style);
#endif
