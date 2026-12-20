/* CareOS - drivers/virtio_gpu.c
 * VirtIO-GPU 2D (QEMU -vga virtio / -device virtio-vga, virtio-gpu-pci).
 * The CPU back buffer becomes the backing store of one host resource, which is
 * the scanout; a frame sends TRANSFER_TO_HOST_2D + RESOURCE_FLUSH for the damaged
 * rects only, instead of the CPU copying them into the framebuffer.
 * Everything is optional: vgpu_init() returning false, or a command the host
 * refuses, leaves the GRUB/VBE framebuffer path as it was. Polled, controlq only. */
#include "kernel.h"
#include "virtio.h"
#include "vgpu_cmd.h"

#define VIRTIO_ID_GPU 16
#define RES_ID        1u
#define SLOTS         64u                 /* requests in flight; 2 descriptors each */
#define WAIT_MS       100u                /* a frame the host has not taken in 100 ms: give up */

static virtio_dev_t g_vd;
static vq_t         g_cq;
static u8           g_cq_mem[VQ_BYTES] __attribute__((aligned(4096)));
static u8           g_req[SLOTS][64] __attribute__((aligned(64)));
static u8           g_resp[SLOTS][VGPU_DISPLAY_INFO_BYTES] __attribute__((aligned(64)));
static bool         g_busy[SLOTS];
static u32          g_slots, g_next, g_inflight, g_errors, g_queued;
static bool         g_up, g_bound;
static u32          g_w, g_h, g_mode_w, g_mode_h;

static void say(const char *a, u32 v, const char *b) {
    char n[12];
    serial_write(a); kutoa(v, n, 10); serial_write(n); serial_write(b);
}

bool vgpu_active(void) { return g_up; }
bool vgpu_bound(void)  { return g_up && g_bound; }

/* Take every finished request off the used ring. */
static void reap(void) {
    u16 id; u32 len;
    while (virtq_poll(&g_cq, &id, &len)) {
        u32 s = (u32)id / 2u;
        if (s >= g_slots || !g_busy[s]) continue;
        if (!vgpu_resp_ok(g_resp[s]) && g_errors++ < 4) say("[vgpu] command refused: ", vgpu_resp_type(g_resp[s]), "\n");
        g_busy[s] = false;
        g_inflight--;
    }
}

/* Ring the doorbell for what was queued, then wait until the host has done all of it. */
static bool drain(void) {
    if (g_queued) { virtio_notify(&g_vd, &g_cq); g_queued = 0; }
    u32 t0 = timer_ms();                    /* the TSC clock is not calibrated this early in boot */
    for (u32 i = 0; g_inflight; i++) {
        reap();
        if (!g_inflight) break;
        if ((i & 1023u) == 0 && (timer_ms() - t0 > WAIT_MS || i > 400000000u)) {
            say("[vgpu] host stopped answering, in flight ", g_inflight, "\n");
            return false;
        }
        __asm__ volatile("pause");
    }
    return true;
}

/* A free slot, waiting for one if all are in flight. */
static int slot(void) {
    for (u32 tries = 0; tries < 2; tries++) {
        for (u32 i = 0; i < g_slots; i++) {
            u32 s = (g_next + i) % g_slots;
            if (!g_busy[s]) { g_next = (s + 1) % g_slots; return (int)s; }
        }
        if (!drain()) return -1;
    }
    return -1;
}

static bool queue(int s, u32 len, u32 resp_len) {
    if (s < 0 || !len) return false;
    u16 d = (u16)(s * 2);
    kmemset(g_resp[s], 0, 24);
    g_cq.desc[d]     = (vq_desc_t){ (u64)(uintptr_t)g_req[s],  len,      VIRTQ_DESC_F_NEXT,  (u16)(d + 1) };
    g_cq.desc[d + 1] = (vq_desc_t){ (u64)(uintptr_t)g_resp[s], resp_len, VIRTQ_DESC_F_WRITE, 0 };
    g_busy[s] = true; g_inflight++; g_queued++;
    virtq_submit(&g_cq, d);
    return true;
}

