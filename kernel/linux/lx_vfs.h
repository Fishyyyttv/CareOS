/* CareOS kernel/linux/lx_vfs.h -- the guest file layer: what Linux programs see.
 *
 * Refcounted nodes with per-filesystem operations, a mount table keyed by
 * canonical path, and a component-by-component path walk that follows
 * symlinks. One namespace for every Linux process (phase-3 ruling P2):
 *   /        the CareOS-Linux disk (read-only), or an empty root
 *            with the installed programs in its folder /apps over it (lx_fs_apps.c)
 *   /home, /root, /apps   folders of that disk that take writes
 *   /careos  the CareOS VFS, where CareOS's own files appear: a person's
 *            programs change what is in that person's home, nothing else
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
#define LX_SEAL_SEAL 1u
#define LX_SEAL_SHRINK 2u
#define LX_SEAL_GROW 4u
#define LX_SEAL_WRITE 8u
#define LX_SEAL_FUTURE 16u
#define LX_SEALS 0x80000000u           /* in lx_node.seals: the file has them at all */

/* setattr: what to change (valid is a mask of LX_ATTR_*). */
#define LX_ATTR_MODE  1
#define LX_ATTR_UID   2
#define LX_ATTR_GID   4
#define LX_ATTR_ATIME 8
#define LX_ATTR_MTIME 16
typedef struct { u32 valid, mode, uid, gid; i64 atime, mtime; } lx_attr_t;

/* Write-side ops are NULL on a read-only filesystem: callers return EROFS.
 * Names are single components, NUL-terminated; callers checked permissions. */
typedef struct {
    i64  (*read)(lx_node_t *, u64 off, void *kbuf, u64 n);
    i64  (*write)(lx_node_t *, u64 off, const void *kbuf, u64 n);          /* NULL: EROFS */
    int  (*lookup)(lx_node_t *dir, const char *name, u32 len, lx_node_t **out);   /* out held */
    int  (*readdir)(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype);
    int  (*readlink)(lx_node_t *, char *buf, u32 cap);                      /* length, NUL-terminated */
    u32  (*getpage)(lx_node_t *, u64 index);       /* frame with one ref for the caller, ~0u on error */
    int  (*access)(lx_node_t *, const cred_t *c, u32 want);   /* NULL: mode bits */
    void (*release)(lx_node_t *);                  /* refs reached 0 */
    int  (*create)(lx_node_t *dir, const char *name, u32 mode, const cred_t *c, lx_node_t **out);   /* out held */
    int  (*mkdir)(lx_node_t *dir, const char *name, u32 mode, const cred_t *c);
    int  (*unlink)(lx_node_t *dir, const char *name);                      /* not a directory */
    int  (*rmdir)(lx_node_t *dir, const char *name);                       /* an empty directory */
    int  (*rename)(lx_node_t *odir, const char *oname, lx_node_t *ndir, const char *nname, u32 flags);   /* same fs */
    int  (*link)(lx_node_t *dir, const char *name, lx_node_t *node);       /* one more name for a file; same fs */
    int  (*symlink)(lx_node_t *dir, const char *name, const char *target, const cred_t *c);
    int  (*mknod)(lx_node_t *dir, const char *name, u8 type, u32 mode, const cred_t *c, lx_node_t **out);   /* LX_NT_SOCK; out held */
    int  (*truncate)(lx_node_t *, u64 size);
    int  (*setattr)(lx_node_t *, const lx_attr_t *);
    int  (*sync)(lx_node_t *);                     /* NULL: nothing that lasts */
} lx_node_ops_t;

struct lx_node {
    u32 refs;
    u8  type;                          /* LX_NT_* */
    bool cached;                       /* owned by a filesystem cache: never released */
    bool shmap;                        /* some program has or had it mapped shared and writable */
    bool shared_ok;                    /* MAP_SHARED writes reach the file (getpage frames are the file) */
    u32 mode;                          /* permission bits (07777) */
    u32 uid, gid, nlink;
    u32 seals;                         /* F_SEAL_*, on a memory file (LX_SEALS set) */
    u64 size, ino, dev, rdev;
    i64 atime, mtime, ctime;
    const lx_node_ops_t *ops;
    void *priv;
    char *name;                        /* the path it was first opened or run by (/proc/<pid>/maps), or NULL */
};

lx_node_t *lx_node_hold(lx_node_t *n);
void lx_node_set_name(lx_node_t *n, const char *path);   /* first one wins; released nodes free it */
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
    bool wr;                           /* opened for writing */
    char path[LX_PATH_MAX];            /* canonical path it was opened by */
} lx_file_t;
lx_file_t *lx_file_new(lx_node_t *node, const char *canon);   /* takes the node reference */
void lx_file_hold(lx_file_t *f);
void lx_file_put(lx_file_t *f);

