/* gui/cscale.h -- how big a window's content is drawn (pure; host-tested).
 *
 * A window can show its content larger than it lays it out: at scale 2 an app
 * in an 800 px wide window lays out 400 px and every pixel it draws covers two.
 * Stretching a window on the canvas changes the scale (the content grows with
 * the window); on the classic desktop it changes the size (the content reflows).
 * Q16; 0 means 1. */
#ifndef CAREOS_CSCALE_H
#define CAREOS_CSCALE_H
#include "pure.h"

#define CSCALE_ONE 65536u
#define CSCALE_MIN (CSCALE_ONE / 2u)
#define CSCALE_MAX (CSCALE_ONE * 4u)

u32 cscale_get(u32 s);
i32 cscale_logical(i32 len, u32 s);                 /* a length on screen, laid out */
i32 cscale_to_content(i32 origin, i32 p, u32 s);    /* a point, measured from origin */
u32 cscale_step(u32 s);   /* the nearest size Linux programs can be told: 120ths (gui/wl) */
/* The scale after a resize from width w0 to w1 that started at s0. */
u32 cscale_after_resize(u32 s0, i32 w0, i32 w1, bool stretch);

#endif
