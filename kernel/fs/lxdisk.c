/* CareOS kernel/fs/lxdisk.c -- the CareOS-Linux disk (careos-linux.img).
 *
 * Found at boot by its ext2 label on any registered block device and opened
 * through ext2w, which puts back in order what a power cut left and keeps the
 * volume's own blocks (inodes, folders, block pointers) in memory. One caller
 * at a time: every ext2v_ and ext2w_ call on it is made between lxdisk_lock
 * and lxdisk_unlock. File contents go past it, straight to the device. */
#include "pcache.h"
#include "blk.h"

static blk_dev_t *s_dev;
static ext2w_t *s_w;
static volatile int s_lock, s_waits = -1;

/* As the block layer's: a page fault comes here with interrupts off. */
static bool take(u32 tries_max) {
    task_hold();
    for (u32 tries = 0; __sync_lock_test_and_set(&s_lock, 1); tries++) {
        if (tries_max && tries >= tries_max) { task_release(); return false; }
        s_waits = task_current_idx();
        if (tries < 16) task_yield();
        else task_sleep_until(timer_ms() + 1);
    }
    return true;
}
void lxdisk_lock(void) { take(0); }
bool lxdisk_lock_last(void) { return take(4000); }
void lxdisk_unlock(void) {
    int w = s_waits;
    s_waits = -1;
    __sync_lock_release(&s_lock);
    task_release();
    if (w >= 0 && w != task_current_idx()) { if (!task_slot_dead(w)) task_wake(w); task_yield(); }
}

/* Offsets and lengths are whole sectors. */
static int dev_read(void *ctx, u64 off, u32 len, void *buf) {
    blk_dev_t *d = (blk_dev_t *)ctx;
    return blk_read(d, off / 512, len / 512, buf) ? -EXT2V_EIO : 0;
}
static int dev_write(void *ctx, u64 off, u32 len, const void *buf) {
    blk_dev_t *d = (blk_dev_t *)ctx;
    return blk_write(d, off / 512, len / 512, buf) ? -EXT2V_EIO : 0;
}
static int dev_flush(void *ctx) { return blk_flush((blk_dev_t *)ctx) ? -EXT2V_EIO : 0; }
int lxdisk_read(u64 off, u32 len, void *buf) { return dev_read(s_dev, off, len, buf); }
int lxdisk_write(u64 off, u32 len, const void *buf) {
#ifdef CAREOS_QA_WL
    task_yield();                                        /* as when another task has the device: whoever holds the lock may be ended just now */
#endif
    return dev_write(s_dev, off, len, buf);
}

void lxdisk_init(void) {
    for (u32 i = 0; i < blk_count(); i++) {
        if (!blk_is_linux_disk(i)) continue;
        blk_dev_t *d = blk_get(i);
        char label[17], t[128];
        ext2w_t *w;
        if (ext2w_open(dev_read, dev_write, dev_flush, d, 0, &w, label)) { ksprintf(t, "[lxdisk] %s: cannot open the CareOS-Linux volume\n", d->name); serial_write(t); continue; }
        s_dev = d; s_w = w;
        ksprintf(t, "[lxdisk] %s on %s, %u-byte blocks%s\n", label, d->name, ext2v_block_size(ext2w_volume(w)), ext2w_writable(w) ? "" : ", read-only");
        serial_write(t);
        return;
    }
    serial_write("[lxdisk] no CareOS-Linux disk: Linux programs use /careos only\n");
}

ext2v_t *lxdisk_volume(void) { return s_w ? ext2w_volume(s_w) : 0; }
ext2w_t *lxdisk_writer(void) { return s_w; }
const char *lxdisk_device(void) { return s_dev ? s_dev->name : ""; }
