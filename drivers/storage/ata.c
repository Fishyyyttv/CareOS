/* =============================================================================
 * CareOS - drivers/storage/ata.c
 * ATA/IDE PIO driver — primary channel, master drive.
 *
 * Supports:
 *   • ATA identify (detect drive presence + size)
 *   • 28-bit LBA read  (ata_read_sectors)
 *   • 28-bit LBA write (ata_write_sectors)
 *   • Simple sector cache (8 entries, LRU)
 *   • FAT32/EXT2 sector helpers used by the filesystem layer
 * ============================================================================= */

#include "kernel.h"
#include "blk.h"

/* ── ATA port addresses ─────────────────────────────────────────────────────── */
#define ATA_PRIMARY_BASE    0x1F0
#define ATA_PRIMARY_CTRL    0x3F6
#define ATA_SECONDARY_BASE  0x170

/* Register offsets from base */
#define ATA_REG_DATA        0x00
#define ATA_REG_ERROR       0x01
#define ATA_REG_FEATURES    0x01
#define ATA_REG_SECCOUNT    0x02
#define ATA_REG_LBA_LO      0x03
#define ATA_REG_LBA_MID     0x04
#define ATA_REG_LBA_HI      0x05
#define ATA_REG_DRIVE_SEL   0x06
#define ATA_REG_STATUS      0x07
#define ATA_REG_CMD         0x07

/* Status bits */
#define ATA_SR_BSY   0x80
#define ATA_SR_DRDY  0x40
#define ATA_SR_DF    0x20
#define ATA_SR_DSC   0x10
#define ATA_SR_DRQ   0x08
#define ATA_SR_CORR  0x04
#define ATA_SR_IDX   0x02
#define ATA_SR_ERR   0x01

/* Commands */
#define ATA_CMD_READ_PIO   0x20
#define ATA_CMD_WRITE_PIO  0x30
#define ATA_CMD_IDENTIFY   0xEC
#define ATA_CMD_FLUSH      0xE7

/* ── Drive state ────────────────────────────────────────────────────────────── */
static bool ata_present   = false;
static bool ata_lba48     = false;
static u32  ata_sectors   = 0;      /* total 512-byte sectors */
static char ata_model[41] = {0};

/* ── Helpers ────────────────────────────────────────────────────────────────── */
static void ata_400ns_delay(void) {
    /* Read alt-status 4 times = ~400 ns */
    for (int i = 0; i < 4; i++) inb(ATA_PRIMARY_CTRL);
}

static int ata_poll(bool check_drq) {
    ata_400ns_delay();
    u32 timeout = 100000;
    while (timeout--) {
        u8 st = inb(ATA_PRIMARY_BASE + ATA_REG_STATUS);
        if (st & ATA_SR_ERR)  return -1;
        if (st & ATA_SR_DF)   return -2;
        if (st & ATA_SR_BSY)  continue;
        if (check_drq && !(st & ATA_SR_DRQ)) continue;
        return 0;
    }
    return -3;  /* timeout */
}

/* Swap bytes in IDENTIFY string (ATA sends big-endian word pairs) */
static void ata_fix_string(u16 *words, u32 offset, u32 len, char *out) {
    for (u32 i = 0; i < len/2; i++) {
        u16 w = words[offset + i];
        out[i*2]   = (char)(w >> 8);
        out[i*2+1] = (char)(w & 0xFF);
    }
    out[len] = '\0';
    /* rtrim */
    for (i32 i = (i32)len - 1; i >= 0 && out[i] == ' '; i--) out[i] = '\0';
}

