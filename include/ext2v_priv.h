/* CareOS include/ext2v_priv.h -- what ext2v.c and ext2w.c share. */
#ifndef CAREOS_EXT2V_PRIV_H
#define CAREOS_EXT2V_PRIV_H
#include "ext2v.h"

#ifdef HOST_TEST
#include <stdlib.h>
#include <string.h>
#define V_ALLOC(n) malloc(n)
#define V_FREE(p)  free(p)
#define V_COPY     memcpy
#define V_ZERO(p, n) memset(p, 0, n)
#else
#define V_ALLOC(n) kmalloc(n)
#define V_FREE(p)  kfree(p)
#define V_COPY     kmemcpy
#define V_ZERO(p, n) kmemset(p, 0, n)
#endif

#define INDEX_FL          0x1000u
struct ext2v {
    ext2v_read_fn rd; void *ctx;
    u32 bs, inode_size, inodes_per_group, groups;
    u64 blocks, free_blocks;
    bool filetype;
    u32 *itable;                       /* inode table block of each group */
};
#endif
