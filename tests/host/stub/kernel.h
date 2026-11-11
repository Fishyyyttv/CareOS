/* Minimal host stub of kernel.h so kernel/cred.c can be unit-tested. */
#ifndef KERNEL_H
#define KERNEL_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;
#define MAX_TASKS 16
typedef enum { FS_FILE, FS_DIR } fs_node_type_t;
typedef struct fs_node { fs_node_type_t type; struct fs_node *parent; u32 permissions, inode_num, uid, gid; } fs_node_t;
#include "../../../include/cred.h"
#define kmemset memset
#define kstrlen strlen
#define kstrcpy strcpy
#define kstrncmp strncmp
typedef struct { u32 id; } task_t;
u64 task_current_cr3(void); task_t *task_current(void);
bool user_is_admin(u32 uid); u32 user_current_uid(void);
void serial_write(const char *s);
int ext2_set_attrs(u32 ino, u32 mode, u32 uid, u32 gid);
#endif