/* ── IDENTIFY ───────────────────────────────────────────────────────────────── */
static int ata_identify(void) {
    /* Select master on primary channel */
    outb(ATA_PRIMARY_BASE + ATA_REG_DRIVE_SEL, 0xA0);
    ata_400ns_delay();

    /* Zero sector registers */
    outb(ATA_PRIMARY_BASE + ATA_REG_SECCOUNT, 0);
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_LO,   0);
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_MID,  0);
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_HI,   0);

    outb(ATA_PRIMARY_BASE + ATA_REG_CMD, ATA_CMD_IDENTIFY);
    ata_400ns_delay();

    u8 st = inb(ATA_PRIMARY_BASE + ATA_REG_STATUS);
    if (st == 0) return -1;  /* no drive */

    /* Wait for BSY to clear */
    u32 timeout = 100000;
    while ((inb(ATA_PRIMARY_BASE + ATA_REG_STATUS) & ATA_SR_BSY) && timeout--)
        ;

    /* Check for ATAPI (mid/hi non-zero = not ATA) */
    u8 mid = inb(ATA_PRIMARY_BASE + ATA_REG_LBA_MID);
    u8 hi  = inb(ATA_PRIMARY_BASE + ATA_REG_LBA_HI);
    if (mid != 0 || hi != 0) return -2;  /* ATAPI / SATA in AHCI mode */

    if (ata_poll(true) != 0) return -3;

    /* Read 256 words of IDENTIFY data */
    u16 idata[256];
    for (int i = 0; i < 256; i++)
        idata[i] = inw(ATA_PRIMARY_BASE + ATA_REG_DATA);

    ata_fix_string(idata, 27, 40, ata_model);

    /* LBA28 sector count at word 60-61 */
    ata_sectors = ((u32)idata[61] << 16) | idata[60];

    /* LBA48 support (word 83 bit 10) */
    ata_lba48 = (idata[83] & (1 << 10)) != 0;

    ata_present = true;
    return 0;
}

/* ── Bus master DMA (PIIX and what is like it) ──────────────────────────────── *
 * The controller moves the data itself. By PIO each two bytes are a port access, and in a
 * virtual machine each of those stops it: a thousand times slower. Should DMA ever fail, the
 * command is given again by PIO, and so are all after it. */
#define ATA_CMD_READ_DMA   0xC8
#define ATA_CMD_WRITE_DMA  0xCA
#define DMA_SECTORS 128u
static u16 s_bm;                                             /* its ports; 0: PIO */
static u8  s_dma[DMA_SECTORS * 512u] __attribute__((aligned(65536)));      /* must not cross 64 KB */
static struct { u32 addr; u16 bytes, last; } s_prd __attribute__((aligned(8)));

