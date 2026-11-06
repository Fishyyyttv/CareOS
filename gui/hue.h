/* gui/hue.h -- rotate the hue of 0xAARRGGBB pixels (integer YIQ rotation). Pure, host-tested.
 * Grey stays grey, brightness is kept, alpha is untouched. Angles snap to 5 degrees. */
#ifndef CAREOS_HUE_H
#define CAREOS_HUE_H
#include "pure.h"

void hue_rotate_px(u32 *px, u32 count, u32 degrees);

#endif
