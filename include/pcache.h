/* CareOS include/pcache.h -- the page cache, and the Linux guest disk.
 *
 * The page cache keeps one physical frame per (key, page index) of a file.
 * The cache owns one page_ref on each frame; pc_get hands out the frame with
 * one more reference that belongs to the caller (map it, or page_ref_put it).
 * A miss fills the page with interrupts on (disk I/O); two tasks missing the
 * same page at once both fill, and the second one's frame is dropped.
 * Nothing is evicted yet (phase-3 ruling P3); all-zero pages (holes) are not
 * cached but share one zero frame, and below the reserve nothing new is cached. */
#ifndef CAREOS_PCACHE_H
#define CAREOS_PCACHE_H
#include "kernel.h"
#include "ext2v.h"

#define PC_FAIL (~0u)
/* Fill one 4 KiB page of obj (zeroes past EOF); 0 or -errno. */
typedef int (*pc_fill_fn)(void *obj, u64 index, u8 *page);
u32  pc_get(u64 key, u64 index, pc_fill_fn fill, void *obj);
u32  pc_zero_frame(void);              /* the shared zero frame, with a reference for the caller */
/* Below PC_RESERVE_FRAMES free frames (the Linux layer's reserve) pages are
 * read uncached; below PC_FLOOR_FRAMES not at all. */
#define PC_RESERVE_FRAMES 65536u
#define PC_FLOOR_FRAMES   4096u
void pc_stats(u64 *pages, u64 *hits, u64 *misses);

/* The CareOS-Linux disk (careos-linux.img), found by its ext2 label at boot. */
void     lxdisk_init(void);
ext2v_t *lxdisk_volume(void);          /* NULL when there is no Linux disk */
const char *lxdisk_device(void);       /* "vblk0", "ahci1", ... */
#define LXDISK_LABEL "CareOS-Linux"

/* drivers/storage/blk.c: true when device i carries the CareOS-Linux label
 * (blk_primary never picks such a device). */
bool blk_is_linux_disk(u32 i);
#endif
