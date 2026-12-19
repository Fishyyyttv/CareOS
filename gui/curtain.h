/* gui/curtain.h -- the Flow switch (pure, host-tested): three bands with bowed
 * edges cross the screen, the old Flow in front of them, the new one behind.
 * Four edges run over the screen one after the other: between two of them is a
 * band. Each is furthest ahead in the middle of the screen's height. */
#ifndef CAREOS_CURTAIN_H
#define CAREOS_CURTAIN_H
#include "pure.h"

#define CURTAIN_MS 820u
#define CURTAIN_EDGES 4

/* Where things are after ms, for a switch to the next Flow (right to left). */
typedef struct {
    i32 w, h;
    i32 edge[CURTAIN_EDGES];     /* Q8, at the top and bottom row */
    i32 bow;                     /* Q8, how much further ahead in the middle */
    i32 old_dx, new_dx;          /* how far the two pictures are shifted, pixels: <= 0, >= 0 */
} curtain_t;
void curtain_at(curtain_t *c, u32 ms, i32 w, i32 h);

/* The four edges in row y, Q8, each >= the one before. */
void curtain_row(const curtain_t *c, i32 y, i32 e[CURTAIN_EDGES]);

/* Paints row y, columns x0..x1. back: to the previous Flow, mirrored. */
void curtain_paint(const curtain_t *c, i32 y, i32 x0, i32 x1, bool back,
                   const u32 *from, const u32 *to, const u32 band[CURTAIN_EDGES - 1], u32 *dst);
#endif