/* One request, waited for; true if the host said OK. */
static bool call(u32 (*enc)(u8 *), u32 resp_len, u8 *resp_out) {
    int s = slot();
    if (s < 0 || !queue(s, enc(g_req[s]), resp_len) || !drain()) return false;
    if (resp_out) kmemcpy(resp_out, g_resp[s], resp_len);
    return vgpu_resp_ok(g_resp[s]);
}
static u32 s_a, s_b, s_c, s_d; static u64 s_addr;
static u32 enc_info(u8 *o)    { return vgpu_display_info(o); }
static u32 enc_create(u8 *o)  { return vgpu_create_2d(o, RES_ID, VGPU_FORMAT_B8G8R8X8, s_a, s_b); }
static u32 enc_attach(u8 *o)  { return vgpu_attach_backing(o, RES_ID, s_addr, s_a); }
static u32 enc_scanout(u8 *o) { return vgpu_set_scanout(o, 0, s_c, s_a, s_b); }
static u32 enc_detach(u8 *o)  { return vgpu_detach_backing(o, RES_ID); }
static u32 enc_unref(u8 *o)   { return vgpu_unref(o, RES_ID); }
static u32 enc_flush(u8 *o)   { return vgpu_flush(o, RES_ID, 0, 0, (i32)s_a, (i32)s_b, s_a, s_b); }
static u32 enc_xfer(u8 *o)    { return vgpu_transfer_2d(o, RES_ID, 0, 0, (i32)s_a, (i32)s_b, s_a, s_b); }
static u32 enc_rect_xfer(u8 *o)  { return vgpu_transfer_2d(o, RES_ID, (i32)s_a, (i32)s_b, (i32)s_c, (i32)s_d, g_w, g_h); }
static u32 enc_rect_flush(u8 *o) { return vgpu_flush(o, RES_ID, (i32)s_a, (i32)s_b, (i32)s_c, (i32)s_d, g_w, g_h); }

static bool start(pci_device_t *p) {
    if (virtio_dev_init(p, &g_vd, 0)) { serial_write("[vgpu] device init failed\n"); return false; }
    if (virtio_vq_setup(&g_vd, 0, &g_cq, g_cq_mem)) { serial_write("[vgpu] no control queue\n"); return false; }
    g_slots = g_cq.size / 2u < SLOTS ? g_cq.size / 2u : SLOTS;
    if (g_slots < 4) { serial_write("[vgpu] control queue too small\n"); return false; }
    virtio_driver_ok(&g_vd);
    g_up = true;
    u8 info[VGPU_DISPLAY_INFO_BYTES];
    if (!call(enc_info, VGPU_DISPLAY_INFO_BYTES, info) || !vgpu_first_mode(info, &g_mode_w, &g_mode_h))
        g_mode_w = g_mode_h = 0;
    pci_claim(p, "VirtIO GPU");
    say("[vgpu] virtio-gpu ok queue=", g_cq.size, "");
    say(" display=", g_mode_w, "x"); say("", g_mode_h, "\n");
    return true;
}

/* fb_addr: GRUB's framebuffer. Only the card that shows it may take over the
 * screen: virtio-vga has it in BAR0. A second card (virtio-gpu-pci next to
 * another display) is left alone, or the screen in use would stop changing. */
bool vgpu_init(u32 fb_addr) {
    if (g_up) return true;                           /* already the boot display */
    pci_device_t *p = virtio_find(VIRTIO_ID_GPU, 0);
    if (!p) { serial_write("[vgpu] no device\n"); return false; }
    u32 bar0 = (p->bar[0] & 1u) ? 0 : (p->bar[0] & ~0xFu);
    if (!bar0 || fb_addr < bar0 || fb_addr - bar0 >= 0x10000000u) {
        serial_write("[vgpu] not the boot display: left alone\n");
        return false;
    }
    return start(p);
}

/* No usable boot framebuffer (virtio-gpu-pci without a VGA card: GRUB leaves a
 * text-mode buffer): the screen is drawn in RAM and only this card shows it.
 * Returns that buffer, w x h x 32 packed, or NULL. */
