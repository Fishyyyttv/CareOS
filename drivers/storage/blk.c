/* CareOS - drivers/storage/blk.c : block-device registry + shared PCI helpers */
#include "blk.h"

static blk_dev_t g_devs[BLK_MAX_DEVS];
static u32       g_ndevs;
static volatile int g_lock, g_waits = -1;     /* the task that asked last, or -1 */

/* Only one processor runs tasks, so whoever has the lock was interrupted and
 * goes on only when we let it: a page fault comes here with interrupts off. */
static void blk_lock(void) {
    task_hold();                                    /* whoever ends us here would leave it locked */
    for (u32 tries = 0; __sync_lock_test_and_set(&g_lock, 1); tries++) {
        g_waits = task_current_idx();
        if (tries < 16) task_yield();
        else task_sleep_until(timer_ms() + 1);      /* also past a task of high priority */
    }
}
void blk_hold(void) { blk_lock(); }                 /* the IDE driver (ata.c) is not one of these, but waits like them */
/* Whoever waits comes next, or a task that only reads would have the disk for itself. */
static void blk_unlock(void) {
    int w = g_waits;
    g_waits = -1;
    __sync_lock_release(&g_lock);
    task_release();
    if (w >= 0 && w != task_current_idx()) { if (!task_slot_dead(w)) task_wake(w); task_yield(); }
}

blk_stats_t blk_stats;

void blk_log(const char *s) { serial_write(s); }
void blk_log_u64(const char *pre, u64 v) {
    char b[24]; int n = 0; char t[24];
    serial_write(pre);
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) b[i] = t[n - 1 - i];
    b[n] = 0;
    serial_write(b);
    serial_write("\n");
}

int blk_register(const blk_dev_t *d) {
    if (g_ndevs >= BLK_MAX_DEVS) return -1;
    g_devs[g_ndevs] = *d;
    return (int)g_ndevs++;
}
u32 blk_count(void) { return g_ndevs; }
blk_dev_t *blk_get(u32 i) { return i < g_ndevs ? &g_devs[i] : NULL; }
/* The CareOS data disk is the first device that is not the Linux guest disk
 * (careos-linux.img, ext2 label "CareOS-Linux"): with both on AHCI the Linux
 * disk may enumerate first, and ext2/home/settings must never land on it. */
static int  g_primary = 0;
static bool g_linux[BLK_MAX_DEVS];
bool blk_is_linux_disk(u32 i) { return i < g_ndevs && g_linux[i]; }
blk_dev_t *blk_primary(void) { return g_primary >= 0 && (u32)g_primary < g_ndevs ? &g_devs[g_primary] : NULL; }

/* The first two sectors of a disk that somebody else uses: a boot sector, a partition table, an encrypted
 * volume. CareOS's own disks have nothing there but the mark of a set-up (mkfs.c). It writes to the end of
 * its disk without being asked (settings, accounts), where another system may keep a copy of its table. */
bool blk_foreign(const u8 *two) {
    static const char mark[] = "CareOS is setting up";
    bool ours = true;
    for (u32 i = 0; mark[i]; i++) if (two[512 + i] != (u8)mark[i]) ours = false;
    for (u32 i = 0; i < (ours ? 512u : 1024u); i++) if (two[i]) return true;
    return false;
}

static void blk_pick_primary(void) {
    static u8 sec[1024] __attribute__((aligned(16)));
    g_primary = -1;
    for (u32 i = 0; i < g_ndevs; i++) {
        /* superblock at byte 1024 = sector 2: magic at 56, volume name at 120 */
        static const char want[] = "CareOS-Linux";
        bool lx = false;
        if (blk_read(&g_devs[i], 2, 1, sec) == 0 && sec[56] == 0x53 && sec[57] == 0xEF) {
            lx = true;
            for (u32 k = 0; k < sizeof want; k++) if (sec[120 + k] != (u8)want[k]) { lx = false; break; }
        }
        g_linux[i] = lx;
        if (lx) { serial_write("[blk] "); serial_write(g_devs[i].name); serial_write(" is the Linux guest disk\n"); }
        else if (g_primary >= 0) continue;
        else if (blk_read(&g_devs[i], 0, 2, sec) != 0 || blk_foreign(sec)) { serial_write("[blk] "); serial_write(g_devs[i].name); serial_write(" belongs to another system: left alone\n"); }
        else g_primary = (int)i;
    }
}

#if defined(CAREOS_QA_WL) || defined(CAREOS_LINUX_SELFTEST)
u32 blk_qa_delay;                                /* ms every read takes longer */
static void delay(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0" : "=r"(f));
    u32 t0 = timer_ms();
    if (!blk_qa_delay) return;
    if (f & 0x200) while (timer_ms() - t0 < blk_qa_delay) __asm__ volatile ("pause");
    else task_sleep_until(t0 + blk_qa_delay);
}
#else
static inline void delay(void) { }
#endif
int blk_read(blk_dev_t *d, u64 lba, u32 count, void *buf) {
    if (!d || !d->read || lba + count > d->sectors) return -1;
    u8 *p = buf; int rc = 0;
    blk_lock();
    delay();
    while (count && !rc) {
        u32 n = count > BLK_MAX_XFER ? BLK_MAX_XFER : count;
        blk_stats.reads++; blk_stats.rsec += n;
        rc = d->read(d->ctx, lba, n, p);
        lba += n; count -= n; p += (u64)n * 512;
    }
    blk_unlock();
    return rc;
}
int blk_write(blk_dev_t *d, u64 lba, u32 count, const void *buf) {
    if (!d || !d->write || lba + count > d->sectors) return -1;
    const u8 *p = buf; int rc = 0;
    blk_lock();
    while (count && !rc) {
        u32 n = count > BLK_MAX_XFER ? BLK_MAX_XFER : count;
        blk_stats.writes++; blk_stats.wsec += n;
        rc = d->write(d->ctx, lba, n, p);
        lba += n; count -= n; p += (u64)n * 512;
    }
    blk_unlock();
    return rc;
}
void blk_release(void) { blk_unlock(); }
int blk_flush(blk_dev_t *d) {
    if (!d || !d->flush) return 0;
    blk_lock(); blk_stats.flushes++; int rc = d->flush(d->ctx); blk_unlock();
    return rc;
}

