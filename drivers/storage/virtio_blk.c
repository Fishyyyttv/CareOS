/* =============================================================================
 * CareOS - drivers/storage/virtio_blk.c
 * VirtIO block device (legacy or modern PCI transport), polled, one request in
 * flight, 64 KiB bounce buffer. QEMU: -drive if=none,id=d,file=X
 *                                      -device virtio-blk-pci,drive=d
 * ============================================================================= */
#include "virtio.h"

#define VIRTIO_BLK_T_IN    0
#define VIRTIO_BLK_T_OUT   1
#define VIRTIO_BLK_T_FLUSH 4
#define VIRTIO_BLK_F_FLUSH (1u << 9)
#define SPIN 60000000u
#define VBLK_MAX 2

typedef struct { u32 type; u32 reserved; u64 sector; } __attribute__((packed)) vblk_hdr_t;

typedef struct {
    virtio_dev_t vd;
    vq_t q;
    int flush_ok;
    vblk_hdr_t hdr;
    volatile u8 status;
} vblk_t;

static vblk_t devs[VBLK_MAX];
static u32 ndevs;
static u8 vq_mem[VBLK_MAX][VQ_BYTES] __attribute__((aligned(4096)));
static u8 bounce[BLK_MAX_XFER * 512]  __attribute__((aligned(4096)));

static int vblk_do(vblk_t *v, u32 type, u64 lba, u32 nsect, int has_data) {
    vq_t *q = &v->q;
    v->hdr.type = type; v->hdr.reserved = 0; v->hdr.sector = lba;
    v->status = 0xFF;
    q->desc[0].addr = (u64)(uintptr_t)&v->hdr; q->desc[0].len = sizeof v->hdr;
    q->desc[0].flags = VIRTQ_DESC_F_NEXT; q->desc[0].next = has_data ? 1 : 2;
    if (has_data) {
        q->desc[1].addr = (u64)(uintptr_t)bounce; q->desc[1].len = nsect * 512;
        q->desc[1].flags = (u16)(VIRTQ_DESC_F_NEXT | (type == VIRTIO_BLK_T_IN ? VIRTQ_DESC_F_WRITE : 0));
        q->desc[1].next = 2;
    }
    q->desc[2].addr = (u64)(uintptr_t)&v->status; q->desc[2].len = 1;
    q->desc[2].flags = VIRTQ_DESC_F_WRITE; q->desc[2].next = 0;
    virtq_submit(q, 0);
    virtio_notify(&v->vd, q);
    u16 id; u32 len;
    for (u32 i = 0; i < SPIN; i++) {
        if (virtq_poll(q, &id, &len)) return v->status == 0 ? 0 : -(int)v->status - 1;
        __asm__ volatile("pause");
    }
    return -100;
}

static int vblk_read(void *ctx, u64 lba, u32 n, void *buf) {
    vblk_t *v = ctx;
    int r = vblk_do(v, VIRTIO_BLK_T_IN, lba, n, 1);
    if (r) return r;
    kmemcpy(buf, bounce, (size_t)n * 512);
    return 0;
}
static int vblk_write(void *ctx, u64 lba, u32 n, const void *buf) {
    kmemcpy(bounce, buf, (size_t)n * 512);
    return vblk_do(ctx, VIRTIO_BLK_T_OUT, lba, n, 1);
}
static int vblk_flush(void *ctx) {
    vblk_t *v = ctx;
    return v->flush_ok ? vblk_do(v, VIRTIO_BLK_T_FLUSH, 0, 0, 0) : 0;
}

void virtio_blk_init(void) {
    for (int n = 0; ndevs < VBLK_MAX; n++) {
        pci_device_t *p = virtio_find(VIRTIO_ID_BLOCK, n);
        if (!p) break;
        vblk_t *v = &devs[ndevs];
        if (virtio_dev_init(p, &v->vd, VIRTIO_BLK_F_FLUSH)) continue;
        if (virtio_vq_setup(&v->vd, 0, &v->q, vq_mem[ndevs])) { blk_log("[vblk] queue setup failed\n"); continue; }
        virtio_driver_ok(&v->vd);
        v->flush_ok = (v->vd.features & VIRTIO_BLK_F_FLUSH) != 0;
        u64 cap = (u64)virtio_cfg_read32(&v->vd, 0) | ((u64)virtio_cfg_read32(&v->vd, 4) << 32);
        blk_dev_t d; kmemset(&d, 0, sizeof d);
        kstrcpy(d.name, "vblk"); d.name[4] = (char)('0' + ndevs); d.name[5] = 0;
        kstrcpy(d.model, v->vd.modern ? "VirtIO block (modern)" : "VirtIO block (legacy)");
        d.sectors = cap; d.ctx = v;
        d.read = vblk_read; d.write = vblk_write; d.flush = vblk_flush;
        ndevs++;
        blk_register(&d);
        serial_write("[vblk] ");
        serial_write(d.model);
        blk_log_u64(" sectors=", cap);
        pci_claim(p, "virtio disk");
    }
}
