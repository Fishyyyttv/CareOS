/* CareOS kernel/linux/lx_vfs.h -- the guest file layer: what Linux programs see.
 *
 * Refcounted nodes with per-filesystem operations, a mount table keyed by
 * canonical path, and a component-by-component path walk that follows
 * symlinks. One namespace for every Linux process (phase-3 ruling P2):
 *   /        the CareOS-Linux disk (read-only this phase), or an empty root
 *   /careos  the CareOS VFS (read-only), where CareOS's own files appear
 * plus tmpfs and synthesized /dev /proc /sys /etc (later tasks). */
#ifndef CAREOS_LX_VFS_H
#define CAREOS_LX_VFS_H
#include "kernel.h"
#include "cred.h"

#define LX_PATH_MAX 1024
#define LX_NAME_MAX 255

enum { LX_NT_REG = 1, LX_NT_DIR, LX_NT_LNK, LX_NT_CHR, LX_NT_FIFO, LX_NT_SOCK };
#define LX_DT_FIFO 1
#define LX_DT_CHR  2
#define LX_DT_DIR  4
#define LX_DT_REG  8
#define LX_DT_LNK 10
#define LX_DT_SOCK 12

typedef struct lx_node lx_node_t;
typedef struct {
    i64  (*read)(lx_node_t *, u64 off, void *kbuf, u64 n);
    i64  (*write)(lx_node_t *, u64 off, const void *kbuf, u64 n);          /* NULL: EROFS */
    int  (*lookup)(lx_node_t *dir, const char *name, u32 len, lx_node_t **out);   /* out held */
    int  (*readdir)(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype);
    int  (*readlink)(lx_node_t *, char *buf, u32 cap);                      /* length, NUL-terminated */
    u32  (*getpage)(lx_node_t *, u64 index);       /* frame with one ref for the caller, ~0u on error */
    int  (*access)(lx_node_t *, const cred_t *c, u32 want);   /* NULL: mode bits */
    void (*release)(lx_node_t *);                  /* refs reached 0 */
} lx_node_ops_t;

struct lx_node {
    u32 refs;
    u8  type;                          /* LX_NT_* */
    bool cached;                       /* owned by a filesystem cache: never released */
    bool shared_ok;                    /* MAP_SHARED writes reach the file (getpage frames are the file) */
    u32 mode;                          /* permission bits (07777) */
    u32 uid, gid, nlink;
    u64 size, ino, dev, rdev;
    i64 atime, mtime, ctime;
    const lx_node_ops_t *ops;
    void *priv;
};

lx_node_t *lx_node_hold(lx_node_t *n);
void lx_node_put(lx_node_t *n);
u32  lx_node_stmode(const lx_node_t *n);           /* S_IF* | mode */
/* ACC_R / ACC_W / ACC_X (cred.h) against cred c (NULL = the current task's). */
int  lx_node_access(lx_node_t *n, const cred_t *c, u32 want);

int  lx_mount(const char *canon, lx_node_t *root);    /* takes the reference */

#define LX_WALK_NOFOLLOW 1   /* the last component is not followed if it is a symlink */
#define LX_WALK_PARENT   2   /* stop at the parent: *out is the directory, last = final name */
/* Walk path (absolute, or relative to the canonical directory base) as cred c
 * (NULL = current). On success *out is held and canon is the canonical path of
 * the result (the parent, with LX_WALK_PARENT). 0 or -errno. */
int  lx_walk(const cred_t *c, const char *base, const char *path, u32 flags,
             lx_node_t **out, char canon[LX_PATH_MAX], char last[LX_NAME_MAX + 1]);

/* An open file description: what dup and fork share (offset, status flags). */
typedef struct lx_file {
    u32 refs;
    lx_node_t *node;
    u64 off;                           /* file position, or the readdir cookie */
    char path[LX_PATH_MAX];            /* canonical path it was opened by */
} lx_file_t;
lx_file_t *lx_file_new(lx_node_t *node, const char *canon);   /* takes the node reference */
void lx_file_hold(lx_file_t *f);
void lx_file_put(lx_file_t *f);

/* Filesystems. */
lx_node_t *lx_fs_disk_root(void);          /* NULL without the CareOS-Linux disk */
lx_node_t *lx_fs_careos_root(void);        /* the CareOS VFS root */
lx_node_t *lx_fs_empty_dir(void);          /* an empty directory (root without a disk) */
void lx_vfs_init(void);                    /* builds the guest namespace (once) */
#endif
