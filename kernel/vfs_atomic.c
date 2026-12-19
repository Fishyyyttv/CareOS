/* kernel/vfs_atomic.c -- crash-safe whole-file writes.
 *
 * vfs_write() rewrites a file in place: it truncates, then writes. A crash or
 * power cut between the two leaves an empty or half-written file, which for a
 * preference file or a note means the user's data is gone. vfs_write_atomic()
 * writes the new bytes to a sibling "<name>.tmp~" and swaps it in with one
 * journaled directory update (ext2_rename_replace), so after any crash the
 * file holds either the old contents or the new ones.
 *
 * Files that only live in memory (no ext2 disk; /home kept by homefs) have no
 * torn-write window to close, so they take the plain path. */
#include "kernel.h"
#include "ext2.h"
#include "klog.h"

int vfs_write_atomic(fs_node_t *f, const char *data, u32 len) {
    if (!f || f->type != FS_FILE || !data) return -1;
    fs_node_t *p = f->parent;
    if (f->inode_num == 0 || !p || p->inode_num == 0) return vfs_write(f, data, len);
    if (!vfs_enforce(f, ACC_W)) return -13;
    if (len > FS_FILE_MAX_BYTES) len = FS_FILE_MAX_BYTES;

    char tmp[FS_NAME_MAX + 8];
    kstrncpy(tmp, f->name, FS_NAME_MAX - 1);
    tmp[FS_NAME_MAX - 1] = '\0';
    kstrcat(tmp, ".tmp~");
    /* A stale temp from an interrupted save: drop it (and any cached node). */
    fs_node_t *stale = vfs_find(p, tmp);
    if (stale) vfs_delete(stale);
    else if (ext2_lookup(p->inode_num, tmp)) ext2_unlink(p->inode_num, tmp);

    u32 ino = ext2_create_file(p->inode_num, tmp);
    bool ok = ino != 0;
    if (ok && len && ext2_write_data(ino, 0, data, len) != (int)len) ok = false;
    if (ok) ext2_set_attrs(ino, f->permissions, f->uid, f->gid);
    if (ok && ext2_rename_replace(p->inode_num, tmp, f->name) != 0) ok = false;
    if (!ok) {
        if (ino) ext2_unlink(p->inode_num, tmp);
        /* Out of space for a second copy, most likely. Saving in place is
         * still better than not saving at all. */
        klog(KLOG_WARNING, "vfs", "atomic save of %s failed; writing in place", f->name);
        return vfs_write(f, data, len);
    }
    f->inode_num = ino;
    vfs_touch();
    if (vfs_file_reserve(f, len) != 0) { f->size = 0; return (int)len; }
    if (len) kmemcpy(f->data, data, len);
    f->data[len] = '\0';
    f->size = len;
    return (int)len;
}

/* ~/<name>, created when missing, written atomically. */
int home_file_write_atomic(const char *name, const char *data, u32 len) {
    fs_node_t *f = carehub_home_file(name, true);
    if (!f) return -1;
    return vfs_write_atomic(f, data, len);
}
