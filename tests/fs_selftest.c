/* tests/fs_selftest.c -- boot-time filesystem/recovery self-test.
 * Compiled only with -DCAREOS_FS_SELFTEST; logs PASS/FAIL lines to serial. It
 * exercises trash, restore points, config export/import, rm -r space reclaim,
 * and fsck detection+repair of deliberately corrupted metadata. */
#include "kernel.h"
#include "../kernel/ext2.h"
#include "../kernel/fsck.h"
#include "../kernel/recovery.h"

#ifdef CAREOS_FS_SELFTEST
static int fails, checks;
static char cap[4096]; static u32 capn;
static void capture(const char *s) { for (; *s && capn < sizeof(cap) - 1; s++) cap[capn++] = *s; cap[capn] = 0; }
static void T(bool ok, const char *what) {
    checks++; if (!ok) fails++;
    serial_write(ok ? "[fstest] PASS " : "[fstest] FAIL "); serial_write(what); serial_write("\n");
}
static void run(const char *line) {
    char buf[128]; char *argv[8]; int argc = 0;
    kstrncpy(buf, line, sizeof(buf) - 1); buf[sizeof(buf) - 1] = 0;
    for (char *p = buf; *p; ) { while (*p == ' ') p++; if (!*p) break; argv[argc++] = p; if (argc >= 8) break; while (*p && *p != ' ') p++; if (*p) *p++ = 0; }
    capn = 0; cap[0] = 0;
    serial_write("[fstest] $ "); serial_write(line); serial_write("\n");
    recovery_command(argc, argv, capture);
    serial_write(cap);
}
static bool has(const char *needle) {
    u32 nl = (u32)kstrlen(needle);
    for (u32 i = 0; i + nl <= capn; i++) if (!kstrncmp(cap + i, needle, nl)) return true;
    return false;
}
static bool file_is(const char *path, const char *want) {
    fs_node_t *f = vfs_resolve_path(path);
    if (!f || f->type != FS_FILE) return false;
    char b[128]; int n = vfs_read(f, b, sizeof(b) - 1);
    if (n < 0) return false; b[n] = 0;
    return !kstrcmp(b, want);
}
static void mkf(fs_node_t *d, const char *n, const char *c) { fs_node_t *f = vfs_mkfile(d, n); if (f) vfs_write(f, c, (u32)kstrlen(c)); }

