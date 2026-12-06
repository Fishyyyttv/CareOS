/* CareOS - drivers/vmsvga.c
 * VMware SVGA II ("VMSVGA") driver: VirtualBox VMSVGA and QEMU -vga vmware.
 * Detects the PCI device, negotiates SVGA_ID_2, owns the command FIFO and
 * pushes 2D updates. Everything is optional: gpu_init() returning false leaves
 * the GRUB/VBE framebuffer path untouched. */
#include "kernel.h"
#include "svga_cmd.h"

#define VMSVGA_VENDOR 0x15AD
#define VMSVGA_DEVICE 0x0405
#define SVGA_ID_2     0x90000002u

#define SVGA_INDEX_PORT 0u        /* 32-bit ports, offsets from PCI BAR0 */
#define SVGA_VALUE_PORT 1u

#define REG_ID            0
#define REG_ENABLE        1
#define REG_WIDTH         2
#define REG_HEIGHT        3
#define REG_MAX_WIDTH     4
#define REG_MAX_HEIGHT    5
#define REG_BPP           7
#define REG_BYTES_PER_LINE 12
#define REG_FB_START      13
#define REG_VRAM_SIZE     15
#define REG_CAPABILITIES  17
#define REG_MEM_SIZE      19
#define REG_CONFIG_DONE   20
#define REG_SYNC          21
#define REG_BUSY          22
#define REG_MEM_REGS      30
#define CAP_EXTENDED_FIFO 0x00008000u

static u16          g_io;
static svga_fifo_t  g_fifo;
static bool         g_up;
static u32          g_caps, g_vram, g_max_w, g_max_h, g_w, g_h;

static void reg_write(u32 reg, u32 val) { outl((u16)(g_io + SVGA_INDEX_PORT), reg); outl((u16)(g_io + SVGA_VALUE_PORT), val); }
static u32  reg_read(u32 reg)           { outl((u16)(g_io + SVGA_INDEX_PORT), reg); return inl((u16)(g_io + SVGA_VALUE_PORT)); }

static bool fallback(const char *why) {
    serial_write("[gpu] fallback: "); serial_write(why); serial_write("\n");
    g_up = false;
    return false;
}

/* Give up on the device after init: leave SVGA mode so the display falls back
 * to plain VGA scanout, and stop issuing commands. */
static void gpu_disable(const char *why) {
    reg_write(REG_ENABLE, 0);
    fallback(why);
}

bool gpu_active(void)      { return g_up; }
u32  gpu_caps(void)        { return g_caps; }
u32  gpu_vram_bytes(void)  { return g_vram; }
/* Bytes per row the device actually scans out (0 if the GPU is down). Callers
 * must use this, never assume width * 4: VirtualBox keeps the previous mode's
 * pitch unless the guest locks a new one (see gpu_set_mode). */
u32 gpu_pitch(void) { return g_up ? reg_read(REG_BYTES_PER_LINE) : 0; }

/* Program a packed w x h x 32 mode the way vmwgfx does: lock the pitch through
 * the FIFO first (the device otherwise keeps the previous mode's pitch, which
 * on VirtualBox is GRUB's 640x480 = 2560 and shears a wider screen), then the
 * mode registers, then re-assert ENABLE. */
#define FIFO_REG_CAPABILITIES 4
#define FIFO_REG_PITCHLOCK    8
#define FIFO_CAP_PITCHLOCK    (1u << 2)
#define CAP_PITCHLOCK         0x00020000u
#define REG_PITCHLOCK         32
static void set_regs(u32 w, u32 h) {
    if (g_caps & CAP_PITCHLOCK)                          /* same priority as vmw_kms_write_svga */
        reg_write(REG_PITCHLOCK, w * 4u);
    else if ((g_caps & CAP_EXTENDED_FIFO) && g_fifo.mem && (g_fifo.mem[FIFO_REG_CAPABILITIES] & FIFO_CAP_PITCHLOCK))
        g_fifo.mem[FIFO_REG_PITCHLOCK] = w * 4u;
    reg_write(REG_WIDTH, w); reg_write(REG_HEIGHT, h); reg_write(REG_BPP, 32);
    reg_write(REG_ENABLE, 1);
}

/* Switch the SVGA scanout to w x h x 32. Refuses (mode unchanged) if the mode
 * exceeds the device maximum or VRAM, or if the device does not take it. This
 * is the only way the mode may change while the GPU is up: the Bochs VBE ports
 * are ignored by an enabled SVGA device, so vesa_set_mode routes through here. */