void pci_enable_busmaster(pci_device_t *d) {
    u16 cmd = pci_read16(d->bus, d->device, d->function, 0x04);
    pci_write32(d->bus, d->device, d->function, 0x04, (u32)(cmd | 0x07) & 0xFFFF);
}

/* Return the physical base of a memory BAR (handles 64-bit BARs), size-probes
 * it, relocates it below 4 GiB if the firmware placed it above (the kernel only
 * identity-maps the first 4 GiB), and marks the covering pages uncacheable. */
u64 pci_bar_mmio(pci_device_t *d, int bar, u32 *size_out) {
    u8 off = (u8)(0x10 + bar * 4);
    u32 lo = pci_read32(d->bus, d->device, d->function, off);
    if (lo & 1) return 0;                       /* I/O BAR */
    int is64 = ((lo >> 1) & 3) == 2;
    u32 hi = is64 ? pci_read32(d->bus, d->device, d->function, (u8)(off + 4)) : 0;
    u16 cmd = pci_read16(d->bus, d->device, d->function, 0x04);
    pci_write32(d->bus, d->device, d->function, 0x04, (u32)(cmd & ~0x7u));
    pci_write32(d->bus, d->device, d->function, off, 0xFFFFFFFFu);
    u32 sz = pci_read32(d->bus, d->device, d->function, off) & ~0xFu;
    pci_write32(d->bus, d->device, d->function, off, lo);
    u32 size = (~sz) + 1;
    if (size == 0) size = 0x1000;
    u64 base = ((u64)hi << 32) | (lo & ~0xFu);
    if (base == 0 || base >= 0x100000000ULL) {
        /* park it in a free window under 4 GiB (above typical PCI hole start) */
        static u32 next = 0xFC000000u;
        u32 a = (next + size - 1) & ~(size - 1);
        next = a + size;
        pci_write32(d->bus, d->device, d->function, off, (lo & 0xFu) | a);
        if (is64) pci_write32(d->bus, d->device, d->function, (u8)(off + 4), 0);
        base = a;
        blk_log_u64("[pci] BAR relocated to ", base);
    }
    pci_write32(d->bus, d->device, d->function, 0x04, (u32)(cmd | 0x7) & 0xFFFF);
    paging_map_mmio((u32)base, size);
    if (size_out) *size_out = size;
    return base;
}

void blk_init_all(void) {
    ahci_init();
    virtio_blk_init();
    nvme_init();
    blk_log_u64("[blk] devices registered: ", g_ndevs);
    blk_pick_primary();
#ifdef CAREOS_BLK_SELFTEST
    blk_selftest();
#endif
}

#ifdef CAREOS_BLK_SELFTEST
/* Read sector 0 and last sector of every device; on non-primary devices (and on
 * the primary when it is not a PIO disk) also do a write/readback of the last
 * sector with a pattern, then restore it. */
void blk_selftest(void) {
    static u8 a[1024] __attribute__((aligned(16))), b[1024] __attribute__((aligned(16)));
    for (u32 i = 0; i < g_ndevs; i++) {
        blk_dev_t *d = &g_devs[i];
        serial_write("[blk-test] "); serial_write(d->name); serial_write(" "); serial_write(d->model); serial_write("\n");
        blk_log_u64("  sectors=", d->sectors);
        int r = blk_read(d, 0, 1, a);
        u32 sum = 0; for (int k = 0; k < 512; k++) sum += a[k];
        blk_log_u64("  read0 rc+1000=", (u64)(r + 1000)); blk_log_u64("  sum0=", sum);
        u64 last = d->sectors - 2;
        r = blk_read(d, last, 2, a);                      /* 2 sectors: multi-sector path */
        blk_log_u64("  readlast rc+1000=", (u64)(r + 1000));
        for (int k = 0; k < 1024; k++) b[k] = (u8)(k * 7 + 3 + i);
        r = blk_write(d, last, 2, b);
        blk_flush(d);
        u8 c[1024] __attribute__((aligned(16))); kmemset(c, 0, sizeof c);
        int r2 = blk_read(d, last, 2, c);
        int ok = (r == 0 && r2 == 0); for (int k = 0; k < 1024; k++) if (c[k] != b[k]) ok = 0;
        blk_write(d, last, 2, a); blk_flush(d);          /* restore */
        serial_write(ok ? "  WRITE-READBACK OK\n" : "  WRITE-READBACK FAIL\n");
    }
    serial_write("[blk-test] done\n");
}
#endif
