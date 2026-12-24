/* apps/fileops.h -- copy / move / delete of whole folders, a few steps at a
 * time (pure; host-tested in tests/host/test_fileops.c).
 *
 * The desktop runs on one loop, so a job never runs to completion in one
 * call: fo_step() does at most `budget` bytes of work (an item counts as a
 * small amount) and returns, and the caller calls it again next frame. The
 * job reads the file system through a small table of functions (fo_fs_t), so
 * the same state machine runs against the real VFS and against a mock.
 *
 * Copy:   sources are copied into `dest`, folders recursively; a name that
 *         is taken becomes "name copy", "name copy 2", ... (before the dot).
 * Move:   a move inside one store is a rename (instant). Across stores
 *         (memory <-> disk) it is a copy, then the sources are deleted.
 * Delete: deepest items first, one per step, so a big tree never stalls.
 * Cancel: stops at the next step; a half-written file is removed. What was
 *         already copied stays (and is reported in items_done).
 * Moves record where each item came from so the caller can offer Undo. */
#ifndef CAREOS_FILEOPS_H
#define CAREOS_FILEOPS_H
#include "pure.h"

typedef void *fo_node;

typedef struct {
    bool        (*is_dir)(fo_node n);
    u32         (*count)(fo_node dir);                 /* children */
    fo_node     (*child)(fo_node dir, u32 i);
    const char *(*name)(fo_node n);
    u32         (*size)(fo_node n);                    /* file bytes */
    fo_node     (*parent)(fo_node n);
    fo_node     (*find)(fo_node dir, const char *name);
    fo_node     (*mkdir)(fo_node dir, const char *name);
    fo_node     (*mkfile)(fo_node dir, const char *name);
    int         (*read)(fo_node f, u32 off, void *buf, u32 len);         /* bytes or <0 */
    int         (*write)(fo_node f, u32 off, const void *buf, u32 len);  /* bytes or <0 */
    int         (*remove)(fo_node n);                  /* a file or an EMPTY folder; 0 ok */
    int         (*move)(fo_node n, fo_node dir, const char *name);  /* 0 ok, <0 refused */
    bool        (*same_store)(fo_node a, fo_node b);
    bool        (*valid)(fo_node n);                   /* still exists (may be NULL) */
    void        (*flush)(fo_node dir);                 /* once at the end (may be NULL) */
} fo_fs_t;

enum { FO_COPY = 1, FO_MOVE, FO_DELETE };
enum { FO_RUNNING = 0, FO_DONE, FO_FAILED, FO_CANCELLED };

#define FO_MAXSRC  4096            /* what a folder holds (FS_DIR_MAX) */
#define FO_DEPTH   24
#define FO_NAME    64
#define FO_BUF     (64u * 1024u)
#define FO_ITEM_COST 4096u          /* budget charged for creating / deleting one item */

typedef struct { fo_node src, dst; u32 idx; } fo_frame_t;

typedef struct {
    const fo_fs_t *fs;
    u8      op, state, phase;
    fo_node src[FO_MAXSRC]; u32 nsrc, cur;
    fo_node dest;
    fo_frame_t st[FO_DEPTH]; u32 depth;
    fo_node cf_src, cf_dst; u32 cf_off, cf_size;      /* the file being copied */
    u64     bytes_total, bytes_done;
    u32     items_total, items_done;
    bool    cancel;
    char    msg[80];                                  /* why it failed */
    char    current[FO_NAME];                         /* the item being worked on */
    /* Undo for moves done by rename: the item and where it came from. */
    fo_node moved[FO_MAXSRC]; fo_node from[FO_MAXSRC]; char from_name[FO_MAXSRC][FO_NAME]; u32 nmoved;
    u8     *buf;
} fo_job_t;

/* Set up a job; false (with j->msg) if it cannot start (copy into itself,
 * nothing to do, too deep). The sources must all be valid nodes. */
bool fo_begin(fo_job_t *j, const fo_fs_t *fs, u8 op, fo_node *src, u32 nsrc, fo_node dest);
/* Do up to `budget` bytes of work; returns FO_RUNNING until the job ends. */
int  fo_step(fo_job_t *j, u32 budget);
void fo_cancel(fo_job_t *j);
void fo_end(fo_job_t *j);                             /* frees the buffer */
/* 0..100 by bytes (items when there are no bytes). */
u32  fo_percent(const fo_job_t *j);

/* "name.txt" -> "name copy.txt", n>=2 -> "name copy 2.txt". Folders and
 * names whose only dot leads (".profile") get the suffix at the end. */
void fo_copy_name(const char *name, bool is_dir, u32 n, char *out, u32 max);
/* First name from fo_copy_name not present in dir (n = 0 means "name"). */
bool fo_free_name(const fo_fs_t *fs, fo_node dir, const char *name, bool is_dir, bool copy_first, char *out, u32 max);

#endif
