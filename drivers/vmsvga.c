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

bool gpu_active(void)      { return g_up; }
u32  gpu_caps(void)        { return g_caps; }
u32  gpu_vram_bytes(void)  { return g_vram; }

bool gpu_set_mode(u32 w, u32 h) {
    if (!g_up) return false;
    if (w == 0 || h == 0 || w > g_max_w || h > g_max_h) return false;
    if ((u64)w * h * 4u > g_vram) return false;          /* FIFO is in BAR2, not VRAM */
    reg_write(REG_WIDTH, w); reg_write(REG_HEIGHT, h); reg_write(REG_BPP, 32);
    g_w = w; g_h = h;
    return true;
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
    if (fifo_size < 0x2800u) return fallback("FIFO too small");
    if (reg_read(REG_FB_START) != fb_addr) return fallback("framebuffer address differs from GRUB's");
    if (pitch != w * 4u) return fallback("framebuffer pitch differs from SVGA's");
    if ((u64)w * h * 4u > g_vram || w > g_max_w || h > g_max_h) return fallback("mode does not fit");

    paging_map_mmio(fifo_phys, fifo_size);
    g_up = true;                                          /* gpu_set_mode requires it */
    gpu_set_mode(w, h);
    reg_write(REG_ENABLE, 1);
    reg_write(REG_CONFIG_DONE, 0);
    u32 min_bytes = (g_caps & CAP_EXTENDED_FIFO) ? reg_read(REG_MEM_REGS) * 4u : SVGA_FIFO_HDR_BYTES;
    svga_fifo_init(&g_fifo, (volatile u32 *)(uintptr_t)fifo_phys, fifo_size, min_bytes);
    reg_write(REG_CONFIG_DONE, 1);

    char b[12];
    serial_write("[gpu] vmsvga ok caps=0x"); kutoa(g_caps, b, 16); serial_write(b);
    serial_write(" vram="); kutoa(g_vram >> 10, b, 10); serial_write(b);
    serial_write("K fifo="); kutoa(fifo_size >> 10, b, 10); serial_write(b);
    serial_write("K min="); kutoa(min_bytes, b, 10); serial_write(b); serial_write("\n");
    return true;
}

void gpu_update_rect(i32 x, i32 y, i32 w, i32 h) {
    if (g_up) svga_cmd_update(&g_fifo, x, y, w, h, g_w, g_h);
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
    return g_up && svga_cmd_rect_copy(&g_fifo, g_caps, sx, sy, dx, dy, w, h, g_w, g_h);
}
