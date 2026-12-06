/* gui/nx_icons.h -- CareOS Next app icons (baked Chromium renders, see
 * tools/nx-bake/bake.js). Icon indexes follow ui_icon_t. */
#ifndef CAREOS_NX_ICONS_H
#define CAREOS_NX_ICONS_H
#include "kernel.h"

/* Fills argb (size*size, straight alpha 0xAARRGGBB). wday 0 = Sunday and
 * mday 1..31 are drawn on the Calendar tile; pass 7 / 0 for none. */
bool nx_icon_raster(u32 icon, u32 size, u32 *argb, u32 wday, u32 mday);

#endif
