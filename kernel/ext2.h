#pragma once
#include "kernel.h"

#define EXT2_MAGIC        0xEF53u
#define EXT2_ROOT_INODE   2u
#define EXT2_S_IFREG      0x8000u
#define EXT2_S_IFDIR      0x4000u
#define EXT2_FT_REG_FILE  1
#define EXT2_FT_DIR       2
#define EXT2_VALID_FS     1u   /* s_state: cleanly unmounted */
#define EXT2_ERROR_FS     2u   /* s_state: errors detected   */
#define EXT2_DTIME_DELETED 0x5F000000u  /* deletion stamp; must exceed s_inodes_count or e2fsck reads it as an orphan-list link */

typedef struct {
    u32 s_inodes_count, s_blocks_count, s_r_blocks_count;
    u32 s_free_blocks_count, s_free_inodes_count, s_first_data_block;
    u32 s_log_block_size, s_log_frag_size;
    u32 s_blocks_per_group, s_frags_per_group, s_inodes_per_group;
    u32 s_mtime, s_wtime;
    u16 s_mnt_count, s_max_mnt_count, s_magic, s_state, s_errors;
    u16 s_minor_rev_level;
    u32 s_lastcheck, s_checkinterval, s_creator_os, s_rev_level;
    u16 s_def_resuid, s_def_resgid;
    u32 s_first_ino;
    u16 s_inode_size, s_block_group_nr;
    u32 s_feature_compat, s_feature_incompat, s_feature_ro_compat;
    u8  s_uuid[16], s_volume_name[16], s_last_mounted[64];
    u32 s_algo_bitmap;
    u8  _pad[820];
} __attribute__((packed)) ext2_superblock_t;

typedef struct {
    u32 bg_block_bitmap, bg_inode_bitmap, bg_inode_table;
    u16 bg_free_blocks_count, bg_free_inodes_count, bg_used_dirs_count, bg_pad;
    u8  bg_reserved[12];
} __attribute__((packed)) ext2_bgd_t;

typedef struct {
    u16 i_mode; u16 i_uid; u32 i_size;
    u32 i_atime, i_ctime, i_mtime, i_dtime;
    u16 i_gid, i_links_count; u32 i_blocks, i_flags, i_osd1;
    u32 i_block[15]; /* [0-11] direct, [12] single-indirect, [13] double, [14] triple */
    u32 i_generation, i_file_acl, i_dir_acl, i_faddr;
    u8  i_osd2[12];
} __attribute__((packed)) ext2_inode_t;

typedef struct {
    u32 de_inode; u16 de_rec_len; u8 de_name_len, de_file_type;
    char de_name[];
} __attribute__((packed)) ext2_dirent_t;

typedef struct {
    u32 inode;
    u8  file_type;
    char name[256];
} ext2_dirent_info_t;

/* Public API */
int  ext2_mount(void);
int  ext2_read_inode(u32 ino, ext2_inode_t *out);
int  ext2_read_data(const ext2_inode_t *ino, u32 off, void *buf, u32 len);
u32  ext2_lookup(u32 dir_ino, const char *name);
int  ext2_list_dir(u32 dir_ino, ext2_dirent_info_t *out, u32 max_entries, u32 *out_count);
u32  ext2_path_to_inode(const char *path);
int  ext2_write_data(u32 ino_num, u32 off, const void *buf, u32 len);
u32  ext2_create_file(u32 parent_ino, const char *name);
u32  ext2_mkdir(u32 parent_ino, const char *name);
u32  ext2_volume_id(void);                /* which file system this is; 0: none */
int  ext2_set_generation(u32 ino, u32 gen);
int  ext2_set_attrs(u32 ino, u32 mode_bits, u32 uid, u32 gid);
int  ext2_unlink(u32 parent_ino, const char *name);
bool ext2_space(u64 *total, u64 *free_bytes);   /* false when unmounted */
bool ext2_usage(u32 *used_pct);   /* used %, false when unmounted */

_Static_assert(sizeof(ext2_superblock_t) == 1024, "ext2 superblock must be 1024 bytes");
_Static_assert(sizeof(ext2_inode_t) == 128, "ext2 inode must be 128 bytes");

/* fs-recovery additions (kernel/ext2.c) */
int  ext2_link(u32 parent_ino, const char *name, u32 ino, u8 file_type);
int  ext2_rename(u32 old_parent, const char *old_name, u32 new_parent, const char *new_name);
int  ext2_rename_replace(u32 parent, const char *tmp_name, const char *name);   /* atomic swap */
u32  ext2_put_atomic(u32 parent, const char *name, const void *data, u32 len); /* new inode or 0 */
int  ext2_truncate(u32 ino, u32 new_size);
int  ext2_set_mtime(u32 ino, u32 t);
void ext2_forget(u32 bn);               /* somebody else wrote this block */
int  ext2_mount_hidden(const ext2_superblock_t *made);
int  ext2_reveal(void);
int  ext2_sync(void);
void ext2_abandon(void);
/* kernel/fs/mkfs.c: 1 there is more to do, 0 done, < 0 no (nothing of anybody's was touched) */
typedef struct { ext2_superblock_t sb; ext2_bgd_t *gd; u8 *buf; u32 ovh, itb, at, step; bool again; } mkfs_t;
int  mkfs_begin(mkfs_t *m, u32 sectors);
int  mkfs_step(mkfs_t *m);
void mkfs_end(mkfs_t *m);
u32  mkfs_percent(const mkfs_t *m);
void ext2_journal_init(void);           /* create/arm the metadata journal */
bool ext2_journal_active(void);
bool ext2_is_mounted(void);
bool ext2_was_clean(void);              /* previous session shut down cleanly? */
u16  ext2_prev_state(void);             /* s_state as found at mount */
int  ext2_mark_clean(void);             /* orderly shutdown: set VALID_FS */
void ext2_flag_error(bool on);          /* keep ERROR_FS set at shutdown */
void ext2_reload(void);                 /* re-read sb after fsck repairs */
