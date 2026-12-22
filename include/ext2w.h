/* CareOS include/ext2w.h -- writing to an ext2 volume (4 KiB blocks).
 *
 * Changes to the volume's structure (inodes, bitmaps, directories, block
 * pointers) are made in memory and reach the disk together, in ext2w_commit:
 * first into a journal (the file /.careos-journal, made with the image), then
 * into place. A power cut leaves the state of the last commit; ext2w_open puts
 * it back in order. File contents are the caller's: written straight to the
 * blocks ext2w_block names, before the commit that makes them part of the file.
 *
 * Not reentrant: one call at a time (the kernel holds a lock). Errors are
 * negated errno values; after one that leaves things half done (I/O, memory)
 * the volume takes no more changes and stays as last committed. Pure: runs on
 * the host against an image file (tests/host/test_ext2w.c). */
#ifndef CAREOS_EXT2W_H
#define CAREOS_EXT2W_H
#include "ext2v.h"

#define EXT2W_ENOSPC    28
#define EXT2W_EROFS     30
#define EXT2W_EFBIG     27
#define EXT2W_ENOTEMPTY 39
#define EXT2W_ORPHANS   900u         /* the most a commit remembers */
#define EXT2W_JOURNAL   ".careos-journal"

typedef int (*ext2w_write_fn)(void *ctx, u64 off, u32 len, const void *buf);
typedef int (*ext2w_flush_fn)(void *ctx);       /* everything written so far is on the disk */
typedef struct ext2w ext2w_t;

int  ext2w_open(ext2v_read_fn rd, ext2w_write_fn wr, ext2w_flush_fn fl, void *ctx, u32 now, ext2w_t **out, char label[17]);
void ext2w_close(ext2w_t *w);                   /* what is not committed is lost */
ext2v_t *ext2w_volume(ext2w_t *w);              /* for the ext2v_* reads: they see uncommitted changes */
bool ext2w_writable(const ext2w_t *w);
void ext2w_give_up(ext2w_t *w);                 /* contents could not be written: nothing more is, the disk stays as last committed */
u32  ext2w_pending(const ext2w_t *w);           /* blocks the next commit writes; commit before EXT2W_FULL */
#define EXT2W_FULL 1200u
u64  ext2w_free_blocks(const ext2w_t *w);

int  ext2w_new_inode(ext2w_t *w, const ext2v_inode_t *dir, u16 mode, u32 uid, u32 gid, u32 now, ext2v_inode_t *out);  /* links 0 */
int  ext2w_put_inode(ext2w_t *w, const ext2v_inode_t *in);
int  ext2w_free_inode(ext2w_t *w, ext2v_inode_t *in, u32 now);          /* and its contents */
/* The block of logical block l, made if it is a hole (*fresh: contents are the caller's to write). */
int  ext2w_block(ext2w_t *w, ext2v_inode_t *in, u64 l, u64 *pblock, bool *fresh);
int  ext2w_truncate(ext2w_t *w, ext2v_inode_t *in, u64 size);           /* the last block's tail is the caller's to clear */
int  ext2w_symlink(ext2w_t *w, ext2v_inode_t *in, const char *target, u32 len);
/* Directories. type: Linux DT_*. Link counts are the caller's. */
int  ext2w_dir_init(ext2w_t *w, ext2v_inode_t *dir, u32 parent);        /* "." and ".." */
int  ext2w_dir_add(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len, u32 ino, u8 type);
int  ext2w_dir_del(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len);
int  ext2w_dir_set(ext2w_t *w, ext2v_inode_t *dir, const char *name, u32 len, u32 ino, u8 type);   /* the name now means ino */
int  ext2w_lookup(ext2w_t *w, const ext2v_inode_t *dir, const char *name, u32 len, u32 *ino);
int  ext2w_dir_seek(ext2w_t *w, const ext2v_inode_t *dir, u64 *cookie);  /* on to the next entry there is, when what the cookie named is gone */
int  ext2w_dir_empty(ext2w_t *w, const ext2v_inode_t *dir);             /* 1, 0 or -errno */

/* orphans: inodes without a name that programs still have open; freed by ext2w_open if no later commit says otherwise. */
int  ext2w_commit(ext2w_t *w, const u32 *orphans, u32 n);
/* Commit, and leave nothing in the journal to be done again: another system may write to the disk now. */
int  ext2w_rest(ext2w_t *w);
#endif
