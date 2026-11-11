/* kernel/recovery.h -- Trash, restore points, config export/import, recovery mode. */
#ifndef CAREOS_RECOVERY_H
#define CAREOS_RECOVERY_H
#include "kernel.h"

typedef void (*rec_out_fn)(const char *text);   /* text may hold newlines */

/* Boot hooks. early: after ext2 mount, before the VFS bridges /home -- decides
 * on recovery mode (kernel command line "recovery", /home/.recovery flag, or an
 * unclean previous shutdown) and runs fsck. late: after settings_init(). */
void recovery_boot_early(u64 mbi_addr);
void recovery_boot_late(void);
bool recovery_mode_active(void);
void recovery_post_boot_notice(void);   /* desktop is up: tell the user what happened */

/* Shell/terminal front end. Returns true when argv[0] was one of:
 * fsck trash backup restore config recovery */
bool recovery_command(int argc, char **argv, rec_out_fn out);

/* Trash. */
int  trash_put(fs_node_t *node);              /* 0 ok; moves into <home>/.Trash */
bool trash_is_inside(fs_node_t *node);        /* node lives in a .Trash folder   */
int  trash_restore(const char *home, const char *name, char *where, u32 where_max);
int  trash_empty(const char *home);           /* returns items removed or <0     */
u32  trash_count(const char *home);

/* Recursive on-disk removal (ext2_unlink alone orphans a directory's children). */
int  rec_rm_tree(u32 parent_ino, const char *name);

/* Config export/import (text "key=value"). */
int  config_export(const char *path);
int  config_import(const char *path, u32 *applied);
void config_reset_defaults(void);

#endif
