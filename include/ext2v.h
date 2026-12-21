/* CareOS include/ext2v.h -- an instance-based, read-only ext2 reader.
 *
 * Used for the Linux guest disk (careos-linux.img). Unlike kernel/ext2.c,
 * which is the CareOS data disk's driver (one volume, journaled writes),
 * every call here takes the volume it works on, sizes and offsets are 64-bit,
 * and block reads go through a callback so the same code runs on the host
 * (tests/host/test_ext2v.c reads an image file) and in the kernel (blk_read). */
#ifndef CAREOS_EXT2V_H
#define CAREOS_EXT2V_H

#ifdef HOST_TEST
#include <stdint.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t i32; typedef int64_t i64;
#else
#include "kernel.h"
#endif

/* Errors are negated Linux errno values. */
#define EXT2V_EIO      5
#define EXT2V_ENOENT   2
#define EXT2V_ENOMEM  12
#define EXT2V_ENOTDIR 20
#define EXT2V_EINVAL  22
#define EXT2V_ENOTSUP 95

/* Read len bytes at byte offset off of the device; 0 or -errno. */
typedef int (*ext2v_read_fn)(void *ctx, u64 off, u32 len, void *buf);

typedef struct ext2v ext2v_t;
typedef struct {
    u32 ino;
    u16 mode;              /* type and permission bits, as in st_mode */
    u16 links;
    u32 uid, gid;
    u64 size;
    u32 atime, mtime, ctime;
    u32 flags;             /* EXT2_INDEX_FL 0x1000 on htree directories */
    u32 block[15];
    u32 blocks512;
} ext2v_inode_t;

#define EXT2V_ROOT 2

int  ext2v_open(ext2v_read_fn rd, void *ctx, ext2v_t **out, char label[17]);
void ext2v_close(ext2v_t *v);
u32  ext2v_block_size(const ext2v_t *v);
u64  ext2v_blocks(const ext2v_t *v);
u64  ext2v_free_blocks(const ext2v_t *v);
int  ext2v_inode(ext2v_t *v, u32 ino, ext2v_inode_t *out);
/* Physical block of a file's logical block; *pblock = 0 for a hole. */
int  ext2v_bmap(ext2v_t *v, const ext2v_inode_t *in, u64 lblock, u64 *pblock);
/* Bytes read (0 at or past EOF), holes as zeroes; or -errno. */
i64  ext2v_read(ext2v_t *v, const ext2v_inode_t *in, u64 off, void *buf, u32 len);
int  ext2v_lookup(ext2v_t *v, const ext2v_inode_t *dir, const char *name, u32 len, u32 *ino);
/* One entry per call from *cookie (start at 0): 1 = entry, 0 = end, -errno.
 * type: Linux DT_* (DT_REG 8, DT_DIR 4, DT_LNK 10, ...). */
int  ext2v_readdir(ext2v_t *v, const ext2v_inode_t *dir, u64 *cookie, char name[256], u32 *ino, u8 *type);
/* The symlink target (fast or slow), NUL-terminated; its length or -errno. */
int  ext2v_readlink(ext2v_t *v, const ext2v_inode_t *in, char *buf, u32 cap);

#endif