bool gpu_set_mode(u32 w, u32 h) {
    if (!g_up) return false;
    if (w == 0 || h == 0 || w > g_max_w || h > g_max_h) return false;
    if ((u64)w * h * 4u > g_vram) return false;          /* FIFO is in BAR2, not VRAM */
    u32 ow = g_w, oh = g_h;
    set_regs(w, h);
    /* VirtualBox recomputes the pitch on its FIFO thread: ring the doorbell and
     * give it a bounded moment before judging. */
    reg_write(REG_SYNC, 1);
    for (u32 spin = 0; spin < 20000u && reg_read(REG_BYTES_PER_LINE) < w * 4u; spin++) { }
    if (reg_read(REG_WIDTH) != w || reg_read(REG_HEIGHT) != h || reg_read(REG_BYTES_PER_LINE) < w * 4u) {
        char b[12];
        serial_write("[gpu] mode refused: want "); kutoa(w, b, 10); serial_write(b);
        serial_write("x"); kutoa(h, b, 10); serial_write(b);
        serial_write(" got "); kutoa(reg_read(REG_WIDTH), b, 10); serial_write(b);
        serial_write("x"); kutoa(reg_read(REG_HEIGHT), b, 10); serial_write(b);
        serial_write(" pitch="); kutoa(reg_read(REG_BYTES_PER_LINE), b, 10); serial_write(b);
        serial_write(" fifocaps=0x"); kutoa(g_fifo.mem ? g_fifo.mem[FIFO_REG_CAPABILITIES] : 0, b, 16); serial_write(b);
        serial_write("\n");
        if (ow && oh) set_regs(ow, oh);                  /* put the old mode back */
        return false;
    }
    g_w = w; g_h = h;
    return true;
}

/* After any queued command: a FIFO that gave up (host wedged, garbage STOP)
 * gets one doorbell; several in a row trip the fallback. */
static u32 g_fifo_fails;
static void note_fifo_result(void) {
    if (!g_fifo.failed) { g_fifo_fails = 0; return; }
    g_fifo.failed = false;
    reg_write(REG_SYNC, 1);
    if (++g_fifo_fails >= 8) gpu_disable("fifo wedged");
}

bool gpu_init(u32 fb_addr, u32 w, u32 h, u32 pitch) {
    pci_device_t *d = pci_find_device(VMSVGA_VENDOR, VMSVGA_DEVICE);
    if (!d) return fallback("no device");
    if (!(d->bar[0] & 1u)) return fallback("BAR0 is not I/O");
    g_io = (u16)(d->bar[0] & ~3u);
    u32 fifo_phys = d->bar[2] & ~0xFu;
    if (!g_io || !fifo_phys) return fallback("missing BAR");

    u32 cmd = pci_read32(d->bus, d->device, d->function, 0x04) & 0xFFFFu;   /* keep status bits clear */
    pci_write32(d->bus, d->device, d->function, 0x04, cmd | 0x7u);          /* I/O, memory, bus master */

    reg_write(REG_ID, SVGA_ID_2);
    if (reg_read(REG_ID) != SVGA_ID_2) return fallback("SVGA_ID_2 not accepted");

    g_caps  = reg_read(REG_CAPABILITIES);
    g_vram  = reg_read(REG_VRAM_SIZE);
    g_max_w = reg_read(REG_MAX_WIDTH);
    g_max_h = reg_read(REG_MAX_HEIGHT);
    u32 fifo_size = reg_read(REG_MEM_SIZE);
    u32 min_bytes = (g_caps & CAP_EXTENDED_FIFO) ? reg_read(REG_MEM_REGS) * 4u : SVGA_FIFO_HDR_BYTES;
    /* QEMU needs >= 10 KiB of ring beyond the register area or it ignores the FIFO. */
    if (min_bytes > fifo_size || fifo_size - min_bytes < 0x2800u) return fallback("FIFO too small");
    u32 probe[4];                                         /* validate geometry without touching the device */
    if (!svga_fifo_init(&g_fifo, probe, fifo_size, min_bytes)) return fallback("bad FIFO geometry");
    if (reg_read(REG_FB_START) != fb_addr) return fallback("framebuffer address differs from GRUB's");
    if (pitch != w * 4u) return fallback("framebuffer pitch differs from SVGA's");
    if ((u64)w * h * 4u > g_vram || w > g_max_w || h > g_max_h) return fallback("mode does not fit");

    paging_map_mmio(fifo_phys, fifo_size);
    g_up = true;                                          /* gpu_set_mode requires it */
    g_w = w; g_h = h;
    reg_write(REG_WIDTH, w); reg_write(REG_HEIGHT, h); reg_write(REG_BPP, 32);
    reg_write(REG_ENABLE, 1);
    /* VirtualBox only reflects the mode in WIDTH/HEIGHT once the device is enabled. */
    if (reg_read(REG_WIDTH) != w || reg_read(REG_HEIGHT) != h) {
        gpu_disable("mode not accepted after enable");
        return false;
    }
    reg_write(REG_CONFIG_DONE, 0);
    if (!svga_fifo_init(&g_fifo, (volatile u32 *)(uintptr_t)fifo_phys, fifo_size, min_bytes)) {
        gpu_disable("bad FIFO geometry");
        return false;
    }
    reg_write(REG_CONFIG_DONE, 1);

    char b[12];
    serial_write("[gpu] vmsvga ok caps=0x"); kutoa(g_caps, b, 16); serial_write(b);
    pci_claim(d, "VMware SVGA");
    serial_write(" vram="); kutoa(g_vram >> 10, b, 10); serial_write(b);
    serial_write("K fifo="); kutoa(fifo_size >> 10, b, 10); serial_write(b);
    serial_write("K min="); kutoa(min_bytes, b, 10); serial_write(b); serial_write("\n");
    return true;
}

