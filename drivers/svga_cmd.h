/* drivers/svga_cmd.h -- VMSVGA 2D command encoders (pure; host-tested). */
#ifndef SVGA_CMD_H
#define SVGA_CMD_H
#include "svga_fifo.h"

#define SVGA_CMD_UPDATE     1
#define SVGA_CMD_RECT_COPY  3
#define SVGA_CAP_RECT_COPY  0x00000002u

/* Both clamp the rect(s) to the screen first; return false and emit nothing
 * if nothing is left, the FIFO is wedged, or (rect copy) the cap is missing. */
bool svga_cmd_update(svga_fifo_t *f, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h);
bool svga_cmd_rect_copy(svga_fifo_t *f, u32 caps, i32 sx, i32 sy, i32 dx, i32 dy,
                        i32 w, i32 h, u32 scr_w, u32 scr_h);
#endif
