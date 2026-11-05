/* CareOS -- kernel/store.c -- the app store's catalog and install memory.
 *
 * Catalog: every .care file in store/ is embedded in the OS image as one bundle
 * (see the Makefile) and written to /system/store/<name>.care at boot, where the
 * Packages app finds it like any other package file.
 *
 * Install memory: /apps and the package registry live in memory, so without this
 * every install would vanish at reboot. Each user's ~/.store lists the package
 * files they installed ("name path" per line); store_restore() installs them
 * again when the desktop comes up. */
#include "kernel.h"
#include "store_list.h"

extern u8 _binary_store_catalog_bundle_start[];
extern u8 _binary_store_catalog_bundle_end[];

#define STORE_DIR_NAME "store"
#define LIST_CAP       4096u

void store_seed(void) {
    const char *b = (const char *)_binary_store_catalog_bundle_start;
    u32 n = (u32)(uintptr_t)(_binary_store_catalog_bundle_end - _binary_store_catalog_bundle_start);
    fs_node_t *sys = vfs_find(vfs_root(), "system");
    if (!sys) sys = vfs_mkdir(vfs_root(), "system");
    fs_node_t *dir = sys ? vfs_find(sys, STORE_DIR_NAME) : 0;
    if (sys && !dir) dir = vfs_mkdir(sys, STORE_DIR_NAME);
    if (!dir) { serial_write("[store] no /system/store\n"); return; }

    u32 pos = 0, start, len, count = 0;
    char name[STORE_NAME_MAX], file[STORE_NAME_MAX + 8];
    while (store_bundle_next(b, n, &pos, &start, &len, name, sizeof name)) {
        kstrcpy(file, name); kstrcat(file, ".care");
        fs_node_t *f = vfs_find(dir, file);
        if (!f) f = vfs_mkfile(dir, file);
        if (f && vfs_write(f, b + start, len) >= 0) count++;
    }
    char num[12]; kutoa(count, num, 10);
    serial_write("[store] catalog ready: "); serial_write(num); serial_write(" packages\n");
}

/* ~/.store of the signed-in user, or NULL (no user yet, or no home folder). */
static fs_node_t *list_node(bool create) {
    const char *u = user_current_name();
    if (!u || !u[0]) return 0;
    char home[64]; ksprintf(home, "/home/%s", u);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) return 0;
    fs_node_t *f = vfs_find(h, ".store");
    return f ? f : (create ? vfs_mkfile(h, ".store") : 0);
}

void store_remember(const char *name, const char *path) {
    fs_node_t *f = list_node(true);
    if (!f) {                                        /* guests and anyone without a home folder: installs last until reboot */
        serial_write("[store] no home folder: install not remembered across reboots\n");
        return;
    }
    char buf[LIST_CAP]; u32 len = f->size < LIST_CAP ? f->size : 0;
    if (len) kmemcpy(buf, vfs_file_str(f), len);
    u32 nl = store_list_set(buf, len, sizeof buf, name, path);
    if (nl) vfs_write(f, buf, nl);
}

void store_forget(const char *name) {
    fs_node_t *f = list_node(false);
    if (!f || !f->size || f->size >= LIST_CAP) return;
    char buf[LIST_CAP]; u32 len = f->size;
    kmemcpy(buf, vfs_file_str(f), len);
    u32 nl = store_list_drop(buf, len, name);
    if (nl != len) vfs_write(f, buf, nl);
}

void store_restore(void) {
    fs_node_t *f = list_node(false);
    if (!f || !f->size || f->size >= LIST_CAP) return;
    char buf[LIST_CAP]; u32 len = f->size;
    kmemcpy(buf, vfs_file_str(f), len);              /* carepkg_install() rewrites ~/.store as we go */
    u32 pos = 0, done = 0;
    char name[STORE_NAME_MAX], path[STORE_PATH_MAX];
    while (store_list_next(buf, len, &pos, name, sizeof name, path, sizeof path)) {
        if (carepkg_is_installed(name) || !vfs_resolve_path(path)) continue;
        if (carepkg_install(path) == 0) done++;
    }
    char num[12]; kutoa(done, num, 10);
    serial_write("[store] restored "); serial_write(num); serial_write(" installed packages\n");
}
