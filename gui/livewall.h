/* gui/livewall.h -- backgrounds that move (pure, SSE2; host-tested).
 *
 * Soft shapes have no detail, so they are worked out on a coarse grid, smoothed
 * to a quarter of the screen's size and enlarged from there. Every picture is a
 * function of the time alone: it can be paused, and the still one on the lock
 * screen is the same picture. Task context only (XMM registers). */
#ifndef CAREOS_LIVEWALL_H
#define CAREOS_LIVEWALL_H
#include "pure.h"

enum { LIVE_DRIFT = 0, LIVE_MIST, LIVE_FIREFLIES, LIVE_COUNT };
#define LIVE_T0 60000u                  /* the moment the still pictures show, and where the motion starts */

const char *livewall_name(u32 style);
/* The picture at time t (ms), 0xRRGGBB, w pixels to a row. False: no memory. */
bool livewall_draw(u32 *px, i32 w, i32 h, u32 style, bool dark, u32 accent, u32 t);
/* The same at full size, by way of a quarter-size one when it is large. */
bool livewall_still(u32 *px, i32 w, i32 h, u32 style, bool dark, u32 accent, u32 t);

/* How long to wait between pictures when a frame takes this long: 32, 64 or 128
 * ms, or 0 when the machine is too slow to move it at all. now: what it is. */
u32 livewall_pace(u32 frame_us, u32 now);
#endif
