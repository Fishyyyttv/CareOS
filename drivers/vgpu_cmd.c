/* drivers/vgpu_cmd.c -- VirtIO-GPU 2D request encoders (pure; host-tested).
 * Byte by byte, little-endian, so the layout never depends on struct packing. */
#include "vgpu_cmd.h"

static void p32(u8 *o, u32 v) { o[0] = (u8)v; o[1] = (u8)(v >> 8); o[2] = (u8)(v >> 16); o[3] = (u8)(v >> 24); }
static void p64(u8 *o, u64 v) { p32(o, (u32)v); p32(o + 4, (u32)(v >> 32)); }
static u32  g32(const u8 *o)  { return (u32)o[0] | (u32)o[1] << 8 | (u32)o[2] << 16 | (u32)o[3] << 24; }

/* Header plus a zeroed body of `len` bytes in all. */
static u32 start(u8 *o, u32 type, u32 len) {
    for (u32 i = 0; i < len; i++) o[i] = 0;
    p32(o, type);
    return len;
}
static void rect(u8 *o, u32 x, u32 y, u32 w, u32 h) { p32(o, x); p32(o + 4, y); p32(o + 8, w); p32(o + 12, h); }

/* Clamp to the screen; false if nothing is left. */
static bool clamp(i32 *x, i32 *y, i32 *w, i32 *h, u32 sw, u32 sh) {
    if (*w <= 0 || *h <= 0) return false;
    i64 x0 = *x, y0 = *y, x1 = (i64)*x + *w, y1 = (i64)*y + *h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (i64)sw) x1 = sw;
    if (y1 > (i64)sh) y1 = sh;
    if (x0 >= x1 || y0 >= y1) return false;
    *x = (i32)x0; *y = (i32)y0; *w = (i32)(x1 - x0); *h = (i32)(y1 - y0);
    return true;
}

u32 vgpu_display_info(u8 *out) { return start(out, VGPU_CMD_GET_DISPLAY_INFO, VGPU_HDR_BYTES); }

u32 vgpu_create_2d(u8 *out, u32 res, u32 format, u32 w, u32 h) {
    u32 n = start(out, VGPU_CMD_RESOURCE_CREATE_2D, 40);
    p32(out + 24, res); p32(out + 28, format); p32(out + 32, w); p32(out + 36, h);
    return n;
}

u32 vgpu_attach_backing(u8 *out, u32 res, u64 addr, u32 len) {
    u32 n = start(out, VGPU_CMD_RESOURCE_ATTACH_BACKING, 48);
    p32(out + 24, res); p32(out + 28, 1);
    p64(out + 32, addr); p32(out + 40, len);
    return n;
}

u32 vgpu_detach_backing(u8 *out, u32 res) {
    u32 n = start(out, VGPU_CMD_RESOURCE_DETACH_BACKING, 32);
    p32(out + 24, res);
    return n;
}

u32 vgpu_unref(u8 *out, u32 res) {
    u32 n = start(out, VGPU_CMD_RESOURCE_UNREF, 32);
    p32(out + 24, res);
    return n;
}

u32 vgpu_set_scanout(u8 *out, u32 scanout, u32 res, u32 w, u32 h) {
    u32 n = start(out, VGPU_CMD_SET_SCANOUT, 48);
    rect(out + 24, 0, 0, w, h);
    p32(out + 40, scanout); p32(out + 44, res);
    return n;
}

u32 vgpu_transfer_2d(u8 *out, u32 res, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h) {
    if (!clamp(&x, &y, &w, &h, scr_w, scr_h)) return 0;
    u32 n = start(out, VGPU_CMD_TRANSFER_TO_HOST_2D, 56);
    rect(out + 24, (u32)x, (u32)y, (u32)w, (u32)h);
    p64(out + 40, (u64)(u32)y * scr_w * 4u + (u64)(u32)x * 4u);
    p32(out + 48, res);
    return n;
}

u32 vgpu_flush(u8 *out, u32 res, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h) {
    if (!clamp(&x, &y, &w, &h, scr_w, scr_h)) return 0;
    u32 n = start(out, VGPU_CMD_RESOURCE_FLUSH, 48);
    rect(out + 24, (u32)x, (u32)y, (u32)w, (u32)h);
    p32(out + 40, res);
    return n;
}

u32  vgpu_resp_type(const u8 *resp) { return g32(resp); }
bool vgpu_resp_ok(const u8 *resp)   { u32 t = g32(resp); return t >= 0x1100u && t < 0x1200u; }

bool vgpu_first_mode(const u8 *resp, u32 *w, u32 *h) {
    if (g32(resp) != VGPU_RESP_OK_DISPLAY_INFO) return false;
    for (u32 i = 0; i < VGPU_MAX_SCANOUTS; i++) {
        const u8 *m = resp + VGPU_HDR_BYTES + i * 24u;      /* rect x,y,w,h; enabled; flags */
        if (g32(m + 16) && g32(m + 8) && g32(m + 12)) { *w = g32(m + 8); *h = g32(m + 12); return true; }
    }
    return false;
}