void fs_selftest(void) {
    serial_write("[fstest] begin\n");
    if (!ext2_is_mounted()) { serial_write("[fstest] SKIP no ext2\n"); return; }
    if (ext2_path_to_inode("/home/guest")) {
        serial_write("[fstest] second boot: state from first run\n");
        T(recovery_mode_active(), "recovery mode active on boot 2");
        T(settings_get()->theme == 0 && settings_get()->mouse_sensitivity == 100, "recovery mode reset settings");
        T(ext2_path_to_inode("/home/.recovery") == 0, "recovery flag consumed");
        T(!ext2_was_clean(), "boot 2 saw the unclean shutdown");
        run("fsck");
        T(has("CLEAN"), "fsck clean after recovery-mode repair");
        return;
    }
    fs_node_t *home = vfs_resolve_path("/home");
    fs_node_t *g = vfs_mkdir(home, "guest");
    T(g != NULL, "create /home/guest");
    if (!g) return;
    fs_node_t *sub = vfs_mkdir(g, "docs");
    mkf(g, "a.txt", "alpha"); mkf(sub, "b.txt", "bravo");

    run("fsck");
    T(has("CLEAN"), "fsck clean on fresh tree");

    /* trash */
    u64 tot, free0, free1;
    ext2_space(&tot, &free0);
    run("rm-test");   /* no such command: must be ignored */
    fs_node_t *a = vfs_resolve_path("/home/guest/a.txt");
    T(trash_put(a) == 0, "trash_put a.txt");
    T(vfs_resolve_path("/home/guest/a.txt") == NULL, "a.txt gone from home");
    run("trash list");
    T(has("a.txt"), "trash list shows a.txt");
    run("trash restore a.txt");
    T(file_is("/home/guest/a.txt", "alpha"), "restore puts a.txt back with content");
    fs_node_t *d = vfs_resolve_path("/home/guest/docs");
    T(trash_put(d) == 0, "trash a directory");
    T(vfs_resolve_path("/home/guest/.Trash/docs/b.txt") != NULL, "dir contents moved intact");
    T(trash_empty("/home/guest") >= 1, "trash empty");
    T(vfs_resolve_path("/home/guest/.Trash/docs") == NULL, "trash is empty");
    ext2_space(&tot, &free1);
    run("fsck");
    T(has("CLEAN"), "fsck clean after trash empty (no orphans)");
    sub = vfs_mkdir(g, "docs"); mkf(sub, "b.txt", "bravo");

    /* restore points + config */
    settings_set_theme(1); settings_set_mouse_sensitivity(140);
    run("backup create first");
    T(has("created rp-0001"), "backup create");
    run("backup list");
    T(has("rp-0001") && has("first"), "backup list");
    mkf(g, "a.txt", "CHANGED-LONGER-TEXT"); vfs_delete(vfs_resolve_path("/home/guest/docs/b.txt"));
    settings_set_theme(0); settings_set_mouse_sensitivity(100);
    run("restore rp-0001");
    T(has("restored"), "restore command ran");
    T(file_is("/home/guest/a.txt", "alpha"), "restore reverted modified file (and truncated tail)");
    T(file_is("/home/guest/docs/b.txt", "bravo"), "restore recreated deleted file");
    T(settings_get()->theme == 1 && settings_get()->mouse_sensitivity == 140, "restore reapplied settings");
    run("backup delete rp-0001");
    T(has("deleted"), "backup delete");

    run("config export /home/guest/cfg.txt");
    T(has("exported"), "config export");
    settings_set_theme(0); settings_set_accent(2);
    run("config import /home/guest/cfg.txt");
    T(has("imported") && settings_get()->theme == 1, "config import restores theme");
    mkf(g, "bad.txt", "hello");
    run("config import /home/guest/bad.txt");
    T(has("not a CareOS config"), "config import rejects foreign file");

    /* fsck: corrupt metadata behind the filesystem's back, then repair */
    ext2_inode_t in; u32 ino = ext2_path_to_inode("/home/guest/a.txt");
    ext2_read_inode(ino, &in);
    u8 sec[1024];
    ata_read_sectors(2, 2, sec);
    ext2_superblock_t *sb = (ext2_superblock_t*)sec;
    u32 bs = 1024u << sb->s_log_block_size, spb = bs / 512;
    u32 gdt_blk = bs == 1024 ? 2 : 1;
    u8 *blk = (u8*)kmalloc(bs);
    ata_read_sectors(gdt_blk * spb, (u8)spb, blk);
    ext2_bgd_t bgd = *(ext2_bgd_t*)blk;
    u32 first = in.i_block[0], gstart = sb->s_first_data_block;
    ata_read_sectors(bgd.bg_block_bitmap * spb, (u8)spb, blk);
    u32 bit = first - gstart;
    blk[bit / 8] &= (u8)~(1u << (bit % 8));                 /* block in use, marked free */
    ata_write_sectors(bgd.bg_block_bitmap * spb, (u8)spb, blk);
    /* wrong link count */
    u32 isz = sb->s_rev_level ? sb->s_inode_size : 128, idx = (ino - 1) % sb->s_inodes_per_group;
    u32 byte = idx * isz, itb = bgd.bg_inode_table + byte / bs;
    ata_read_sectors(itb * spb, (u8)spb, blk);
    ((ext2_inode_t*)(blk + byte % bs))->i_links_count = 7;
    ata_write_sectors(itb * spb, (u8)spb, blk);
    kfree(blk);
    ext2_reload();
    run("fsck");
    T(has("PROBLEMS"), "fsck read-only detects corruption");
    fsck_report_t rep;
    int rc = fsck_run(FSCK_REPAIR, NULL, &rep);
    T(rep.errors_found >= 2 && rc == 0, "fsck repair fixes all problems");
    run("fsck");
    T(has("CLEAN"), "fsck clean after repair");
    T(file_is("/home/guest/a.txt", "alpha"), "data survived repair");

    run("recovery status");
    T(has("journal:"), "recovery status");
    ext2_mark_clean();
    u8 sec2[1024]; ata_read_sectors(2, 2, sec2);
    T((((ext2_superblock_t*)sec2)->s_state & EXT2_VALID_FS) != 0, "mark_clean sets VALID_FS");

    /* leave the volume looking like a power cut, and schedule recovery mode for boot 2 */
    run("recovery enter");
    T(has("next boot"), "recovery enter schedules recovery mode");
    ata_read_sectors(2, 2, sec2);
    ((ext2_superblock_t*)sec2)->s_state &= (u16)~EXT2_VALID_FS;
    ata_write_sectors(2, 2, sec2);
    settings_set_theme(1); settings_set_mouse_sensitivity(150);   /* recovery mode must reset these */
    serial_write("[fstest] done: ");
    char n[12]; kutoa((u32)(checks - fails), n, 10); serial_write(n); serial_write("/");
    kutoa((u32)checks, n, 10); serial_write(n); serial_write(fails ? " FAILED\n" : " ALL PASS\n");
}
#else
void fs_selftest(void) {}
#endif
