/* gui/layers.h -- layer surfaces: where each piece of the desktop's own UI
 * sits (pure, host-tested). The camera never moves them.
 *
 * A layer has a role (what it is above and below), an anchor (the screen edges
 * it holds on to) with margins, a size, and says whether clicks reach it.
 * `exclusive` is how much of its edge it keeps for itself: the classic desktop
 * never puts a window there, the spatial one only centres and fills around it. */
#ifndef CAREOS_LAYERS_H
#define CAREOS_LAYERS_H
#include "pure.h"

#define LAYER_MAX 8

typedef enum { LAYER_BACKGROUND, LAYER_BOTTOM, LAYER_TOP, LAYER_OVERLAY } layer_role_t;
enum { LAYER_AT_TOP = 1, LAYER_AT_BOTTOM = 2, LAYER_AT_LEFT = 4, LAYER_AT_RIGHT = 8 };

typedef struct { i32 x, y, w, h; } layer_rect_t;
typedef struct {
    bool on;
    bool input;                        /* false: clicks go through to what is below */
    u8   role, anchor;
    i32  w, h;                         /* 0: from edge to edge, when both edges are held */
    i32  mt, mr, mb, ml;               /* margins; only the ones at held edges count */
    i32  exclusive;                    /* pixels from the edge of its one-sided anchor; 0: none */
} layer_t;

/* Held on one side it sits there, on both it stretches (w or h 0) or is centred, on neither it is centred. */
layer_rect_t layer_place(const layer_t *l, i32 sw, i32 sh);
/* What the exclusive zones leave of the screen. */
layer_rect_t layers_free(const layer_t *l, u32 n, i32 sw, i32 sh);
/* Indexes of the layers that are on, lowest first: by role, then in the order given. */
u32 layers_stack(const layer_t *l, u32 n, u8 *out);
/* The topmost layer at (x, y) that takes clicks, -1: none. */
int layer_at(const layer_t *l, u32 n, i32 sw, i32 sh, i32 x, i32 y);

#endif