static void dma_init(void) {
    pci_device_t *d = pci_find_class(0x01, 0x01);
    if (!d || !(d->prog_if & 0x80) || (d->prog_if & 0x01)) return;      /* no bus master, or not at the old ports */
    u32 bar = pci_read32(d->bus, d->device, d->function, 0x20);
    if (!(bar & 1) || !(bar & 0xFFF0u)) return;
    pci_enable_busmaster(d);
    s_bm = (u16)(bar & 0xFFF0u);
    serial_write("[ata] bus master DMA\n");
}
static int wait_idle(void) {                                 /* for as long as a slow disk may take */
    ata_400ns_delay();
    for (u32 t = 0; t < 20000000u; t++) {
        u8 st = inb(ATA_PRIMARY_BASE + ATA_REG_STATUS);
        if (!(st & ATA_SR_BSY)) return st & (ATA_SR_ERR | ATA_SR_DF) ? -1 : 0;
    }
    return -3;
}
static void command(u32 lba, u32 n, u8 cmd) {
    outb(ATA_PRIMARY_BASE + ATA_REG_DRIVE_SEL, (u8)(0xE0 | ((lba >> 24) & 0x0F)));      /* LBA, master, top 4 bits */
    ata_400ns_delay();
    outb(ATA_PRIMARY_BASE + ATA_REG_SECCOUNT, (u8)n);
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_LO,  (u8)lba);
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_MID, (u8)(lba >> 8));
    outb(ATA_PRIMARY_BASE + ATA_REG_LBA_HI,  (u8)(lba >> 16));
    outb(ATA_PRIMARY_BASE + ATA_REG_CMD, cmd);
}
static int dma(u32 lba, u32 n, bool to_disk) {
    s_prd.addr = (u32)(uintptr_t)s_dma; s_prd.bytes = (u16)(n * 512u); s_prd.last = 0x8000;      /* 0: 64 KB */
    outb(s_bm, 0);
    outl((u16)(s_bm + 4), (u32)(uintptr_t)&s_prd);
    outb((u16)(s_bm + 2), (u8)(inb((u16)(s_bm + 2)) | 6));   /* forget the last one's interrupt and error */
    command(lba, n, to_disk ? ATA_CMD_WRITE_DMA : ATA_CMD_READ_DMA);
    outb(s_bm, to_disk ? 1 : 9);
    u8 st = 1;
    for (u32 t = 0; t < 20000000u && (st & 1); t++) {
        st = inb((u16)(s_bm + 2));
        if ((st & 2) || (inb(ATA_PRIMARY_CTRL) & (ATA_SR_BSY | ATA_SR_ERR)) == ATA_SR_ERR) { st |= 2; break; }
    }
    outb(s_bm, 0);
    int rc = wait_idle();
    return (st & 3) || rc ? -1 : 0;
}
static int pio(u32 lba, u32 n, u8 *p, bool to_disk) {
    command(lba, n, to_disk ? ATA_CMD_WRITE_PIO : ATA_CMD_READ_PIO);
    for (u32 s = 0; s < n; s++, p += 512) {
        if (ata_poll(true) != 0) return -3;
        u64 c = 256; void *q = p;
        if (to_disk) __asm__ volatile ("rep outsw" : "+S"(q), "+c"(c) : "d"((u16)ATA_PRIMARY_BASE) : "memory");
        else         __asm__ volatile ("rep insw"  : "+D"(q), "+c"(c) : "d"((u16)ATA_PRIMARY_BASE) : "memory");
    }
    return 0;
}
static int flush(void) {
    outb(ATA_PRIMARY_BASE + ATA_REG_CMD, ATA_CMD_FLUSH);
    return wait_idle();
}
static int transfer(u32 lba, u32 count, u8 *p, bool to_disk) {
    int rc = 0;
    blk_hold();                                              /* the ports and the buffer are one for all */
    for (u32 n; count && !rc; lba += n, count -= n, p += n * 512u) {
        n = count > DMA_SECTORS ? DMA_SECTORS : count;
        if (s_bm) {
            if (to_disk) kmemcpy(s_dma, p, n * 512u);
            if (dma(lba, n, to_disk) == 0) { if (!to_disk) kmemcpy(p, s_dma, n * 512u); continue; }
            serial_write("[ata] DMA failed: by PIO from now on\n");
            s_bm = 0;
        }
        rc = pio(lba, n, p, to_disk);
    }
    blk_release();
    return rc;
}

int ata_read_sectors(u32 lba, u8 count, void *buf) {
    if (!ata_present) {   /* no IDE disk: forward to AHCI / virtio-blk / NVMe */
        blk_dev_t *bd = blk_primary();
        if (!bd || count == 0 || !buf) return -1;
        return blk_read(bd, lba, count, buf) ? -3 : 0;
    }
    if (count == 0 || !buf) return -1;
    if (lba + count > ata_sectors)          return -2;
    return transfer(lba, count, (u8 *)buf, false);
}
int ata_write_sectors(u32 lba, u8 count, const void *buf) {      /* it is on the disk when this returns */
    int r = ata_write_quick(lba, count, buf);
    if (r || !ata_present) return r;
    blk_hold(); r = flush(); blk_release();
    return r ? -3 : 0;
}
int ata_write_quick(u32 lba, u8 count, const void *buf) {        /* not before ata_flush() */
    if (!ata_present) {
        blk_dev_t *bd = blk_primary();
        if (!bd || count == 0 || !buf) return -1;
        return blk_write(bd, lba, count, buf) ? -3 : 0;
    }
    if (count == 0 || !buf) return -1;
    if (lba + count > ata_sectors)          return -2;
    return transfer(lba, count, (u8 *)(uintptr_t)buf, true);
}

/* ── Simple sector cache ────────────────────────────────────────────────────── */
#define CACHE_ENTRIES 8
#define SECTOR_SIZE   512

