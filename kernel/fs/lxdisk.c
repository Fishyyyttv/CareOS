/* CareOS kernel/fs/lxdisk.c -- the CareOS-Linux disk (careos-linux.img).
 *
 * Found at boot by its ext2 label on any registered block device, opened
 * read-only through ext2v. Small reads (inodes, directory records, indirect
 * block pointers) go through a direct-mapped cache of whole disk blocks, so a
 * directory scan costs one device read per block, not per record. Page-sized,
 * sector-aligned reads (page-cache fills) go straight to the device. The
 * volume is never written in phase 3, so cached blocks never go stale. */
#include "pcache.h"
#include "blk.h"

#define BC_SLOTS 512u                       /* 2 MiB of 4 KiB blocks */

static blk_dev_t *s_dev;
static ext2v_t *s_vol;
static u32 s_bs;
typedef struct { u64 blk; u8 *data; } bc_slot_t;      /* data == 0: empty */
static bc_slot_t s_bc[BC_SLOTS];

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static int dev_read(u64 off, u32 len, void *buf) {          /* sector-aligned */
    return blk_read(s_dev, off / 512, len / 512, buf) ? -EXT2V_EIO : 0;
}

/* Copy [in_off, in_off+n) of disk block blk into dst, through the cache. */
static int cached(u64 blk, u32 in_off, u32 n, u8 *dst) {
    bc_slot_t *s = &s_bc[(blk * 0x9E3779B1u) % BC_SLOTS];
    u64 f = irq_save();
    if (s->data && s->blk == blk) { kmemcpy(dst, s->data + in_off, n); irq_restore(f); return 0; }
    irq_restore(f);
    u8 *b = (u8 *)kmalloc(s_bs);
    if (!b) return -EXT2V_ENOMEM;
    if (dev_read(blk * s_bs, s_bs, b)) { kfree(b); return -EXT2V_EIO; }
    kmemcpy(dst, b + in_off, n);
    f = irq_save();
    u8 *old = s->data;
    s->data = b; s->blk = blk;
    irq_restore(f);
    if (old) kfree(old);
    return 0;
}

static int vol_read(void *ctx, u64 off, u32 len, void *buf) {
    (void)ctx;
    u8 *dst = (u8 *)buf;
    if (!(off % 512) && !(len % 512) && len >= s_bs) return dev_read(off, len, buf);   /* bulk data */
    while (len) {
        u64 blk = off / s_bs; u32 in = (u32)(off % s_bs);
        u32 n = s_bs - in < len ? s_bs - in : len;
        int rc = cached(blk, in, n, dst);
        if (rc) return rc;
        off += n; dst += n; len -= n;
    }
    return 0;
}

/* Before the volume is open (s_bs unknown) reads are whole sectors. */
static int probe_read(void *ctx, u64 off, u32 len, void *buf) {
    blk_dev_t *d = (blk_dev_t *)ctx;
    u64 first = off / 512, last = (off + len + 511) / 512;
    u8 *tmp = (u8 *)kmalloc((u32)(last - first) * 512);
    if (!tmp) return -EXT2V_ENOMEM;
    int rc = blk_read(d, first, (u32)(last - first), tmp) ? -EXT2V_EIO : 0;
    if (!rc) kmemcpy(buf, tmp + (off - first * 512), len);
    kfree(tmp);
    return rc;
}

void lxdisk_init(void) {
    for (u32 i = 0; i < blk_count(); i++) {
        if (!blk_is_linux_disk(i)) continue;
        blk_dev_t *d = blk_get(i);
        ext2v_t *v; char label[17];
        int rc = ext2v_open(probe_read, d, &v, label);
        if (rc) { serial_write("[lxdisk] "); serial_write(d->name); serial_write(": cannot open the CareOS-Linux volume\n"); continue; }
        ext2v_close(v);                                  /* reopen with the cached reader */
        s_dev = d;
        s_bs = 4096;                                     /* any value >= 1024 works for the superblock read */
        if (ext2v_open(vol_read, 0, &v, label)) { s_dev = 0; continue; }
        s_bs = ext2v_block_size(v);
        for (u32 k = 0; k < BC_SLOTS; k++) if (s_bc[k].data) { kfree(s_bc[k].data); s_bc[k].data = 0; }
        s_vol = v;
        char t[96];
        ksprintf(t, "[lxdisk] %s on %s, %u-byte blocks\n", label, d->name, s_bs);
        serial_write(t);
        return;
    }
    serial_write("[lxdisk] no CareOS-Linux disk: Linux programs use /careos only\n");
}

ext2v_t *lxdisk_volume(void) { return s_vol; }
const char *lxdisk_device(void) { return s_dev ? s_dev->name : ""; }
