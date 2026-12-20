/* =============================================================================
 * CareOS - drivers/virtio_pci.c
 * VirtIO over PCI: legacy (I/O BAR0) and modern (vendor capabilities) transports,
 * split virtqueues, polled completion. Shared by virtio-blk and virtio-net.
 * ============================================================================= */
#include "virtio.h"

#define SPIN 30000000u
#define VIRTIO_F_VERSION_1_HI  1u     /* bit 32 == bit 0 of the high word */

/* legacy register offsets (I/O BAR0) */
#define L_HOST_FEAT  0x00
#define L_GUEST_FEAT 0x04
#define L_QPFN       0x08
#define L_QSIZE      0x0C
#define L_QSEL       0x0E
#define L_QNOTIFY    0x10
#define L_STATUS     0x12
#define L_ISR        0x13
#define L_CFG        0x14

pci_device_t *virtio_find(u32 type, int nth) {
    for (u32 i = 0; i < pci_device_count(); i++) {
        pci_device_t *d = pci_device_get(i);
        if (d->vendor_id != VIRTIO_VENDOR) continue;
        u32 t = 0;
        if (d->device_id >= 0x1040 && d->device_id <= 0x107F) t = d->device_id - 0x1040;      /* modern */
        else if (d->device_id >= 0x1000 && d->device_id <= 0x103F) {                          /* transitional */
            u16 sub = pci_read16(d->bus, d->device, d->function, 0x2E);
            t = sub;
        }
        if (t == type && nth-- == 0) return d;
    }
    return NULL;
}

static void st_set(virtio_dev_t *vd, u8 s) {
    if (vd->modern) vd->common[20] = s; else outb((u16)(vd->io + L_STATUS), s);
}
static u8 st_get(virtio_dev_t *vd) {
    return vd->modern ? vd->common[20] : inb((u16)(vd->io + L_STATUS));
}