u32 *vgpu_boot_display(u32 *w, u32 *h) {
    pci_device_t *p = virtio_find(VIRTIO_ID_GPU, 0);
    if (!p || !start(p)) return NULL;
    u32 bw = g_mode_w ? g_mode_w : 1280u, bh = g_mode_h ? g_mode_h : 800u;
    if (bw > 3840u) bw = 3840u;
    if (bh > 2160u) bh = 2160u;
    u8 *raw = (u8 *)kmalloc((size_t)bw * bh * 4u + 4096u);
    if (!raw) { vgpu_handoff(); return NULL; }
    u32 *buf = (u32 *)(((uintptr_t)raw + 4095u) & ~(uintptr_t)4095u);
    kmemset(buf, 0, (size_t)bw * bh * 4u);
    say("[vgpu] no usable boot framebuffer: the screen is drawn in RAM, ", bw, "x"); say("", bh, "\n");
    *w = bw; *h = bh;
    return buf;
}

void vgpu_unbind(void) {
    if (!g_up || !g_bound) return;
    drain();
    s_a = g_w; s_b = g_h; s_c = 0;
    call(enc_scanout, 24, NULL);                     /* stop showing it first */
    call(enc_detach, 24, NULL);
    call(enc_unref, 24, NULL);
    g_bound = false;
}

/* The w x h back buffer becomes the scanout. Its rows must be packed (pitch w * 4);
 * the kernel is identity-mapped, so its address is also its physical address. */
bool vgpu_bind(u32 *buf, u32 w, u32 h) {
    if (!g_up || !buf || !w || !h) return false;
    if (g_bound) vgpu_unbind();
    g_w = w; g_h = h; g_errors = 0;
    s_a = w; s_b = h;
    if (!call(enc_create, 24, NULL)) { serial_write("[vgpu] create refused\n"); return false; }
    s_addr = (u64)(uintptr_t)buf; s_a = w * h * 4u;
    bool ok = call(enc_attach, 24, NULL);
    s_a = w; s_b = h; s_c = RES_ID;
    ok = ok && call(enc_xfer, 24, NULL) && call(enc_scanout, 24, NULL) && call(enc_flush, 24, NULL);
    if (!ok) {
        serial_write("[vgpu] scanout refused\n");
        call(enc_unref, 24, NULL);
        return false;
    }
    g_bound = true;
    say("[vgpu] scanout ", w, "x"); say("", h, " from the back buffer\n");
    return true;
}

/* Queue one damaged rect; false only if the device is gone (copy it with the CPU). */
bool vgpu_present_rect(i32 x, i32 y, i32 w, i32 h) {
    if (!g_up || !g_bound) return false;
    s_a = (u32)x; s_b = (u32)y; s_c = (u32)w; s_d = (u32)h;
    int s = slot();
    if (s < 0) return false;
    if (!queue(s, enc_rect_xfer(g_req[s]), 24)) return true;      /* nothing on screen */
    s = slot();
    if (s < 0) return false;
    queue(s, enc_rect_flush(g_req[s]), 24);
    return true;
}

/* One doorbell per frame, then wait: the host reads the back buffer, which the
 * next frame is about to paint over. A host that stops answering ends the driver. */
void vgpu_end_frame(void) {
    if (!g_up || !g_bound) return;
    if (!drain() || g_errors > 16) vgpu_handoff();
}

/* The desktop's own frames: the host copies while the next frame is being
 * prepared, and vgpu_settle() waits before anything paints the back buffer. */
void vgpu_kick(void) {
    if (!g_up || !g_bound || !g_queued) return;
    virtio_notify(&g_vd, &g_cq);
    g_queued = 0;
}
void vgpu_settle(void) {
    if (!g_up || !g_bound || !g_inflight) return;
    if (!drain() || g_errors > 16) vgpu_handoff();
}

/* Give the screen back to the VGA side (panic screen, or the device failed):
 * a reset ends the virtio scanout and virtio-vga shows its framebuffer again. */
void vgpu_handoff(void) {
    if (!g_up) return;
    virtio_reset(&g_vd);
    g_up = g_bound = false;
    serial_write("[vgpu] handed the screen back to the framebuffer\n");
}
