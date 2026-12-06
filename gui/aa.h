/* gui/aa.h -- anti-aliased corner coverage (v0.10 exact drawing; pure, host-tested).
 *
 * A rounded corner of radius r is the top-left r x r quadrant of a disc whose
 * centre sits on the pixel grid corner (r, r). Each pixel gets the share of it
 * the disc covers (0..255), estimated from the distance of the pixel's centre
 * to the arc: clamp(r - d + 0.5). Other corners mirror the same mask, so all
 * four corners of a box are identical: no off-by-one between left and right. */
#ifndef CAREOS_AA_H
#define CAREOS_AA_H
#include "pure.h"

#define AA_MAX_R 64

/* out[j * r + i]: coverage of quadrant pixel (i, j); (0,0) is the outer corner. */
void aa_corner_fill(i32 r, u8 *out);
/* A 1 px outline's corner: the outer arc minus the arc 1 px inside it. */
void aa_ring_fill(i32 r, u8 *out);
/* Coverage of a disc of radius r (Q8: r8 = r * 256) centred at (0,0) for the
 * pixel whose centre is at (dx2/2, dy2/2) -- dx2, dy2 are twice the offset. */
u8 aa_disc_cov(i32 r8, i32 dx2, i32 dy2);

#endif
