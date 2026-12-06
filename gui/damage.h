/* gui/damage.h -- what changed this frame (v0.10 compositor, pure; host-tested).
 *
 * Sources that know exactly which pixels they change (Pip in the Shelf, the
 * Home caret, a window being dragged, the cursor) add rectangles. Anything
 * else marks the frame full. The main loop composes a partial frame only when
 * every reason it was asked for came with rectangles; otherwise it composes
 * the whole screen exactly as before. */
#ifndef CAREOS_DAMAGE_H
#define CAREOS_DAMAGE_H
#include "pure.h"

#define DAMAGE_MAX 16

typedef struct { i32 x, y, w, h; } damage_rect_t;

typedef struct {
    damage_rect_t r[DAMAGE_MAX];
    u32  n;
    bool full;
} damage_t;

void damage_reset(damage_t *d);
void damage_add(damage_t *d, i32 x, i32 y, i32 w, i32 h);
void damage_mark_full(damage_t *d);
/* Bounding box of the damage, clamped to the screen. False when the frame
 * must be full: marked full, nothing added, or the box covers more than
 * max_permille of the screen (a big box saves too little to be worth it). */
bool damage_box(const damage_t *d, i32 screen_w, i32 screen_h, u32 max_permille, damage_rect_t *out);
/* Up to max_out boxes covering the damage, clamped to the screen. Rects that
 * overlap or sit close are merged; past max_out the pair whose union grows
 * least is merged. Returns 0 (compose the whole frame) when marked full,
 * empty, or the boxes together cover more than max_permille of the screen. */
u32 damage_boxes(const damage_t *d, i32 screen_w, i32 screen_h, u32 max_permille,
                 damage_rect_t *out, u32 max_out);

/* The process-wide collector the GUI uses. */
extern damage_t g_damage;
static inline void gui_damage(i32 x, i32 y, i32 w, i32 h) { damage_add(&g_damage, x, y, w, h); }
static inline void gui_damage_full(void) { damage_mark_full(&g_damage); }

#endif