int virtio_dev_init(pci_device_t *p, virtio_dev_t *vd, u32 want) {
    kmemset(vd, 0, sizeof *vd);
    vd->pci = p;
    u8 b = p->bus, dv = p->device, f = p->function;

    /* walk vendor capabilities for the modern interface */
    u8 cap = pci_read8(b, dv, f, 0x34);
    int have_common = 0, have_notify = 0, have_dev = 0, have_isr = 0;
    u32 guard = 0;
    while (cap && guard++ < 32) {
        u8 id = pci_read8(b, dv, f, cap);
        u8 next = pci_read8(b, dv, f, (u8)(cap + 1));
        if (id == 0x09) {
            u8 type = pci_read8(b, dv, f, (u8)(cap + 3));
            u8 bar  = pci_read8(b, dv, f, (u8)(cap + 4));
            u32 off = pci_read32(b, dv, f, (u8)(cap + 8));
            if (bar < 6 && type >= 1 && type <= 4) {
                u32 sz = 0;
                u64 base = pci_bar_mmio(p, bar, &sz);
                if (base) {
                    volatile u8 *a = (volatile u8 *)(uintptr_t)(base + off);
                    if (type == 1) { vd->common = a; have_common = 1; }
                    else if (type == 2) { vd->notify = a; vd->notify_mult = pci_read32(b, dv, f, (u8)(cap + 16)); have_notify = 1; }
                    else if (type == 3) { vd->isr = a; have_isr = 1; }
                    else if (type == 4) { vd->devcfg = a; have_dev = 1; }
                }
            }
        }
        cap = next;
    }
    pci_enable_busmaster(p);
    (void)have_isr;

    if (have_common && have_notify && have_dev) {
        vd->modern = 1;
    } else if (p->device_id < 0x1040 && (pci_read32(b, dv, f, 0x10) & 1)) {
        vd->io = (u16)(pci_read32(b, dv, f, 0x10) & ~3u);
    } else {
        blk_log("[virtio] no usable transport\n");
        return -1;
    }

    st_set(vd, 0);                                   /* reset */
    for (u32 i = 0; i < SPIN && st_get(vd) != 0; i++) __asm__ volatile("pause");
    st_set(vd, VIRTIO_STATUS_ACK);
    st_set(vd, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);

    if (vd->modern) {
        volatile u32 *c = (volatile u32 *)vd->common;
        c[0] = 0; u32 lo = c[1];
        c[0] = 1; u32 hi = c[1];
        vd->features = ((u64)hi << 32) | lo;
        if (!(hi & VIRTIO_F_VERSION_1_HI)) { blk_log("[virtio] device lacks VERSION_1\n"); return -2; }
        c[2] = 0; c[3] = lo & want;
        c[2] = 1; c[3] = VIRTIO_F_VERSION_1_HI;
        st_set(vd, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
        if (!(st_get(vd) & VIRTIO_STATUS_FEATURES_OK)) { blk_log("[virtio] FEATURES_OK rejected\n"); return -3; }
    } else {
        u32 hf = inl((u16)(vd->io + L_HOST_FEAT));
        vd->features = hf;
        outl((u16)(vd->io + L_GUEST_FEAT), hf & want);
    }
    return 0;
}

int virtio_vq_setup(virtio_dev_t *vd, u16 qidx, vq_t *q, void *mem) {
    kmemset(q, 0, sizeof *q);
    q->index = qidx;
    u16 size;
    if (vd->modern) {
        volatile u8 *c = vd->common;
        *(volatile u16 *)(c + 22) = qidx;
        size = *(volatile u16 *)(c + 24);
        if (size == 0) return -1;
        if (size > VQ_MAX) { size = VQ_MAX; *(volatile u16 *)(c + 24) = size; }
        q->notify_off = *(volatile u16 *)(c + 30);
    } else {
        outw((u16)(vd->io + L_QSEL), qidx);
        size = inw((u16)(vd->io + L_QSIZE));
        if (size == 0 || size > VQ_MAX) return -1;
    }
    q->size = size;
    kmemset(mem, 0, VQ_BYTES);
    u8 *m = (u8 *)mem;
    u32 desc_bytes  = 16u * size;
    u32 avail_off   = desc_bytes;
    u32 avail_bytes = 6u + 2u * size;
    u32 used_off    = (avail_off + avail_bytes + 4095u) & ~4095u;
    q->desc        = (vq_desc_t *)m;
    q->avail_flags = (volatile u16 *)(m + avail_off);
    q->avail_idx_p = (volatile u16 *)(m + avail_off + 2);
    q->avail_ring  = (volatile u16 *)(m + avail_off + 4);
    q->used_flags  = (volatile u16 *)(m + used_off);
    q->used_idx_p  = (volatile u16 *)(m + used_off + 2);
    q->used_ring   = (volatile u32 *)(m + used_off + 4);
    if (vd->modern) {
        volatile u8 *c = vd->common;
        *(volatile u64 *)(c + 32) = (u64)(uintptr_t)q->desc;
        *(volatile u64 *)(c + 40) = (u64)(uintptr_t)q->avail_flags;
        *(volatile u64 *)(c + 48) = (u64)(uintptr_t)q->used_flags;
        *(volatile u16 *)(c + 28) = 1;                       /* queue_enable */
    } else {
        outl((u16)(vd->io + L_QPFN), (u32)((uintptr_t)mem >> 12));
    }
    return 0;
}

/* Back to the state before init; the device drops its queues and what it showed. */
void virtio_reset(virtio_dev_t *vd) {
    st_set(vd, 0);
    for (u32 i = 0; i < SPIN && st_get(vd) != 0; i++) __asm__ volatile("pause");
}

void virtio_driver_ok(virtio_dev_t *vd) {
    st_set(vd, st_get(vd) | VIRTIO_STATUS_DRIVER_OK);
}

void virtio_notify(virtio_dev_t *vd, vq_t *q) {
    __asm__ volatile("mfence" ::: "memory");
    if (vd->modern)
        *(volatile u16 *)(vd->notify + (u64)q->notify_off * vd->notify_mult) = q->index;
    else
        outw((u16)(vd->io + L_QNOTIFY), q->index);
}

u8 virtio_cfg_read8(virtio_dev_t *vd, u32 off) {
    return vd->modern ? vd->devcfg[off] : inb((u16)(vd->io + L_CFG + off));
}
u32 virtio_cfg_read32(virtio_dev_t *vd, u32 off) {
    return vd->modern ? *(volatile u32 *)(vd->devcfg + off) : inl((u16)(vd->io + L_CFG + off));
}
u16 virtio_isr_ack(virtio_dev_t *vd) {
    return vd->modern ? vd->isr[0] : inb((u16)(vd->io + L_ISR));
}

void virtq_submit(vq_t *q, u16 head) {
    q->avail_ring[q->avail_idx % q->size] = head;
    __asm__ volatile("mfence" ::: "memory");
    q->avail_idx++;
    *q->avail_idx_p = q->avail_idx;
}

int virtq_poll(vq_t *q, u16 *id, u32 *len) {
    __asm__ volatile("" ::: "memory");
    if (q->last_used == *q->used_idx_p) return 0;
    u32 slot = q->last_used % q->size;
    *id  = (u16)q->used_ring[slot * 2];
    *len = q->used_ring[slot * 2 + 1];
    q->last_used++;
    return 1;
}
