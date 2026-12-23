/* gui/par.h -- pixel work spread over the processors.
 *
 * par_rows(y0, y1, w, fn, arg) runs fn(arg, a, b) over bands of rows [a, b) that make
 * up [y0, y1). Processors that have nothing to do help the one that calls; it takes
 * bands as well and at the end waits only for bands others have begun, so nothing is
 * lost when nobody comes. Returns when every row is done.
 *
 * fn runs with interrupts off on the others: pixels only. No memory, no serial, no
 * locks, and scratch rows of its own: one per par_me(). w: about how many pixels'
 * worth of blending a row costs (a plain copy: a quarter of its width). */
#ifndef CAREOS_PAR_H
#define CAREOS_PAR_H
#include "pure.h"

#define PAR_MAX 8                                    /* processors, SMP_MAX_CPUS */
typedef void (*par_fn)(void *arg, i32 y0, i32 y1);

#if !defined(CAREOS_SMP) || defined(HOST_TEST) || defined(PAR_SERIAL)
static inline void par_rows(i32 y0, i32 y1, i32 w, par_fn fn, void *arg) { (void)w; if (y0 < y1) fn(arg, y0, y1); }
static inline u32  par_me(void) { return 0; }
static inline void par_crew(u32 px) { (void)px; }
static inline void par_rest(void) {}
static inline void par_drop(void) {}
#else
void par_rows(i32 y0, i32 y1, i32 w, par_fn fn, void *arg);
u32  par_me(void);                                   /* 0 .. PAR_MAX - 1 */
/* So many pixels are to be drawn now: worth waking the others for? They then stay
 * awake until par_rest(). */
void par_crew(u32 px);
void par_rest(void);
void par_drop(void);                                 /* the caller was torn out of its work (gui/hang.c): let go of it */
#endif
#endif
