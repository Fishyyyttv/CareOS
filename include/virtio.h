/* CareOS - include/virtio.h : VirtIO PCI transport (legacy + modern, polled) */
#ifndef CAREOS_VIRTIO_H
#define CAREOS_VIRTIO_H
#include "blk.h"

#define VIRTIO_VENDOR          0x1AF4
#define VIRTIO_ID_NET          1
#define VIRTIO_ID_BLOCK        2

#define VIRTIO_STATUS_ACK       1
#define VIRTIO_STATUS_DRIVER    2
#define VIRTIO_STATUS_DRIVER_OK 4
#define VIRTIO_STATUS_FEATURES_OK 8
#define VIRTIO_STATUS_FAILED    0x80

#define VIRTQ_DESC_F_NEXT   1
#define VIRTQ_DESC_F_WRITE  2

#define VQ_MAX 256
#define VQ_BYTES 16384          /* static ring memory per queue (256 entries) */

typedef struct { u64 addr; u32 len; u16 flags; u16 next; } __attribute__((packed)) vq_desc_t;

typedef struct {
    u16 size;
    u16 index;                   /* queue number */
    u16 last_used;
    u16 avail_idx;
    vq_desc_t *desc;
    volatile u16 *avail_flags, *avail_idx_p, *avail_ring;
    volatile u16 *used_flags, *used_idx_p;
    volatile u32 *used_ring;     /* pairs of {id,len} */
    u16 notify_off;
} vq_t;

typedef struct {
    pci_device_t *pci;
    int  modern;
    u16  io;                     /* legacy I/O base */
    volatile u8 *common, *notify, *isr, *devcfg;
    u32  notify_mult;
    u64  features;
} virtio_dev_t;

/* Locate + reset + negotiate. want_features are the (low 32) features the
 * driver supports; VERSION_1 is added automatically for modern devices. */
int  virtio_dev_init(pci_device_t *p, virtio_dev_t *vd, u32 want_features);
int  virtio_vq_setup(virtio_dev_t *vd, u16 qidx, vq_t *q, void *mem /*VQ_BYTES, 4K aligned*/);
void virtio_driver_ok(virtio_dev_t *vd);
void virtio_reset(virtio_dev_t *vd);
void virtio_notify(virtio_dev_t *vd, vq_t *q);
u8   virtio_cfg_read8 (virtio_dev_t *vd, u32 off);
u32  virtio_cfg_read32(virtio_dev_t *vd, u32 off);
u16  virtio_isr_ack(virtio_dev_t *vd);
/* submit a chain whose head desc index is `head` */
void virtq_submit(vq_t *q, u16 head);
/* returns 1 and fills id/len if a used element is available */
int  virtq_poll(vq_t *q, u16 *id, u32 *len);
/* find a virtio PCI device with the given virtio device type (legacy or modern ids) */
pci_device_t *virtio_find(u32 type, int nth);

#endif
