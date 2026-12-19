/* gui/shadow9.h -- one soft shadow, made once and stretched around any window
 * (pure; host-tested).
 *
 * The tile is the top-left quarter of a blurred rounded square: n x n alphas,
 * (0,0) its outer corner. The other corners mirror it, the edges repeat its last
 * row or column, so a window of any size takes one lookup per row. */
#ifndef CAREOS_SHADOW9_H
#define CAREOS_SHADOW9_H
#include "pure.h"

#define SHADOW9_MAX 160

typedef struct { i32 n, reach; u8 a[SHADOW9_MAX * SHADOW9_MAX]; } shadow9_t;

/* reach: how far the shadow extends past the body, whose corner radius is r.
 * scratch: shadow9_scratch(r, reach) bytes. False if n would pass SHADOW9_MAX. */
size_t shadow9_scratch(i32 r, i32 reach);
bool   shadow9_make(shadow9_t *t, i32 r, i32 reach, u16 *scratch);

/* Alphas of shadow pixels [x0, x1) in one row of a shadow w x h pixels large
 * (the body plus its reach on every side), drawn with `step` tile pixels per
 * pixel (Q16) and scaled by strength/255. */
void shadow9_row(const shadow9_t *t, i32 w, i32 h, i32 row, u32 step, u8 strength, i32 x0, i32 x1, u8 *out);
/* Rows from here to the mirrored place all look the same. */
i32  shadow9_flat(const shadow9_t *t, u32 step);

#endif
