/* drivers/vgpu_cmd.h -- VirtIO-GPU 2D request encoders and response readers
 * (pure; host-tested). Layouts follow the VirtIO 1.1 spec, section 5.7.6. Each
 * encoder writes one request into `out` and returns its length in bytes; the
 * rect ones clamp to the screen first and return 0 (writing nothing) when no
 * part of the rect is left. */
#ifndef VGPU_CMD_H
#define VGPU_CMD_H
#include "pure.h"

#define VGPU_CMD_GET_DISPLAY_INFO        0x0100u
#define VGPU_CMD_RESOURCE_CREATE_2D      0x0101u
#define VGPU_CMD_RESOURCE_UNREF          0x0102u
#define VGPU_CMD_SET_SCANOUT             0x0103u
#define VGPU_CMD_RESOURCE_FLUSH          0x0104u
#define VGPU_CMD_TRANSFER_TO_HOST_2D     0x0105u
#define VGPU_CMD_RESOURCE_ATTACH_BACKING 0x0106u
#define VGPU_CMD_RESOURCE_DETACH_BACKING 0x0107u
#define VGPU_RESP_OK_NODATA              0x1100u
#define VGPU_RESP_OK_DISPLAY_INFO        0x1101u

#define VGPU_FORMAT_B8G8R8X8   2u        /* a u32 0x00RRGGBB in memory */
#define VGPU_HDR_BYTES         24u
#define VGPU_MAX_SCANOUTS      16u
#define VGPU_DISPLAY_INFO_BYTES (VGPU_HDR_BYTES + VGPU_MAX_SCANOUTS * 24u)
#define VGPU_REQ_MAX           56u       /* the largest request here */

u32 vgpu_display_info(u8 *out);
u32 vgpu_create_2d(u8 *out, u32 res, u32 format, u32 w, u32 h);
/* One backing entry: the resource's pixels are `len` bytes at physical `addr`, rows packed. */
u32 vgpu_attach_backing(u8 *out, u32 res, u64 addr, u32 len);
u32 vgpu_detach_backing(u8 *out, u32 res);
u32 vgpu_unref(u8 *out, u32 res);
/* Show resource `res` (0 = nothing) on `scanout`, whole w x h. */
u32 vgpu_set_scanout(u8 *out, u32 scanout, u32 res, u32 w, u32 h);
/* Copy a rect of the backing (row pitch scr_w * 4) into the host resource. */
u32 vgpu_transfer_2d(u8 *out, u32 res, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h);
/* Show what the host resource holds in that rect. */
u32 vgpu_flush(u8 *out, u32 res, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h);

u32  vgpu_resp_type(const u8 *resp);
bool vgpu_resp_ok(const u8 *resp);                 /* any OK_* response */
/* The size of the first enabled scanout of a display-info response. */
bool vgpu_first_mode(const u8 *resp, u32 *w, u32 *h);
#endif
