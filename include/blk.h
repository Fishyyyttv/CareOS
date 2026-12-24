/* CareOS - include/blk.h
 * Block-device registry. Storage drivers (AHCI, virtio-blk, NVMe) register a
 * blk_dev_t; the legacy ata_* API in drivers/storage/ata.c forwards to the
 * primary device when no IDE/PIO drive is present, so ext2/homefs/settings/
 * userdb work unchanged on any backend. */
#ifndef CAREOS_BLK_H
#define CAREOS_BLK_H
#include "kernel.h"

#define BLK_MAX_DEVS    8
#define BLK_MAX_XFER    512      /* sectors per driver call (256 KiB bounce) */

typedef struct blk_dev {
    char  name[12];              /* "ahci0", "vblk0", "nvme0" */
    char  model[41];
    u64   sectors;               /* 512-byte sectors */
    void *ctx;
    int (*read) (void *ctx, u64 lba, u32 count, void *buf);        /* count <= BLK_MAX_XFER */
    int (*write)(void *ctx, u64 lba, u32 count, const void *buf);
    int (*flush)(void *ctx);
} blk_dev_t;

int         blk_register(const blk_dev_t *d);   /* returns index or -1 */
u32         blk_count(void);
blk_dev_t  *blk_get(u32 idx);
bool        blk_foreign(const u8 *first_two_sectors);   /* somebody else's disk: never written to */
blk_dev_t  *blk_primary(void);                  /* device used by ata_* when no PIO disk */
typedef struct { u32 reads, writes, flushes; u64 rsec, wsec; } blk_stats_t;     /* commands given to disks, and how much they moved */
extern blk_stats_t blk_stats;
int         blk_read (blk_dev_t *d, u64 lba, u32 count, void *buf);
int         blk_write(blk_dev_t *d, u64 lba, u32 count, const void *buf);
int         blk_flush(blk_dev_t *d);
void        blk_hold(void);
void        blk_release(void);
void        blk_init_all(void);                 /* probes AHCI, virtio-blk, NVMe */
void        blk_selftest(void);                 /* CAREOS_BLK_SELFTEST */

/* DMA helpers: kernel is identity-mapped below 4 GiB, BSS is DMA-able. */
void  blk_log(const char *s);
void  blk_log_u64(const char *pre, u64 v);

/* PCI / MMIO helpers shared by the drivers (blk.c) */
u64   pci_bar_mmio(pci_device_t *d, int bar, u32 *size_out);  /* maps + enables */
void  pci_enable_busmaster(pci_device_t *d);

/* driver probes */
void  ahci_init(void);
void  virtio_blk_init(void);
void  nvme_init(void);
#endif