/* Programs are told what changed (lx_notify.c). */
#define LX_IN_MODIFY        0x002u
#define LX_IN_ATTRIB        0x004u
#define LX_IN_CLOSE_WRITE   0x008u
#define LX_IN_CLOSE_NOWRITE 0x010u
#define LX_IN_OPEN          0x020u
#define LX_IN_MOVED_FROM    0x040u
#define LX_IN_MOVED_TO      0x080u
#define LX_IN_CREATE        0x100u
#define LX_IN_DELETE        0x200u
#define LX_IN_DELETE_SELF   0x400u
#define LX_IN_MOVE_SELF     0x800u
#define LX_IN_Q_OVERFLOW    0x4000u
#define LX_IN_IGNORED       0x8000u
#define LX_IN_ISDIR         0x40000000u
void lx_notify(const char *path, u32 mask);
void lx_notify_in(const char *dir, const char *name, u32 mask);
void lx_notify_gone(const char *dir, const char *name);
void lx_notify_moved(const char *od, const char *on, const char *nd, const char *nn, bool folder, bool over);
int  lx_path_node(u64 upath, u32 wflags, lx_node_t **out, char canon[LX_PATH_MAX]);   /* what a program's path names, held (lx_sys_file.c) */

/* File locks (lx_lock.c). */
i64  lx_lock_fcntl(lx_file_t *fl, u32 oflags, u64 cmd, u64 up);
i64  lx_lock_flock(lx_file_t *fl, u64 op);
void lx_lock_drop(const void *owner, const lx_node_t *n);   /* a process or open file is done with n (NULL: with everything) */

/* Filesystems. */
lx_node_t *lx_fs_disk_root(void);          /* NULL without the CareOS-Linux disk */
#define LX_DEV_HOME 0x0811u
#define LX_DEV_DEV  0x0005u
#define LX_INO_PTMX 111u
#define LX_INO_PTS  1000u
lx_node_t *lx_fs_home_root(const char *name);   /* a writable folder of the disk; NULL when it takes no writes */
int  lx_home_swap(lx_node_t *dir, const char *on, const char *nn, const lx_node_t *was, i64 mtime);   /* on takes the name nn, if that still is `was`, unchanged and open nowhere */
int  lx_home_sync(void);                   /* all of it to the disk now */
u32  lx_home_shrink(void);                 /* memory is short: pages the disk has go; how many */
u64  lx_home_room(void);                   /* free blocks */
lx_node_t *lx_fs_apps_new(lx_node_t *root, lx_node_t *apps);   /* installed programs over the disk; both references are taken */
void lx_apps_tidy(void);
u64  lx_home_size(void);                   /* blocks of the whole disk */
lx_node_t *lx_fs_careos_root(void);        /* the CareOS VFS root */
bool lx_care_tick(bool desktop);           /* does what programs asked of CareOS's files; desktop: from the desktop's own loop. true: something to redraw */
lx_node_t *lx_fs_empty_dir(void);          /* an empty directory (root without a disk) */
bool lx_is_mountpoint(const char *canon);
int  lx_walk_at(const cred_t *c, const char *base, u64 base_dev, u64 base_ino, const char *path, u32 flags,
                lx_node_t **out, char canon[LX_PATH_MAX], char last[LX_NAME_MAX + 1]);
int  lx_vfs_mkfile_owned(const char *path, u32 mode, u32 uid, u32 gid, const void *data, u32 len);   /* the selftest's fixtures */
int  lx_vfs_mksock_owned(const char *path, u32 mode, u32 uid, u32 gid, lx_node_t **out);   /* a socket's name; out held */
int  lx_vfs_unlink_path(const char *path);
bool lx_mount_at(u32 i, char *path, u32 cap, u32 *dev);   /* mount i: its path and root's dev */
lx_node_t *lx_fs_dev_new(void);
lx_node_t *lx_fs_proc_new(void);
lx_node_t *lx_fs_sys_new(void);
lx_node_t *lx_fs_etc_new(lx_node_t *under);             /* the disk's /etc (held, may be NULL) with CareOS's files over it */
void lx_home_of(u32 uid, char *out, u32 cap);           /* /root, /home/<name> or /home/u<uid> */
#define LX_OSRELEASE "6.1.0-careos"
lx_node_t *lx_fs_tmp_new(u32 mode, u32 uid, u32 gid);   /* a fresh tmpfs: its root, held */
lx_node_t *lx_fs_tmp_file(u32 uid, u32 gid);           /* a file without a name (memfd_create), held */
/* Make directory path (its parent must exist) owned by uid:gid unless it exists. */
int  lx_vfs_mkdir_owned(const char *path, u32 mode, u32 uid, u32 gid);
void lx_vfs_init(void);                    /* builds the guest namespace (once) */
int  lx_synth_fd(lx_node_t *n, u32 pid);   /* /proc/<pid>/fd/<n>: n, else -1 */
#endif
