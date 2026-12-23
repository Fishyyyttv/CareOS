/* CareOS kernel/linux/lx_dl.h -- what Linux programs download shows in CareOS's Downloads.
 *
 * A task looks through ~/Downloads of the person at the desktop. A file that
 * is finished (nobody has it open, not a .part) is read here, put into CareOS's
 * folder by the desktop's own loop (gui/wl/wl_downloads.c), and then replaced by
 * a link to it, so there is one file, seen from both sides. A file CareOS has no
 * room for (over 16 MB, a full folder) stays where it is, and that is said once. */
#ifndef CAREOS_LX_DL_H
#define CAREOS_LX_DL_H
#include "kernel.h"

enum { LX_DL_FILE, LX_DL_BIG };                           /* a file to take in; one too large for CareOS */
/* A program is about to save a file as `name` into the CareOS folder dir: it is
 * told to write to `path` (at least 128 bytes), and what it wrote is put there. */
bool lx_dl_save(u32 uid, const char *dir, const char *name, char *path, u32 cap);
typedef struct { u32 kind, uid, size; bool again;         /* saved once more: no news */
                 bool old;           /* from before this start: that it does not fit was said then */
                 const u8 *data; char name[256];
                 char to[FS_PATH_MAX]; } lx_dl_t;     /* the CareOS folder it was saved into; empty: Downloads */
const lx_dl_t *lx_dl_waiting(void);                       /* NULL: nothing now */
/* as: the name it has in CareOS now, NULL when it could not be taken in.
 * lasts: it is on CareOS's disk, so the Linux one may go. */
void lx_dl_done(const char *as, bool lasts);
void lx_dl_start(void);
bool lx_crash_news(const char **who, const char **text, u32 *n);   /* a program crashed (lx_crash.c): for the desktop to keep and tell, then: */
void lx_crash_told(void);
u32  lx_oom_count(void);                                  /* how often a program was ended because memory ran out (lx_proc.c) */
bool lx_home_broken(void);                                /* the disk failed: home folders can only be read now */
#endif
