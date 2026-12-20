/* gui/render_backend.c -- the present backends (see render_backend.h). */
#include "render_backend.h"
#include "gui.h"

bool gfx_vgpu_present = true;

static bool vgpu_usable(void) { return gfx_vgpu_present && vgpu_active(); }
static const render_backend_t VGPU = {
    "virtio-gpu", vgpu_usable, vgpu_bind, vgpu_unbind, vgpu_present_rect, vgpu_end_frame, vgpu_kick, vgpu_settle,
};

/* VMSVGA guest memory region: off by default (see GMR_PRESENT_DEFAULT in gfx.c). */
static bool gmr_usable(void) { return gfx_gmr_present && gfx_gpu_present && gpu_active(); }
static bool gmr_bind(u32 *buf, u32 w, u32 h) { return gpu_gmr_bind(buf, (size_t)w * h * 4u, w * 4u); }
/* Waiting matters: the host must finish reading before the next frame paints over it. */
static const render_backend_t GMR = {
    "gmr", gmr_usable, gmr_bind, gpu_gmr_unbind, gpu_blit_rect, gpu_sync, NULL, NULL,
};

const render_backend_t *render_backend_pick(void) {
    if (VGPU.usable()) return &VGPU;
    if (GMR.usable())  return &GMR;
    return NULL;
}
