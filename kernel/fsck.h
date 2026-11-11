/* kernel/fsck.h -- ext2 consistency checker / repairer (kernel/fsck.c). */
#ifndef CAREOS_FSCK_H
#define CAREOS_FSCK_H
#include "kernel.h"

#define FSCK_REPAIR   1u   /* fix what can be fixed (default is read-only check) */

typedef struct {
    u32 errors_found;      /* problems seen by the first scan                    */
    u32 errors_fixed;      /* problems repaired (repair mode)                    */
    u32 errors_remaining;  /* problems still present after the final scan        */
    u32 inodes_used, dirs, files;
    u32 blocks_used;
    u32 orphans;           /* unreferenced inodes reconnected or freed           */
    u32 scans;
    bool fatal;            /* could not even read a sane superblock/root         */
} fsck_report_t;

/* One output line (no trailing newline) per call; may be NULL. */
typedef void (*fsck_out_fn)(const char *line);

/* 0 = clean (or fully repaired), 1 = problems remain, -1 = fatal/unreadable.
 * Safe on a live volume only when nothing else is writing: run it at boot, in
 * recovery mode, or read-only (flags == 0) from the shell. */
int fsck_run(u32 flags, fsck_out_fn out, fsck_report_t *rep);

#endif
