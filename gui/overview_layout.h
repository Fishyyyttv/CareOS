/* gui/overview_layout.h -- where the desktop overview's tiles go. Pure, host-tested. */
#ifndef CAREOS_OVERVIEW_LAYOUT_H
#define CAREOS_OVERVIEW_LAYOUT_H
#include "pure.h"
#include "desktops.h"

typedef struct { i32 x, y, w, h; } ov_box_t;

typedef struct {
    u32      n;                     /* desktops */
    bool     has_plus;
    ov_box_t strip;                 /* the whole bar, full width */
    ov_box_t tile[DESK_MAX];        /* thumbnails */
    ov_box_t name[DESK_MAX];        /* label under each thumbnail */
    ov_box_t close[DESK_MAX];       /* the little x on a thumbnail's corner */
    ov_box_t plus;                  /* the "new desktop" tile (after the last thumbnail) */
} ov_layout_t;

/* sw = screen width, top = y where the bar starts (below the menu bar). */
void ov_layout(ov_layout_t *L, u32 n, bool can_add, i32 sw, i32 top);
bool ov_hit(const ov_box_t *b, i32 x, i32 y);

#endif
