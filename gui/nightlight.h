/* gui/nightlight.h -- Night light: a warm colour pass over the finished frame.
 *
 * The compositor applies it last, inside the frame's damage boxes, so it costs
 * nothing extra on a partial frame and screenshots (taken before it) stay true
 * to colour. The setting lives in ~/.shell ("night <on> <strength> <schedule>"). */
#ifndef CAREOS_NIGHTLIGHT_H
#define CAREOS_NIGHTLIGHT_H
#include "pure.h"

/* Pure (host-tested). */
void nl_tint(u32 *px, u32 n, u32 strength);     /* strength 0..100 */
bool nl_scheduled_on(u32 hour);                 /* sunset to sunrise: 19:00 to 07:00 */

/* State (gui/nightlight.c, kernel build only). */
#ifndef HOST_TEST
bool nightlight_enabled(void);
u32  nightlight_strength(void);
bool nightlight_scheduled(void);
void nightlight_set(bool on, u32 strength, bool scheduled);   /* saved to ~/.shell */
bool nightlight_active_now(void);               /* enabled, and in its hours when scheduled */
#endif

#endif