void gpu_update_rect(i32 x, i32 y, i32 w, i32 h) {
    if (!g_up) return;
    svga_cmd_update(&g_fifo, x, y, w, h, g_w, g_h);
    note_fifo_result();
}

/* Doorbell: tell the host the FIFO has new commands. Once per frame. */
void gpu_flush(void) { if (g_up) reg_write(REG_SYNC, 1); }

void gpu_sync(void) {
    if (!g_up) return;
    reg_write(REG_SYNC, 1);
    for (u32 spin = 0; spin < 1000000u && reg_read(REG_BUSY); spin++) { }
}

/* GPU-side copy inside VRAM. The caller must keep the CPU backbuffer consistent
 * (copy the same region there); nothing in gui/ calls this yet. Needs RECT_COPY. */
bool gpu_copy_rect(i32 sx, i32 sy, i32 dx, i32 dy, i32 w, i32 h) {
    if (!g_up) return false;
    bool ok = svga_cmd_rect_copy(&g_fifo, g_caps, sx, sy, dx, dy, w, h, g_w, g_h);
    note_fifo_result();
    return ok;
}

/* ---- Guest memory region (GMR) present path ----
 * The CPU backbuffer is registered as GMR 0 so the host can read it directly
 * (BLIT_GMRFB_TO_SCREEN) instead of the guest copying it into VRAM. The kernel
 * is identity-mapped, so a heap pointer is also its physical address. */
#define REG_GMR_MAX_IDS     43
#define REG_GMRS_MAX_PAGES  46
#define GMR_ID              0u
static bool g_gmr;
#ifndef GMR_SCREEN_ID
#define GMR_SCREEN_ID 0u
#endif
static u32  g_blit_screen = GMR_SCREEN_ID;

bool gpu_gmr_active(void) { return g_up && g_gmr; }

void gpu_gmr_unbind(void) {
    if (g_up && g_gmr) {
        svga_cmd_define_gmr2(&g_fifo, GMR_ID, 0);            /* zero pages frees it */
        note_fifo_result();
        reg_write(REG_SYNC, 1);
    }
    g_gmr = false;
}

bool gpu_gmr_bind(void *buf, size_t bytes, u32 pitch) {
    if (!g_up || !buf || !bytes) return false;
    if (g_gmr) gpu_gmr_unbind();
    if (!(g_caps & SVGA_CAP_GMR2) || reg_read(REG_GMR_MAX_IDS) < 1) return false;
    u64 phys = (u64)(uintptr_t)buf;
    u64 first = phys >> 12, last = (phys + bytes - 1) >> 12;
    u32 pages = (u32)(last - first + 1);
    if (last > 0xFFFFFFFFull || pages > reg_read(REG_GMRS_MAX_PAGES)) return false;

    if (!svga_cmd_define_gmr2(&g_fifo, GMR_ID, pages)) return false;
    bool ok = svga_cmd_remap_gmr2_contig(&g_fifo, GMR_ID, (u32)first, pages);
    reg_write(REG_SYNC, 1);                                  /* let the host take the page list */
    ok = ok && svga_cmd_define_gmrfb(&g_fifo, GMR_ID, (u32)(phys & 0xFFFu), pitch);
    note_fifo_result();
    reg_write(REG_SYNC, 1);
    if (!ok || !g_up) { g_gmr = true; gpu_gmr_unbind(); return false; }
    g_gmr = true;
    return true;
}

/* Queue one blit; false only if the FIFO gave up (caller should CPU-copy this frame). */
bool gpu_blit_rect(i32 x, i32 y, i32 w, i32 h) {
    if (!g_up || !g_gmr) return false;
    bool ok = svga_cmd_blit_gmrfb(&g_fifo, x, y, w, h, g_blit_screen, g_w, g_h);
    bool dead = g_fifo.failed;
    note_fifo_result();
    return ok || !dead;
}
