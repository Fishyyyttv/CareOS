/* Which disk CareOS takes as its own: never one that somebody else uses. */
#include "../../drivers/storage/blk.c"
extern int printf(const char *, ...); extern void *memset(void *, int, __SIZE_TYPE__), *memcpy(void *, const void *, __SIZE_TYPE__);
static u8 disk[4][8 * 512]; static u32 n_disks; static int broken = -1;
static int rd(void *c, u64 lba, u32 n, void *b) { if ((int)(u64)c == broken) return -1; memcpy(b, disk[(u64)c] + lba * 512, n * 512); return 0; }
void ahci_init(void) { for (u64 i = 0; i < n_disks; i++) { blk_dev_t d; memset(&d, 0, sizeof d); d.name[0] = 'a' + (char)i; d.sectors = 8; d.ctx = (void *)i; d.read = rd; blk_register(&d); } }
void virtio_blk_init(void) {} void nvme_init(void) {} void serial_write(const char *s) { (void)s; }
void task_hold(void) {} void task_release(void) {} int task_current_idx(void) { return 0; } bool task_slot_dead(int i) { (void)i; return 0; } void task_wake(int i) { (void)i; } void task_yield(void) {}
static int bad;
static void is(const char *what, int want) {
    g_ndevs = 0; blk_init_all(); int got = blk_primary() ? blk_primary()->name[0] - 'a' : -1;
    if (got != want) { printf("FAIL %s: took %d, not %d\n", what, got, want); bad++; }
    memset(disk, 0, sizeof disk); broken = -1;
}
static void put(u32 d, u32 at, const char *s, u32 n) { memcpy(disk[d] + at, s, n); }
static void ext2(u32 d, const char *label) { put(d, 1024 + 56, "\x53\xEF", 2); for (u32 i = 0; label[i]; i++) disk[d][1024 + 120 + i] = (u8)label[i]; }
int main(void) {
    n_disks = 1;
    is("an empty disk", 0);
    ext2(0, "CareOS"); is("a CareOS disk", 0);
    put(0, 512, "CareOS is setting up 01", 23); is("a set-up that was cut off", 0);
    ext2(0, "CareOS-Linux"); is("only the Linux disk", -1);
    put(0, 510, "\x55\xAA", 2); put(0, 512, "EFI PART", 8); is("a Windows disk (GPT)", -1);
    put(0, 510, "\x55\xAA", 2); is("an older partitioned disk", -1);
    put(0, 512, "EFI PART", 8); is("a GPT whose first sector is lost", -1);
    put(0, 0, "LUKS\xba\xbe", 6); is("an encrypted disk", -1);
    broken = 0; is("a disk that cannot be read", -1);
    n_disks = 3;
    put(0, 510, "\x55\xAA", 2); put(0, 512, "EFI PART", 8); ext2(1, "CareOS-Linux"); ext2(2, "CareOS"); is("Windows, Linux, CareOS", 2);
    put(0, 510, "\x55\xAA", 2); put(1, 510, "\x55\xAA", 2); put(2, 510, "\x55\xAA", 2); is("three of somebody else", -1);
    if (!bad) printf("disk_choice: ok\n"); return bad != 0;
}
