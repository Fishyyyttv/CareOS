/* drivers/svga_cmd.c -- VMSVGA 2D command encoders (pure; host-tested). */
#include "svga_cmd.h"

#define CMD_SPIN 65536u   /* bounded wait for FIFO space; NULL after this */

/* Clip the span [p, p+len) to [0, lim). Returns the amount trimmed from the
 * low side (so a paired coordinate can shift with it); len may go <= 0. */
static i32 clip_span(i32 *p, i32 *len, i32 lim) {
    i32 trimmed = 0;
    if (*p < 0) { trimmed = -*p; *len -= trimmed; *p = 0; }
    if (*p + *len > lim) *len = lim - *p;
    return trimmed;
}

bool svga_cmd_update(svga_fifo_t *f, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h) {
    clip_span(&x, &w, (i32)scr_w);
    clip_span(&y, &h, (i32)scr_h);
    if (w <= 0 || h <= 0) return false;
    u32 *c = svga_fifo_reserve(f, 20, CMD_SPIN);
    if (!c) return false;
    c[0] = SVGA_CMD_UPDATE; c[1] = (u32)x; c[2] = (u32)y; c[3] = (u32)w; c[4] = (u32)h;
    svga_fifo_commit(f, 20);
    return true;
}

bool svga_cmd_rect_copy(svga_fifo_t *f, u32 caps, i32 sx, i32 sy, i32 dx, i32 dy,
                        i32 w, i32 h, u32 scr_w, u32 scr_h) {
    if (!(caps & SVGA_CAP_RECT_COPY)) return false;
    dx += clip_span(&sx, &w, (i32)scr_w);       /* src first: dst moves with it */
    dy += clip_span(&sy, &h, (i32)scr_h);
    sx += clip_span(&dx, &w, (i32)scr_w);       /* then dst: src moves with it */
    sy += clip_span(&dy, &h, (i32)scr_h);
    if (w <= 0 || h <= 0) return false;
    u32 *c = svga_fifo_reserve(f, 28, CMD_SPIN);
    if (!c) return false;
    c[0] = SVGA_CMD_RECT_COPY;
    c[1] = (u32)sx; c[2] = (u32)sy; c[3] = (u32)dx; c[4] = (u32)dy; c[5] = (u32)w; c[6] = (u32)h;
    svga_fifo_commit(f, 28);
    return true;
}
