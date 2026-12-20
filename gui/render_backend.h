/* gui/render_backend.h -- how a finished back buffer reaches the screen.
 * The compositor draws into the CPU back buffer; a backend lets the device read
 * that buffer itself (VirtIO-GPU transfers, VMSVGA GMR blits) instead of the CPU
 * copying the damaged rects into the framebuffer. With no backend, or when one
 * refuses a rect, gfx.c copies it with the CPU as before. A future 3D backend
 * (virgl, a real GPU) takes over here, and later scaling, blending and blur. */
#ifndef RENDER_BACKEND_H
#define RENDER_BACKEND_H
#include "kernel.h"

typedef struct render_backend {
    const char *name;                                /* "virtio-gpu", "gmr" */
    bool (*usable)(void);                            /* device up and the backend wanted */
    bool (*bind)(u32 *buf, u32 w, u32 h);            /* buf: packed w x h, 0x00RRGGBB */
    void (*unbind)(void);
    bool (*present)(i32 x, i32 y, i32 w, i32 h);     /* false: copy this rect with the CPU */
    void (*end_frame)(void);                         /* once per frame, after the rects: waits for the host */
    /* Optional, both or neither: send the frame without waiting, and wait for it
     * later, just before anything paints the back buffer again. */
    void (*kick)(void);
    void (*settle)(void);
} render_backend_t;

/* The first usable backend, in order of preference, or NULL. */
const render_backend_t *render_backend_pick(void);

extern bool gfx_vgpu_present;                        /* use VirtIO-GPU when it is up ("novgpu" turns it off) */
#endif
