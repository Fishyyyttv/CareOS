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

/* Guest memory regions + GMR framebuffer blits (SVGA_CAP_GMR2). */
#define SVGA_CAP_GMR2                 0x00400000u
#define SVGA_CMD_DEFINE_GMRFB         36
#define SVGA_CMD_BLIT_GMRFB_TO_SCREEN 37
#define SVGA_CMD_DEFINE_GMR2          41
#define SVGA_CMD_REMAP_GMR2           42
#define SVGA_GMR_MAX_PAGES            4000 /* 20 + 4 * 4000 bytes fits SVGA_FIFO_MAX_CMD: up to ~16 MB */

bool svga_cmd_define_gmr2(svga_fifo_t *f, u32 id, u32 num_pages);
/* ONE remap command mapping GMR pages [0, n) to physical pages first_ppn.. first_ppn+n-1. VirtualBox
 * appeared to apply only the first remap (observed), so the whole list goes in one command (as vmwgfx does). */
bool svga_cmd_remap_gmr2_contig(svga_fifo_t *f, u32 id, u32 first_ppn, u32 n);
/* The GMR framebuffer: GMR id, byte offset of pixel (0,0), pitch; always 32 bpp / depth 24. */
bool svga_cmd_define_gmrfb(svga_fifo_t *f, u32 gmr_id, u32 offset, u32 bytes_per_line);
/* Copy rect from the GMRFB (same x,y) to the screen; clamped to the screen. */
bool svga_cmd_blit_gmrfb(svga_fifo_t *f, i32 x, i32 y, i32 w, i32 h, u32 screen_id, u32 scr_w, u32 scr_h);
#endif
