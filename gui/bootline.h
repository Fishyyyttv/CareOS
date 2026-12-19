/* gui/bootline.h -- the start screen's list (pure, host-tested): which rows are
 * there, what they say and when it is over. It only follows: a row is done when
 * the thing itself is, and one that takes long holds the list. */
#ifndef CAREOS_BOOTLINE_H
#define CAREOS_BOOTLINE_H
#include "pure.h"

enum { BOOT_CPU, BOOT_MEM, BOOT_DISPLAY, BOOT_DISK, BOOT_NET, BOOT_INPUT, BOOT_CLOCK, BOOT_COMP, BOOT_FLOWS, BOOT_ROWS };
enum { BOOT_WAIT = 0, BOOT_OK, BOOT_NONE, BOOT_BAD };      /* under way; there; not there; there but not right */

#define BOOT_FIRST_MS 700u       /* the mark first */
#define BOOT_ROW_MS   140u       /* a row is written out */
#define BOOT_HOLD_MS  700u       /* after the last one */

typedef struct {
    u32 n;                       /* rows begun */
    u32 at[BOOT_ROWS];           /* when */
    u32 ready;                   /* rows whose state is known */
    u32 done_at;                 /* 0: not yet */
} bootline_t;

/* ms since the start screen appeared; state: BOOT_* for each row. quick: the rows are there at once
 * (fast start, reduced motion), and so is the end. */
void bootline_tick(bootline_t *b, u32 ms, const u8 state[BOOT_ROWS], bool quick);
bool bootline_over(const bootline_t *b, u32 ms, bool quick);
u32  bootline_typed(const bootline_t *b, u32 row, u32 ms, bool quick);      /* 0..256 of the row */

/* CSS cubic-bezier(x1, y1, x2, y2) in hundredths, t and result 0..65536. */
i32  bootline_bezier(i32 x1, i32 y1, i32 x2, i32 y2, i32 t);

/* Row y of a ring around (cx, cy) between the radii r0 and r1, all Q8, smooth at
 * its edges: lays color over dst[0..w) with alpha 0..256. */
void bootline_ring(u32 *dst, i32 w, i32 y, i32 cx, i32 cy, i32 r0, i32 r1, u32 color, u32 alpha);
/* The same ring, only its first turn/65536 clockwise from the top. */
void bootline_arc(u32 *dst, i32 w, i32 y, i32 cx, i32 cy, i32 r0, i32 r1, u32 color, u32 alpha, i32 turn);
i32  bootline_sin(i32 turn);                                   /* 65536 = once round; result Q16 */
void bootline_mix(u32 *dst, const u32 *a, const u32 *b, u32 n, u32 t);      /* a..b, t 0..256 */
#endif
