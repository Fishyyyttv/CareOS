/* =============================================================================
 * CareOS - kernel/vfs.c
 * In-memory VFS with persisted /home subtree on ATA disk.
 * ============================================================================= */
#include "kernel.h"
#include "ext2.h"
#include "recovery.h"

#define CHUNK 256u
static fs_node_t *s_chunk[FS_MAX_NODES / CHUNK];              /* they stay where they are: the whole system points at nodes */
static u32       s_chunks;
static fs_node_t *s_free;                                     /* through parent */
static u32       node_count = 0;                              /* in use */
static fs_node_t *fs_root_node = NULL;

#define HOMEFS_MAGIC   0x43484F4Du /* CHOM */
#define HOMEFS_VERSION 1u

typedef struct __attribute__((packed)) {
    u32 magic;
    u32 version;
    u32 used;
    u32 checksum;
    u32 entries;
} homefs_hdr_t;

typedef struct __attribute__((packed)) {
    u8  type;
    u16 path_len;
    u16 data_len;
} homefs_entry_hdr_t;

static u8   home_io[CAREOS_DISK_HOMEFS_SECTORS * 512u];
static bool home_storage_ready = false;
static bool home_loading = false;
static bool ext2_home_ready = false;

/* -- Node allocation -------------------------------------------------------- */
static u32 s_ids;
u32 fp_unix(u32 y, u32 mo, u32 d, u32 h, u32 mi, u32 s);
u32 vfs_now(void) {
    static u32 s_base;                                       /* when timer_ms() was 0; the clock chip is slow to ask */
    if (!s_base) { rtc_time_t t; rtc_read(&t); u32 n = fp_unix(t.year, t.month, t.day, t.hour, t.minute, t.second), up = timer_ms() / 1000u; if (n > up) s_base = n - up; }
    return s_base + timer_ms() / 1000u;
}
static fs_node_t *fresh(fs_node_t *n) {
    kmemset(n, 0, sizeof(fs_node_t));
    if (!++s_ids) s_ids = 1;
    n->id = s_ids; n->permissions = 0755; n->mtime = vfs_now();
    return n;
}
u32 vfs_nodes_free(void) { return FS_MAX_NODES - node_count; }
static fs_node_t *alloc_node(void) {
    if (!s_free) {
        if (s_chunks == FS_MAX_NODES / CHUNK) return NULL;
        fs_node_t *c = (fs_node_t *)kmalloc(CHUNK * sizeof(fs_node_t));
        if (!c) return NULL;
        kmemset(c, 0, CHUNK * sizeof(fs_node_t));
        s_chunk[s_chunks++] = c;
        for (u32 i = CHUNK; i-- > 0;) { c[i].parent = s_free; s_free = &c[i]; }
    }
    fs_node_t *n = s_free;
    s_free = n->parent; node_count++;
    return fresh(n);
}
static void free_node(fs_node_t *n) {                         /* whoever remembers it sees that its id is another */
    if (n->children) kfree(n->children);
    kmemset(n, 0, sizeof *n);
    n->parent = s_free; s_free = n; node_count--;
}
#ifdef HOST_SIM
static inline u64 irqs_off(void) { return 0; }
static inline void irqs_back(u64 f) { (void)f; }
#else
static inline u64 irqs_off(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irqs_back(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }
#endif

static void add_child(fs_node_t *parent, fs_node_t *child);

/* -- File data storage ------------------------------------------------------
 * File contents live on the kernel heap, allocated on first write. A node with
 * data_owned == false borrows memory it must never free (e.g. the DOOM WAD
 * embedded in .data by the Makefile). */

void vfs_file_release(fs_node_t *f) {
    if (!f) return;
    if (f->data && f->data_owned) kfree(f->data);
    f->data = NULL;
    f->capacity = 0;
    f->data_owned = false;
    f->size = 0;
}

int vfs_file_reserve(fs_node_t *f, u32 bytes) {
    if (!f) return -1;
    if (bytes > FS_FILE_MAX_BYTES) return -1;

    /* +1 so callers can always NUL-terminate at [size]. */
    u32 need = bytes + 1u;
    if (f->data && f->data_owned && f->capacity >= need) return 0;

    u32 cap = f->capacity ? f->capacity : 64u;
    while (cap < need) {
        if (cap > FS_FILE_MAX_BYTES / 2u) { cap = need; break; }
        cap *= 2u;
    }

    char *buf = (char *)kmalloc(cap);
    if (!buf) return -1;
    kmemset(buf, 0, cap);

    /* Carry forward existing content, whether it was owned or borrowed. */
    if (f->data && f->size) {
        u32 keep = f->size < bytes ? f->size : bytes;
        kmemcpy(buf, f->data, keep);
    }
    if (f->data && f->data_owned) kfree(f->data);

    f->data = buf;
    f->capacity = cap;
    f->data_owned = true;
    return 0;
}

/* The file's content, from the disk. Linux programs read data with interrupts off: it is there whole, or not. */
static bool read_in(fs_node_t *f) {
    ext2_inode_t ino;
    if (ext2_read_inode(f->inode_num, &ino) != 0) return false;
    u32 n = ino.i_size > FS_FILE_MAX_BYTES ? FS_FILE_MAX_BYTES : ino.i_size;
    char *b = (char *)kmalloc(n + 1u);
    if (!b) return false;
    if (n && ext2_read_data(&ino, 0, b, n) != (int)n) { kfree(b); return false; }
    b[n] = 0;
    u64 fl = irqs_off();
    char *old = f->data_owned ? f->data : NULL;
    f->data = b; f->capacity = n + 1u; f->data_owned = true; f->size = n;
    irqs_back(fl);
    if (old) kfree(old);
    return true;
}
bool vfs_load(fs_node_t *f) {
    if (!f || f->type != FS_FILE) return false;
    f->used = timer_ms();
    return f->data || !f->size || !f->inode_num || read_in(f);
}
/* The first bytes only, without keeping the file: how many. */
u32 vfs_peek(const fs_node_t *f, void *buf, u32 n) {
    if (!f || f->type != FS_FILE || !f->size) return 0;
    if (n > f->size) n = f->size;
    if (f->data) { kmemcpy(buf, f->data, n); return n; }
    ext2_inode_t in;
    int r = f->inode_num && ext2_read_inode(f->inode_num, &in) == 0 ? ext2_read_data(&in, 0, buf, n) : -1;
    return r > 0 ? (u32)r : 0;
}
#define IDLE_MS 15000u
void vfs_idle(void) {
    static u32 s_last;
    u32 now = timer_ms();
    if (now - s_last < 2000) return;
    s_last = now;
    for (u32 c = 0; c < s_chunks; c++) for (u32 i = 0; i < CHUNK; i++) {
        fs_node_t *f = &s_chunk[c][i];
        if (!f->id || f->type != FS_FILE || !f->inode_num || !f->data || !f->data_owned || now - f->used < IDLE_MS) continue;
        u64 fl = irqs_off(); char *d = f->data; f->data = NULL; f->capacity = 0; f->data_owned = false; irqs_back(fl);
        kfree(d);
    }
}

const char *vfs_file_str(fs_node_t *f) {
    vfs_load(f);
    return (f && f->data) ? f->data : "";
}

/* -- Public API ------------------------------------------------------------- */
fs_node_t *vfs_root(void) { return fs_root_node; }

/* Counts everything that may have changed a file or a folder. */
static volatile u32 s_changes;
u32  vfs_changes(void) { return s_changes; }
void vfs_touch(void) { s_changes++; }

static fs_node_t *find_cached_child(fs_node_t *dir, const char *name) {
    if (!dir || dir->type != FS_DIR) return NULL;
    for (u32 i = 0; i < dir->child_count; i++)
        if (kstrcmp(dir->children[i]->name, name) == 0)
            return dir->children[i];
    return NULL;
}

bool vfs_dir_full(const fs_node_t *d) { return d->child_count >= FS_DIR_MAX; }
/* A place for one more. The list may be read with interrupts off meanwhile. */
static bool room_in(fs_node_t *d) {
    if (d->child_count < d->child_cap) return true;
    if (vfs_dir_full(d)) return false;
    u32 cap = d->child_cap ? d->child_cap * 2u : 8u;
    fs_node_t **c = (fs_node_t **)kmalloc(cap * sizeof *c), **old = d->children;
    if (!c) return false;
    if (d->child_count) kmemcpy(c, old, d->child_count * sizeof *c);
    u64 fl = irqs_off(); d->children = c; d->child_cap = cap; irqs_back(fl);
    if (old) kfree(old);
    return true;
}

static fs_node_t *vfs_ext2_cache_child(fs_node_t *parent, u32 inode_num,
                                       u8 file_type, const char *name) {
    fs_node_t *child = find_cached_child(parent, name);
    if (child) return child;

    ext2_inode_t ino;
    if (ext2_read_inode(inode_num, &ino) != 0) return NULL;

    child = room_in(parent) ? alloc_node() : NULL;
    if (!child) return NULL;

    kstrncpy(child->name, name, FS_NAME_MAX - 1);
    child->name[FS_NAME_MAX - 1] = '\0';
    child->inode_num = inode_num;
    child->size = ino.i_size;
    child->mtime = ino.i_mtime;

    if (file_type == EXT2_FT_DIR || (ino.i_mode & 0xF000u) == EXT2_S_IFDIR) {
        child->type = FS_DIR;
        child->permissions = 0755;
        child->uid = ino.i_uid; child->gid = ino.i_gid;
        if (ino.i_mode & 0777) child->permissions = ino.i_mode & 0777;
        child->children_loaded = false;
    } else {
        child->type = FS_FILE;
        child->permissions = 0644;
        child->uid = ino.i_uid; child->gid = ino.i_gid;
        if (ino.i_mode & 0777) child->permissions = ino.i_mode & 01777;     /* 01000: a link (lx_fs_careos.c) */
        if (child->size > FS_FILE_MAX_BYTES) child->size = FS_FILE_MAX_BYTES;
    }

    add_child(parent, child);
    return child;
}

static void vfs_ext2_sync_dir(fs_node_t *dir) {
    if (!dir || dir->type != FS_DIR || dir->inode_num == 0 || dir->children_loaded) return;

    ext2_inode_t in;
    if (ext2_read_inode(dir->inode_num, &in) != 0) return;
    u32 count = 0, most = in.i_size / 12u;                    /* the shortest entry */
    if (most > FS_DIR_MAX) most = FS_DIR_MAX;
    ext2_dirent_info_t *entries = most ? (ext2_dirent_info_t *)kmalloc(most * sizeof *entries) : NULL;
    if (!entries) return;
    if (ext2_list_dir(dir->inode_num, entries, most, &count) != 0) { kfree(entries); return; }

    for (u32 i = 0; i < count; i++)
        vfs_ext2_cache_child(dir, entries[i].inode, entries[i].file_type, entries[i].name);
    kfree(entries);

    dir->children_loaded = true;
}

fs_node_t *vfs_find(fs_node_t *dir, const char *name) {
    if (!dir || dir->type != FS_DIR) return NULL;
    if (dir->inode_num != 0) vfs_ext2_sync_dir(dir);

    fs_node_t *child = find_cached_child(dir, name);
    if (child) return child;

    if (dir->inode_num != 0) {
        u32 inode_num = ext2_lookup(dir->inode_num, name);
        if (inode_num != 0)
            return vfs_ext2_cache_child(dir, inode_num, 0, name);
    }

    return NULL;
}

static void add_child(fs_node_t *parent, fs_node_t *child) {  /* after room_in() */
    vfs_touch();
    parent->children[parent->child_count++] = child;
    child->parent = parent;
}

/* -- Home persistence helpers ---------------------------------------------- */
static u32 homefs_lba(void) {
    u32 sectors = ata_get_sectors();
    if (sectors <= CAREOS_DISK_RESERVED_SECTORS + 64u) return 0;
    return sectors - CAREOS_DISK_RESERVED_SECTORS;
}

static bool homefs_available(void) {
    return ata_is_present() && homefs_lba() != 0;
}
bool vfs_home_on_disk(void) { return homefs_available(); }

static u32 homefs_checksum(const u8 *p, u32 len) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static bool node_is_home_related(fs_node_t *node) {
    fs_node_t *cur = node;
    while (cur && cur->parent) {
        if (cur->parent == fs_root_node && kstrcmp(cur->name, "home") == 0)
            return true;
        cur = cur->parent;
    }
    return false;
}

static void homefs_get_relpath(fs_node_t *node, char *out, u32 max) {
    if (!out || max == 0) return;
    out[0] = '\0';

    if (!node || !node->parent) return;

    char parts[16][FS_NAME_MAX];
    u32 depth = 0;
    fs_node_t *cur = node;

    while (cur && cur->parent && depth < 16) {
        if (cur->parent == fs_root_node && kstrcmp(cur->name, "home") == 0)
            break;
        kstrncpy(parts[depth], cur->name, FS_NAME_MAX - 1);
        parts[depth][FS_NAME_MAX - 1] = '\0';
        depth++;
        cur = cur->parent;
    }

    if (!cur || !cur->parent) return;

    u32 pos = 0;
    for (i32 i = (i32)depth - 1; i >= 0; i--) {
        if (parts[i][0] == '\0') continue;
        for (u32 j = 0; parts[i][j] != '\0'; j++) {
            if (pos + 1 >= max) {
                out[max - 1] = '\0';
                return;
            }
            out[pos++] = parts[i][j];
        }
        if (i > 0) {
            if (pos + 1 >= max) {
                out[max - 1] = '\0';
                return;
            }
            out[pos++] = '/';
        }
    }
    out[pos] = '\0';
}

static bool homefs_append(const void *src, u32 len, u32 *off, u32 max) {
    if (!src || !off) return false;
    if (*off + len > max) return false;
    kmemcpy(home_io + *off, src, len);
    *off += len;
    return true;
}

static bool home_lost;
bool vfs_home_lost(void) { return home_lost && home_storage_ready; }
static void homefs_serialize_node(fs_node_t *node, u32 *off, u32 max, u32 *entries) {
    if (!node || !off || !entries) return;

    char rel[FS_PATH_MAX];
    homefs_get_relpath(node, rel, sizeof(rel));
    if (rel[0] != '\0') {
        u32 plen = (u32)kstrlen(rel);
        u32 dlen = (node->type == FS_FILE && node->data) ? node->size : 0;

        /* data_len is u16 on disk. The old code clamped against a 5 MiB
         * constant and then truncated into the u16, silently corrupting any
         * file over 64 KiB. Skip the data instead of writing a wrong length. */
        if (dlen > 0xFFFFu) {
            serial_write("[homefs] file too large to persist, skipping data: ");
            serial_write(rel);
            serial_write("\n");
            dlen = 0; home_lost = true;
        }

        homefs_entry_hdr_t eh;
        eh.type = (u8)node->type;
        eh.path_len = (u16)plen;
        eh.data_len = (u16)dlen;

        /* All of an entry, or its name alone, or nothing: half of one would garble those after it. */
        if (*off + sizeof(eh) + plen + dlen > max) { home_lost = true; dlen = 0; eh.data_len = 0; }
        if (*off + sizeof(eh) + plen > max) return;
        homefs_append(&eh, sizeof(eh), off, max);
        homefs_append(rel, plen, off, max);
        if (dlen) homefs_append(node->data, dlen, off, max);
        (*entries)++;
    }

    if (node->type == FS_DIR) {
        for (u32 i = 0; i < node->child_count; i++)
            homefs_serialize_node(node->children[i], off, max, entries);
    }
}

static fs_node_t *homefs_ensure_dir_path(fs_node_t *base, const char *path) {
    if (!base || !path) return NULL;
    if (path[0] == '\0') return base;

    char tmp[FS_PATH_MAX];
    kstrncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    fs_node_t *cur = base;
    char *tok = tmp;
    while (tok && *tok) {
        char *slash = kstrchr(tok, '/');
        if (slash) *slash = '\0';

        fs_node_t *next = vfs_find(cur, tok);
        if (!next) next = vfs_mkdir(cur, tok);
        if (!next || next->type != FS_DIR) return NULL;

        cur = next;
        if (!slash) break;
        tok = slash + 1;
    }

    return cur;
}

static void homefs_deserialize_entry(const char *path, u32 plen, u8 type,
                                     const u8 *data, u32 dlen) {
    fs_node_t *home = vfs_find(fs_root_node, "home");
    if (!home) home = vfs_mkdir(fs_root_node, "home");
    if (!home || plen == 0) return;

    char full[FS_PATH_MAX];
    if (plen >= sizeof(full)) plen = sizeof(full) - 1;
    kmemcpy(full, path, plen);
    full[plen] = '\0';

    char *leaf = kstrrchr(full, '/');
    fs_node_t *parent = home;
    char *name = full;

    if (leaf) {
        *leaf = '\0';
        name = leaf + 1;
        parent = homefs_ensure_dir_path(home, full);
    }

    if (!parent || !name[0]) return;

    if (type == FS_DIR) {
        vfs_mkdir(parent, name);
        return;
    }

    fs_node_t *f = vfs_mkfile(parent, name);
    if (!f) return;
    if (dlen > FS_FILE_MAX_BYTES) dlen = FS_FILE_MAX_BYTES;
    vfs_write(f, (const char*)data, dlen);
}

static bool home_batch, home_waits;
static void homefs_save(void) {
    if (!home_storage_ready || !homefs_available()) return;
    if (home_batch) { home_waits = true; return; }
    home_waits = false; home_lost = false;

    kmemset(home_io, 0, sizeof(home_io));
    u32 off = sizeof(homefs_hdr_t);
    u32 entries = 0;

    fs_node_t *home = vfs_find(fs_root_node, "home");
    if (home) {
        for (u32 i = 0; i < home->child_count; i++)
            homefs_serialize_node(home->children[i], &off, (u32)sizeof(home_io), &entries);
    }

    homefs_hdr_t *hdr = (homefs_hdr_t*)home_io;
    hdr->magic = HOMEFS_MAGIC;
    hdr->version = HOMEFS_VERSION;
    hdr->used = off - (u32)sizeof(homefs_hdr_t);
    hdr->entries = entries;
    hdr->checksum = homefs_checksum(home_io + sizeof(homefs_hdr_t), hdr->used);

    u32 lba = homefs_lba();
    for (u32 i = 0; i < CAREOS_DISK_HOMEFS_SECTORS; i++)
        ata_write_sectors(lba + i, 1, home_io + i * 512u);
}

static void homefs_clear_home_tree(void) {
    fs_node_t *home = vfs_find(fs_root_node, "home");
    if (!home) home = vfs_mkdir(fs_root_node, "home");
    if (!home) return;

    while (home->child_count > 0) {
        fs_node_t *child = home->children[home->child_count - 1];
        vfs_delete(child);
    }
}

static bool homefs_load(void) {
    if (!homefs_available()) return false;

    u32 lba = homefs_lba();
    for (u32 i = 0; i < CAREOS_DISK_HOMEFS_SECTORS; i++) {
        if (ata_read_sectors(lba + i, 1, home_io + i * 512u) != 0)
            return false;
    }

    homefs_hdr_t *hdr = (homefs_hdr_t*)home_io;
    u32 max_payload = (u32)sizeof(home_io) - (u32)sizeof(homefs_hdr_t);

    if (hdr->magic != HOMEFS_MAGIC || hdr->version != HOMEFS_VERSION) return false;
    if (hdr->used > max_payload) return false;

    u32 got = homefs_checksum(home_io + sizeof(homefs_hdr_t), hdr->used);
    if (got != hdr->checksum) return false;

    home_loading = true;
    homefs_clear_home_tree();

    u32 off = sizeof(homefs_hdr_t);
    u32 end = off + hdr->used;
    u32 loaded = 0;

    while (off + sizeof(homefs_entry_hdr_t) <= end) {
        homefs_entry_hdr_t eh;
        kmemcpy(&eh, home_io + off, sizeof(eh));
        off += sizeof(eh);

        if (off + eh.path_len + eh.data_len > end) break;

        const char *path = (const char*)(home_io + off);
        off += eh.path_len;

        const u8 *data = home_io + off;
        off += eh.data_len;

        if (eh.path_len == 0) continue;
        homefs_deserialize_entry(path, eh.path_len, eh.type, data, eh.data_len);
        loaded++;
    }

    home_loading = false;
    return loaded > 0 || hdr->entries == 0;
}

static void homefs_maybe_save(fs_node_t *node_hint) {
    if (!home_storage_ready || home_loading) return;
    if (!node_hint) return;
    if (ext2_home_ready) return;
    if (!node_is_home_related(node_hint)) return;
    homefs_save();
}

void vfs_storage_online(void) {
    home_storage_ready = false;
    ext2_home_ready = false;

    fs_node_t *home = vfs_find(fs_root_node, "home");
    if (!home) home = vfs_mkdir(fs_root_node, "home");
    if (home) {
        u32 home_ino = ext2_path_to_inode("/home");
        if (home_ino == 0)
            home_ino = ext2_mkdir(EXT2_ROOT_INODE, "home");
        if (home_ino != 0) {
            homefs_clear_home_tree();
            home->inode_num = home_ino;
            home->children_loaded = false;
            ext2_home_ready = true;
            vfs_ext2_sync_dir(home);
            serial_write("[vfs] /home bridged to ext2\n");
            return;
        }
    }

    if (!homefs_available()) {
        serial_write("[homefs] storage unavailable, using in-memory home\n");
        return;
    }

    if (homefs_load()) {
        home_storage_ready = true;
        serial_write("[homefs] loaded /home from disk\n");
        return;
    }

    home_storage_ready = true;
    homefs_save();
    serial_write("[homefs] initialized /home persistence\n");
}

fs_node_t *vfs_mkdir(fs_node_t *parent, const char *name) {
    if (!parent || !name) return NULL;
    if (!vfs_enforce(parent, ACC_W)) return NULL;
    fs_node_t *existing = vfs_find(parent, name);
    if (existing) return existing->type == FS_DIR ? existing : NULL;

    if (!room_in(parent) || !vfs_nodes_free()) return NULL;
    u32 new_inode = 0;
    if (parent->inode_num != 0) {
        new_inode = ext2_mkdir(parent->inode_num, name);
        if (new_inode == 0) return NULL;
    }

    fs_node_t *n = alloc_node();
    if (!n) return NULL;
    kstrncpy(n->name, name, FS_NAME_MAX - 1);
    n->name[FS_NAME_MAX - 1] = '\0';
    n->type = FS_DIR;
    n->inode_num = new_inode;
    n->children_loaded = (new_inode == 0);
    add_child(parent, n);
    vfs_set_owner_current(n);
    homefs_maybe_save(parent);
    return n;
}

fs_node_t *vfs_mkfile(fs_node_t *parent, const char *name) {
    if (!parent || !name) return NULL;
    if (!vfs_enforce(parent, ACC_W)) return NULL;
    fs_node_t *existing = vfs_find(parent, name);
    if (existing) return existing->type == FS_FILE ? existing : NULL;

    if (!room_in(parent) || !vfs_nodes_free()) return NULL;
    u32 new_inode = 0;
    if (parent->inode_num != 0) {
        new_inode = ext2_create_file(parent->inode_num, name);
        if (new_inode == 0) return NULL;
    }

    fs_node_t *n = alloc_node();
    if (!n) return NULL;
    kstrncpy(n->name, name, FS_NAME_MAX - 1);
    n->name[FS_NAME_MAX - 1] = '\0';
    n->type = FS_FILE;
    n->permissions = 0644;
    n->inode_num = new_inode;
    add_child(parent, n);
    vfs_set_owner_current(n);
    homefs_maybe_save(parent);
    return n;
}

static i32 vfs_ext2_write(fs_node_t *node, u32 off, u32 len, const u8 *buf) {
    return ext2_write_data(node->inode_num, off, buf, len);
}

int vfs_write(fs_node_t *f, const char *data, u32 len) {
    if (!f || f->type != FS_FILE || !data) return -1;
    if (!vfs_enforce(f, ACC_W)) return -13;
    if (len > FS_FILE_MAX_BYTES) len = FS_FILE_MAX_BYTES;
    vfs_touch(); f->mtime = vfs_now(); f->used = timer_ms();
    if (f->inode_num != 0) {
        ext2_truncate(f->inode_num, len);   /* a shorter rewrite must not keep the old tail */
        int written = (int)vfs_ext2_write(f, 0, len, (const u8*)data);
        if (written == 0 && len == 0) { f->size = 0; if (f->data) f->data[0] = 0; }
        if (written > 0) {
            u32 cached = (u32)written;
            if (cached > FS_FILE_MAX_BYTES) cached = FS_FILE_MAX_BYTES;
            if (vfs_file_reserve(f, cached) != 0) return -1;
            kmemcpy(f->data, data, cached);
            f->data[cached] = '\0';
            f->size = cached;
        }
        return written;
    }
    if (vfs_file_reserve(f, len) != 0) return -1;
    kmemcpy(f->data, data, len);
    f->data[len] = '\0';
    f->size = len;
    homefs_maybe_save(f);
    return (int)len;
}

int vfs_read(fs_node_t *f, char *buf, u32 len) {
    if (!f || f->type != FS_FILE) return -1;
    if (!vfs_enforce(f, ACC_R)) return -13;
    if (f->inode_num != 0) {
        if (!vfs_load(f)) return -1;
    }
    if (!f->data) return 0;
    u32 n = f->size < len ? f->size : len;
    kmemcpy(buf, f->data, n);
    return (int)n;
}

static void vfs_wipe_subtree(fs_node_t *node) {
    vfs_touch();
    if (!node) return;
    while (node->child_count > 0) {
        fs_node_t *child = node->children[node->child_count - 1];
        node->child_count--;
        vfs_wipe_subtree(child);
    }
    /* Must run before the kmemset, which would otherwise drop the pointer
     * and leak the heap allocation. */
    vfs_file_release(node);
    free_node(node);
}

int vfs_delete(fs_node_t *node) {
    if (!node || !node->parent) return -1;
    if (!vfs_enforce(node->parent, ACC_W)) return -13;
    bool in_home = node_is_home_related(node);
    if (node->inode_num != 0 && node->parent->inode_num != 0) {
        int ur = (node->type == FS_DIR) ? rec_rm_tree(node->parent->inode_num, node->name)
                                        : ext2_unlink(node->parent->inode_num, node->name);
        if (ur != 0) return -1;
    }

    fs_node_t *p = node->parent;
    for (u32 i = 0; i < p->child_count; i++) {
        if (p->children[i] == node) {
            for (u32 j = i; j < p->child_count - 1; j++)
                p->children[j] = p->children[j + 1];
            p->child_count--;
            vfs_wipe_subtree(node);
            if (in_home) homefs_save();
            return 0;
        }
    }
    return -1;
}

/* Move/rename a node into new_parent under new_name without losing its data.
 * On-disk nodes are re-linked atomically by ext2_rename (journaled); in-memory
 * nodes just change parent. Returns 0 on success. */
int vfs_move(fs_node_t *node, fs_node_t *new_parent, const char *new_name) {
    if (!node || !node->parent || !new_parent || !new_name || !new_name[0]) return -1;
    if (new_parent->type != FS_DIR) return -1;
    if (vfs_find(new_parent, new_name) || !room_in(new_parent)) return -1;
    fs_node_t *p = node->parent;
    if (!vfs_enforce(p, ACC_W) || !vfs_enforce(new_parent, ACC_W)) return -13;
    bool on_disk = node->inode_num != 0 && p->inode_num != 0;
    if (on_disk != (new_parent->inode_num != 0)) return -1;  /* no cross-store moves */
    for (fs_node_t *a = new_parent; a; a = a->parent) if (a == node) return -1;
    bool was_home = node_is_home_related(node);
    if (on_disk &&
        ext2_rename(p->inode_num, node->name, new_parent->inode_num, new_name) != 0)
        return -1;
    for (u32 i = 0; i < p->child_count; i++) {
        if (p->children[i] == node) {
            for (u32 j = i; j < p->child_count - 1; j++) p->children[j] = p->children[j + 1];
            p->child_count--;
            break;
        }
    }
    kstrncpy(node->name, new_name, FS_NAME_MAX - 1);
    node->name[FS_NAME_MAX - 1] = '\0';
    add_child(new_parent, node);
    if (was_home || node_is_home_related(node)) homefs_maybe_save(node);
    return 0;
}

/* The same where new_name may be taken: a file over a file, a folder over an
 * empty one. In one folder on disk that is one step, whole after any crash. */
int vfs_replace(fs_node_t *node, fs_node_t *new_parent, const char *new_name) {
    fs_node_t *old = new_parent && new_name ? vfs_find(new_parent, new_name) : NULL;
    if (!old) return vfs_move(node, new_parent, new_name);
    if (!node || !node->parent || old == node || old->type != node->type) return -1;
    for (fs_node_t *a = new_parent; a; a = a->parent) if (a == node) return -1;
    if (node->type == FS_DIR) { vfs_ext2_sync_dir(old); if (old->child_count) return -1; }
    if (!vfs_enforce(node->parent, ACC_W) || !vfs_enforce(new_parent, ACC_W)) return -13;
    if (node->type == FS_DIR || node->parent != new_parent || !node->inode_num || !new_parent->inode_num) {
        int rc = vfs_delete(old);
        return rc ? rc : vfs_move(node, new_parent, new_name);
    }
    if (ext2_rename_replace(new_parent->inode_num, node->name, new_name) != 0) return -1;
    for (u32 i = 0; i < new_parent->child_count; i++) if (new_parent->children[i] == old) {
        for (u32 j = i; j + 1 < new_parent->child_count; j++) new_parent->children[j] = new_parent->children[j + 1];
        new_parent->child_count--; break;
    }
    vfs_wipe_subtree(old);
    kstrncpy(node->name, new_name, FS_NAME_MAX - 1); node->name[FS_NAME_MAX - 1] = 0;
    return 0;
}

/* Resolve absolute path like /home/user/Documents */
fs_node_t *vfs_resolve_path(const char *path) {
    if (!path || path[0] != '/') return NULL;
    fs_node_t *cur = fs_root_node;
    if (cur->inode_num != 0) vfs_ext2_sync_dir(cur);
    if (path[1] == '\0') return cur;

    char buf[FS_PATH_MAX];
    kstrncpy(buf, path + 1, FS_PATH_MAX - 1);
    buf[FS_PATH_MAX - 1] = '\0';

    char *tok = buf;
    char *next;
    while (tok && *tok) {
        next = kstrchr(tok, '/');
        if (next) *next++ = '\0';
        cur = vfs_find(cur, tok);
        if (!cur) return NULL;
        if (cur->type == FS_DIR && cur->inode_num != 0)
            vfs_ext2_sync_dir(cur);
        tok = next;
    }
    return cur;
}

/* -- Build default filesystem ---------------------------------------------- */
static void text(fs_node_t *f, const char *t) { vfs_write(f, t, (u32)kstrlen(t)); }
void vfs_init(void) {
    home_storage_ready = false;
    home_loading = false;

    fs_root_node = alloc_node();
    kstrcpy(fs_root_node->name, "/");
    fs_root_node->type = FS_DIR;
    fs_root_node->children_loaded = true;

    vfs_mkdir(fs_root_node, "boot");
    vfs_mkdir(fs_root_node, "dev");
    vfs_mkdir(fs_root_node, "etc");
    vfs_mkdir(fs_root_node, "lib");
    vfs_mkdir(fs_root_node, "media");
    vfs_mkdir(fs_root_node, "opt");
    vfs_mkdir(fs_root_node, "proc");
    vfs_mkdir(fs_root_node, "root");
    vfs_mkdir(fs_root_node, "run");
    vfs_mkdir(fs_root_node, "srv");
    vfs_mkdir(fs_root_node, "sys");
    vfs_mkdir(fs_root_node, "tmp");
    vfs_mkdir(fs_root_node, "var");

    fs_node_t *usr = vfs_mkdir(fs_root_node, "usr");
    vfs_mkdir(usr, "bin");
    vfs_mkdir(usr, "lib");
    vfs_mkdir(usr, "share");

    fs_node_t *home = vfs_mkdir(fs_root_node, "home");
    fs_node_t *user = vfs_mkdir(home, "user");
    vfs_mkdir(user, "Documents");
    vfs_mkdir(user, "Downloads");
    vfs_mkdir(user, "Pictures");
    vfs_mkdir(user, "Desktop");

    fs_node_t *etc = vfs_find(fs_root_node, "etc");
    fs_node_t *hostname = vfs_mkfile(etc, "hostname");
    text(hostname, "careos");

    fs_node_t *os_release = vfs_mkfile(etc, "os-release");
    text(os_release,
        "NAME=CareOS\nVERSION=1.0\nID=careos\nPRETTY_NAME=\"CareOS 1.0\"\n");

    fs_node_t *passwd = vfs_mkfile(etc, "passwd");
    text(passwd,
        "root:x:0:0:root:/root:/bin/sh\nuser:x:1000:1000:user:/home/user:/bin/sh\n");

    fs_node_t *proc = vfs_find(fs_root_node, "proc");
    fs_node_t *cpuinfo = vfs_mkfile(proc, "cpuinfo");
    text(cpuinfo,
        "processor : 0\nvendor_id : CareOS Virtual CPU\ncpu MHz   : 1000\n");

    fs_node_t *meminfo = vfs_mkfile(proc, "meminfo");
    text(meminfo,
        "MemTotal:    4096 MB\nMemFree:     3400 MB\nMemAvailable: 3200 MB\n");

    fs_node_t *version = vfs_mkfile(proc, "version");
    text(version, "CareOS version 1.0 (careos@localhost) #1 SMP");

    fs_node_t *docs = vfs_find(user, "Documents");
    fs_node_t *readme = vfs_mkfile(docs, "README.txt");
    text(readme,
        "Welcome to CareOS!\n\nThis is your Documents folder.\n"
        "CareOS is a lightweight operating system.\n\n"
        "Type 'help' in the terminal for available commands.\n");

    fs_node_t *desktop = vfs_find(user, "Desktop");
    fs_node_t *link = vfs_mkfile(desktop, "terminal.lnk");
    text(link, "app=terminal");

    fs_node_t *bin = vfs_find(usr, "bin");
    const char *bins[] = {
        "sh", "ls", "cat", "echo", "mkdir", "rm", "cp", "mv",
        "touch", "grep", "find", "ps", "kill", "clear", "nano",
        "python3", "node", "gcc", "git", "carepkg", NULL
    };
    for (int i = 0; bins[i]; i++) {
        fs_node_t *f = vfs_mkfile(bin, bins[i]);
        text(f, "ELF binary");
    }

    fs_node_t *var = vfs_find(fs_root_node, "var");
    fs_node_t *log = vfs_mkdir(var, "log");
    fs_node_t *syslog = vfs_mkfile(log, "syslog");
    text(syslog,
        "[boot] CareOS kernel loaded\n"
        "[init] Starting system services\n"
        "[net]  Network interface up\n"
        "[desk] CareDesktop started\n");
}

/* -- Extra helpers expected by shell.c / apps.c ---------------------------- */
int vfs_copy(fs_node_t *src, fs_node_t *dst_dir, const char *new_name) {
    if (!src || src->type != FS_FILE || !dst_dir) return -1;
    fs_node_t *n = vfs_mkfile(dst_dir, new_name ? new_name : src->name);
    if (!n) return -1;
    if (!vfs_load(src)) return -1;
    return vfs_write(n, src->data ? src->data : "", src->size) == (int)src->size ? 0 : -1;
}

int vfs_rename(fs_node_t *node, const char *new_name) {
    if (!node || !new_name || !new_name[0]) return -1;
    vfs_touch();
    if (node->parent && node->inode_num != 0 && node->parent->inode_num != 0) {
        /* Keep the on-disk directory entry in step with the in-memory name. */
        if (kstrcmp(node->name, new_name) == 0) return 0;
        if (ext2_rename(node->parent->inode_num, node->name,
                        node->parent->inode_num, new_name) != 0) return -1;
    }
    kstrncpy(node->name, new_name, FS_NAME_MAX - 1);
    node->name[FS_NAME_MAX - 1] = '\0';
    homefs_maybe_save(node);
    return 0;
}

u32 vfs_node_count(void) {
    return node_count;
}

/* -- Incremental writes (Files' copy jobs, apps/files_jobs.c) ---------------
 * Writes len bytes at off without truncating, and without saving the in-memory
 * home after every piece: the caller calls vfs_flush_hint() once at the end. */
int vfs_write_at(fs_node_t *f, u32 off, const char *data, u32 len) {
    if (!f || f->type != FS_FILE || !data) return -1;
    if (!vfs_enforce(f, ACC_W)) return -13;
    u32 end = off + len;
    if (end < off || end > FS_FILE_MAX_BYTES) return -1;
    vfs_touch(); f->mtime = vfs_now();
    if (f->inode_num != 0) {
        if (vfs_ext2_write(f, off, len, (const u8 *)data) != (i32)len) return -1;
        f->used = timer_ms();
        if (!f->data) { if (end > f->size) f->size = end; return (int)len; }      /* nobody looks at it: it is on the disk */
    }
    if (vfs_file_reserve(f, end) != 0) return -1;
    kmemcpy(f->data + off, data, len);
    if (end > f->size) f->size = end;
    f->data[f->size] = '\0';
    return (int)len;
}

void vfs_flush_hint(fs_node_t *node) { homefs_maybe_save(node); }

/* -- Room, and many changes at once (Linux programs, kernel/linux/lx_fs_careos.c) */
#define HOMEFS_SPARE 4096u                                   /* of the small store, for CareOS's own settings */
static u32 homefs_used(fs_node_t *n) {
    char rel[FS_PATH_MAX]; homefs_get_relpath(n, rel, sizeof rel);
    u32 k = rel[0] ? (u32)(sizeof(homefs_entry_hdr_t) + kstrlen(rel)) + (n->type == FS_FILE && n->data && n->size <= 0xFFFFu ? n->size : 0) : 0;
    for (u32 i = 0; n->type == FS_DIR && i < n->child_count; i++) k += homefs_used(n->children[i]);
    return k;
}
bool vfs_home_space(u64 *total, u64 *free_bytes) {
    if (ext2_home_ready) return ext2_space(total, free_bytes);
    if (!home_storage_ready || !homefs_available()) return false;
    fs_node_t *home = vfs_find(fs_root_node, "home"); u32 all = (u32)(sizeof home_io - sizeof(homefs_hdr_t)) - HOMEFS_SPARE, used = home ? homefs_used(home) : 0;
    if (total) *total = all;
    if (free_bytes) *free_bytes = used < all ? all - used : 0;
    return true;
}
bool vfs_room(fs_node_t *at, u32 more, u32 size) {
    u64 fr;
    if (!node_is_home_related(at) || !vfs_home_space(0, &fr)) return true;
    if (ext2_home_ready) return fr >= (u64)more + 65536u;
    return size <= 0xFFFFu && fr >= more;
}
void vfs_home_batch(bool on) { home_batch = on; }
bool vfs_home_settle(void) {
    if (!home_waits) return false;
    bool was = home_batch; home_batch = false; homefs_save(); home_batch = was;
    return true;
}

/* Times kept on disk (ext2 inodes); false for nodes held only in memory. */
bool vfs_node_times(fs_node_t *node, u32 *mtime, u32 *ctime) {
    ext2_inode_t ino;
    if (!node || node->inode_num == 0 || ext2_read_inode(node->inode_num, &ino) != 0) return false;
    if (mtime) *mtime = ino.i_mtime;
    if (ctime) *ctime = ino.i_ctime;
    return true;
}

/* -- A home for /home (kernel/fs/mkfs.c, Settings > Storage) ------------------
 * From the small store at the disk's end to ext2 on all the rest of it. The files are written
 * and read back before the disk says that it is one; the small store keeps what it held. */
static mkfs_t s_mk; static bool s_making;

bool vfs_setup_possible(u64 *bytes) {
    if (ext2_home_ready || ext2_is_mounted() || !homefs_available()) return false;
    static u32 s_asked; static bool s_ok;                     /* the start of a disk that is not in use does not change */
    if (s_asked != homefs_lba()) {
        mkfs_t *m = (mkfs_t *)kmalloc(sizeof *m);
        if (!m) return false;
        s_ok = mkfs_begin(m, homefs_lba()) > 0; mkfs_end(m); kfree(m);
        s_asked = homefs_lba();
    }
    if (bytes) *bytes = (u64)homefs_lba() * 512u;
    return s_ok;
}
u32 vfs_setup_percent(void) { return s_making ? mkfs_percent(&s_mk) : 0; }
int vfs_setup_begin(void) {
    if (s_making) return 1;
    if (!vfs_setup_possible(NULL)) return -1;
    int r = mkfs_begin(&s_mk, homefs_lba());
    s_making = r > 0;
    return r;
}

static bool as_read(const fs_node_t *f) {                     /* what the disk has is what we have */
    ext2_inode_t in;
    if (ext2_read_inode(f->inode_num, &in) != 0 || in.i_size != f->size) return false;
    if (!f->size) return true;
    u8 *b = (u8 *)kmalloc(f->size);
    bool ok = b && ext2_read_data(&in, 0, b, f->size) == (int)f->size && !kmemcmp(b, f->data, f->size);
    if (b) kfree(b);
    return ok;
}
static bool carry(fs_node_t *d, u32 uid, u32 gid) {
    extern bool user_ids_by_name(const char *name, u32 *uid, u32 *gid);
    for (u32 i = 0; i < d->child_count; i++) {
        fs_node_t *c = d->children[i];
        if (c->type == FS_FILE && c->data && !c->data_owned) continue;      /* part of CareOS itself (DOOM's data) */
        if (d->parent == fs_root_node) { uid = gid = 0; user_ids_by_name(c->name, &uid, &gid); }
        if (!c->uid) { c->uid = uid; c->gid = gid; }          /* the small store kept no owners: whose home it is */
        u32 ino = c->type == FS_DIR ? ext2_mkdir(d->inode_num, c->name) : ext2_create_file(d->inode_num, c->name);
        if (!ino) return false;
        c->inode_num = ino;
        if (ext2_set_attrs(ino, c->permissions & 0777u, c->uid, c->gid) != 0) return false;
        if (c->type == FS_DIR) { if (!carry(c, uid, gid)) return false; }
        else if ((c->size && (!c->data || ext2_write_data(ino, 0, c->data, c->size) != (int)c->size)) || !as_read(c)) return false;
        ext2_set_mtime(ino, c->mtime);
    }
    d->children_loaded = true;
    return true;
}
static void uncarry(fs_node_t *d) { d->inode_num = 0; for (u32 i = 0; i < d->child_count; i++) uncarry(d->children[i]); }

int vfs_setup_step(void) {
    if (!s_making) return -1;
    int r = mkfs_step(&s_mk);
    if (r > 0) return r;
    s_making = false;
    if (r == 0) {
        vfs_home_settle();
        fs_node_t *home = vfs_find(fs_root_node, "home");
        r = -5;
        if (home && ext2_mount_hidden(&s_mk.sb) == 0) {
            ext2_journal_init();
            home->inode_num = ext2_mkdir(EXT2_ROOT_INODE, "home");
            if (home->inode_num && carry(home, 0, 0) && ext2_reveal() == 0) { ext2_home_ready = true; home_storage_ready = false; vfs_touch(); r = 0; }
            else { uncarry(home); ext2_abandon(); }
        }
    }
    mkfs_end(&s_mk);
    serial_write(r ? "[vfs] the disk was not set up; /home stays in the small store\n" : "[vfs] the disk is set up; /home is on it\n");
    return r;
}
