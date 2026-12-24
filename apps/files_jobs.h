/* apps/files_jobs.h -- Files' background work, shared by every Files window:
 * the copy / move / delete queue (apps/fileops.c on the VFS), Trash with
 * Undo, a multi-item file clipboard, and the folder search. */
#ifndef CAREOS_FILES_JOBS_H
#define CAREOS_FILES_JOBS_H
#include "kernel.h"
#include "fileops.h"

/* kernel/vfs.c additions */
int  vfs_write_at(fs_node_t *f, u32 off, const char *data, u32 len);
void vfs_flush_hint(fs_node_t *node);
bool vfs_node_times(fs_node_t *node, u32 *mtime, u32 *ctime);

/* A node pointer that still names a live node (slots are recycled). */
bool fnode_valid(fs_node_t *n);

/* Queue a job; it runs a few milliseconds per frame. False if refused
 * (message already shown). */
bool fjob_start(u8 op, fs_node_t **src, u32 n, fs_node_t *dest);
bool fjob_tick(void);                 /* once per frame; true while busy */
void fjob_cancel(void);
typedef struct {
    bool active; u8 op; u32 pct, items_done, items_total, queued;
    u64 bytes_done, bytes_total; char current[64];
} fjob_view_t;
bool fjob_view(fjob_view_t *v);
u32  files_gen(void);                 /* bumps on every change made through here */
void files_touch(void);

/* Delete = move to Trash (with Undo on the toast). Items already in the
 * Trash, or that cannot be trashed, need `permanent` (asked first by the
 * caller); those run as a delete job. Returns items handled. */
u32  ftrash_put(fs_node_t **src, u32 n);
bool ftrash_restore(const char *trash_name);       /* name inside ~/.Trash */
bool ftrash_origin(const char *trash_name, char *out, u32 max);   /* where it came from */
void ftrash_empty(void);
bool fundo_available(void);
void fundo_run(void);                 /* the last move or trash, put back */

/* File clipboard with several items (the system clipboard holds the first). */
void fclip_set(fs_node_t **n, u32 cnt, bool cut);
u32  fclip_get(char (*paths)[FS_PATH_MAX], u32 max, bool *cut);
void fclip_paste(fs_node_t *dest);

/* Search below a folder: names, and the text of files that look like text. */
#define FS_HITS 80
#define FS_QUEUE 2048
typedef struct { char path[FS_PATH_MAX]; char snip[72]; bool dir, content; } fsearch_hit_t;
typedef struct {
    char q[40]; bool running, done, cancelled;
    fs_node_t *queue[FS_QUEUE]; u32 qh, qt;   /* folders still to look in */
    u32 files, nhits; bool more;
    fsearch_hit_t hit[FS_HITS];
} fsearch_t;
void fsearch_begin(fsearch_t *s, fs_node_t *root, const char *q);
bool fsearch_step(fsearch_t *s, u32 budget_bytes);   /* true while running */

#endif
