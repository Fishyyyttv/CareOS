/* CareOS kernel/linux/lx_fs_careos.c -- the CareOS VFS at /careos, read-only.
 * One guest node per CareOS node, kept for good (the CareOS node it points at
 * may be deleted by CareOS meanwhile: phase-2 ruling 26, unchanged). CareOS
 * mode bits apply exactly as for native programs (vfs_access_path). */
#include "lx.h"
#include "lx_vfs.h"
#include "pageref.h"

#define CARE_DEV 0x0801u
#define BRIDGE   1024u

typedef struct cnode { lx_node_t n; fs_node_t *f; struct cnode *next; } cnode_t;
static cnode_t *s_map[BRIDGE];

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static const lx_node_ops_t care_ops;

static u64 ino_of(const fs_node_t *f) { return f->inode_num ? f->inode_num : ((u64)(uintptr_t)f >> 4); }

/* Directory contents and file data load lazily in the CareOS VFS. */
static int ensure(fs_node_t *f) {
    if (f->type == FS_DIR) { vfs_find(f, ""); return 0; }
    if (f->inode_num && !f->data && f->size) { char dummy; if (vfs_read(f, &dummy, 1) == -13) return -LX_EACCES; }
    return 0;
}

static void refresh(cnode_t *c) {
    fs_node_t *f = c->f;
    c->n.size = f->type == FS_FILE ? f->size : 4096;
    c->n.mode = f->permissions & 0777;
    c->n.uid = f->uid; c->n.gid = f->gid;
}

static lx_node_t *wrap(fs_node_t *f) {
    u32 b = (u32)(((uintptr_t)f >> 4) % BRIDGE);
    u64 fl = irq_save();
    for (cnode_t *c = s_map[b]; c; c = c->next)
        if (c->f == f) { c->n.refs++; refresh(c); irq_restore(fl); return &c->n; }
    irq_restore(fl);
    cnode_t *c = (cnode_t *)kmalloc(sizeof *c);
    if (!c) return 0;
    kmemset(c, 0, sizeof *c);
    c->f = f;
    c->n.refs = 2; c->n.cached = true;
    c->n.type = f->type == FS_DIR ? LX_NT_DIR : LX_NT_REG;
    c->n.nlink = f->type == FS_DIR ? 2 : 1;
    c->n.ino = ino_of(f); c->n.dev = CARE_DEV;
    c->n.ops = &care_ops; c->n.priv = f;
    refresh(c);
    fl = irq_save();
    for (cnode_t *o = s_map[b]; o; o = o->next)
        if (o->f == f) { o->n.refs++; irq_restore(fl); kfree(c); return &o->n; }
    c->next = s_map[b]; s_map[b] = c;
    irq_restore(fl);
    return &c->n;
}

static i64 c_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    fs_node_t *f = (fs_node_t *)n->priv;
    if (f->type == FS_DIR) return -LX_EISDIR;
    int rc = ensure(f);
    if (rc) return rc;
    if (off >= f->size || !f->data) return 0;
    if (len > f->size - off) len = f->size - off;
    kmemcpy(kbuf, f->data + off, (size_t)len);
    return (i64)len;
}

static int c_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    char nm[FS_NAME_MAX];
    if (len >= FS_NAME_MAX) return -LX_ENOENT;
    kmemcpy(nm, name, len); nm[len] = 0;
    fs_node_t *f = vfs_find((fs_node_t *)dir->priv, nm);
    if (!f) return -LX_ENOENT;
    *out = wrap(f);
    return *out ? 0 : -LX_ENOMEM;
}

static int c_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    fs_node_t *d = (fs_node_t *)dir->priv;
    ensure(d);
    for (;;) {
        u64 i = *cookie;
        if (i < 2) { kstrncpy(name, i ? ".." : ".", LX_NAME_MAX); *ino = ino_of(i && d->parent ? d->parent : d); *dtype = LX_DT_DIR; (*cookie)++; return 1; }
        if (i - 2 >= d->child_count) return 0;
        (*cookie)++;
        fs_node_t *c = d->children[i - 2];
        if (!c) continue;
        kstrncpy(name, c->name, LX_NAME_MAX);
        *ino = ino_of(c);
        *dtype = c->type == FS_DIR ? LX_DT_DIR : LX_DT_REG;
        return 1;
    }
}

static u32 c_getpage(lx_node_t *n, u64 index) {
    if (!lx_can_commit(PAGE_SIZE)) return ~0u;            /* the reserve CareOS keeps */
    u32 fr = pmm_alloc_frame_high();
    if (fr == ~0u) return fr;
    page_ref_get(fr);
    u8 *k = (u8 *)(uintptr_t)((u64)fr * PAGE_SIZE);
    kmemset(k, 0, PAGE_SIZE);
    if (c_read(n, index * PAGE_SIZE, k, PAGE_SIZE) < 0) { page_ref_put(fr); return ~0u; }
    return fr;
}

static int c_access(lx_node_t *n, const cred_t *c, u32 want) {
    fs_node_t *f = (fs_node_t *)n->priv;
    if (!want) return 0;
    return vfs_access_path(c, f, want) ? -LX_EACCES : 0;
}

static const lx_node_ops_t care_ops = {
    .read = c_read, .lookup = c_lookup, .readdir = c_readdir, .getpage = c_getpage, .access = c_access,
};

lx_node_t *lx_fs_careos_root(void) {
    fs_node_t *r = vfs_resolve_path("/");
    return r ? wrap(r) : 0;
}