typedef struct {
    u32  lba;
    bool valid;
    bool dirty;
    u32  lru_tick;
    u8   data[SECTOR_SIZE];
} cache_entry_t;

static cache_entry_t cache[CACHE_ENTRIES];
static u32           cache_tick = 0;

static cache_entry_t *cache_find(u32 lba) {
    for (int i = 0; i < CACHE_ENTRIES; i++)
        if (cache[i].valid && cache[i].lba == lba) return &cache[i];
    return NULL;
}

static cache_entry_t *cache_evict(void) {
    /* Find LRU clean entry first; if all dirty, pick oldest dirty */
    cache_entry_t *best = NULL;
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        if (!cache[i].valid) return &cache[i];
        if (!best || cache[i].lru_tick < best->lru_tick) best = &cache[i];
    }
    if (best && best->dirty)
        ata_write_sectors(best->lba, 1, best->data);
    return best;
}

int ata_cached_read(u32 lba, void *buf) {
    cache_entry_t *e = cache_find(lba);
    if (!e) {
        e = cache_evict();
        e->lba   = lba;
        e->valid = true;
        e->dirty = false;
        if (ata_read_sectors(lba, 1, e->data) != 0) {
            e->valid = false;
            return -1;
        }
    }
    e->lru_tick = ++cache_tick;
    kmemcpy(buf, e->data, SECTOR_SIZE);
    return 0;
}

int ata_cached_write(u32 lba, const void *buf) {
    cache_entry_t *e = cache_find(lba);
    if (!e) {
        e = cache_evict();
        e->lba   = lba;
        e->valid = true;
    }
    kmemcpy(e->data, buf, SECTOR_SIZE);
    e->dirty    = true;
    e->lru_tick = ++cache_tick;
    return 0;
}

void ata_cache_flush(void) {
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        if (cache[i].valid && cache[i].dirty) {
            ata_write_sectors(cache[i].lba, 1, cache[i].data);
            cache[i].dirty = false;
        }
    }
}

/* ── Public getters ─────────────────────────────────────────────────────────── */
int ata_flush(void) {
    if (!ata_present) return blk_primary() ? blk_flush(blk_primary()) : -1;
    blk_hold(); int r = flush(); blk_release();
    return r;
}

bool ata_is_present(void) { return ata_present || blk_primary() != NULL; }
u32  ata_get_sectors(void){
    if (ata_present) return ata_sectors;
    blk_dev_t *bd = blk_primary();
    if (!bd) return 0;
    return bd->sectors > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (u32)bd->sectors;
}
const char *ata_get_model(void) {
    if (ata_present) return ata_model;
    blk_dev_t *bd = blk_primary();
    return bd ? bd->model : ata_model;
}

/* ── Initialise ─────────────────────────────────────────────────────────────── */
void ata_init(void) {
    kmemset(cache, 0, sizeof(cache));
    cache_tick = 0;

    int r = ata_identify();
    if (r == 0) {
        serial_write("[ata] drive: ");
        serial_write(ata_model);
        serial_write(", sectors=");
        char tmp[12]; kutoa(ata_sectors, tmp, 10);
        serial_write(tmp); serial_write("\n");
        dma_init();
        static u8 two[1024] __attribute__((aligned(16)));
        if (ata_read_sectors(0, 2, two) != 0 || blk_foreign(two)) { ata_present = false; serial_write("[ata] it belongs to another system: left alone\n"); }
        pci_claim(pci_find_class(0x01, 0x01), "ATA disk (IDE)");   /* Monitor > Devices */
    } else {
        serial_write("[ata] no drive found (");
        char tmp[4]; kitoa(r, tmp, 10); serial_write(tmp);
        serial_write(")\n");
    }
    /* Probe the other storage controllers (AHCI, virtio-blk, NVMe); the first
     * one found becomes the fallback system disk when there is no IDE drive. */
    blk_init_all();
    if (!ata_present && blk_primary()) {
        serial_write("[ata] using block backend ");
        serial_write(blk_primary()->name);
        serial_write(" as system disk\n");
    }
}
