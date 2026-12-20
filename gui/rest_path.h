/* gui/rest_path.h -- where the clock sits on the rest screen, and how it fades in
 * (pure, host-tested). The clock drifts slowly over minutes so no pixel holds the
 * same colour for long; with Reduce motion it stays still and steps a little once
 * a minute instead. */
#ifndef CAREOS_REST_PATH_H
#define CAREOS_REST_PATH_H
#include "pure.h"

#define REST_FADE_MS 1200u

/* Top-left of a box bw x bh on a w x h screen, ms after the rest screen began. */
void rest_place(u32 ms, i32 w, i32 h, i32 bw, i32 bh, bool still, i32 *x, i32 *y);
/* 0..255: how much of the rest screen shows over what was there. */
u32  rest_fade(u32 ms, bool still);
#endif
