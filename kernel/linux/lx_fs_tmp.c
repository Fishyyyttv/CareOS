/* CareOS kernel/linux/lx_fs_tmp.c -- tmpfs: files and directories in memory.
 * A file's pages are frames the file owns (one reference each), so getpage
 * hands out the file itself and MAP_SHARED writes are the file (shared_ok).
 * Interrupts off is the lock (only the BSP runs Linux tasks). */
#include "lx.h"
#include "lx_vfs.h"
#include "pageref.h"

typedef struct { char *name; lx_node_t *node; } tent_t;
typedef struct tnode {
    lx_node_t n;
    struct tnode *parent;              /* directories: the one holding it (no reference) */
    tent_t *ents; u32 nents, cap;      /* directories */
    void *pages; u8 depth;             /* files: radix tree of frames (0 = a hole); depth 0 = one leaf */
    char *target;                      /* symlinks */
} tnode_t;

static u64 s_ino = 2;
static u32 s_dev;

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }
#define T(n) ((tnode_t *)(n))

static const lx_node_ops_t tmp_ops;
static i64 now(void) { return (i64)(lx_realtime_ms() / 1000); }

static tnode_t *tnew(u8 type, u32 mode, const cred_t *c, u32 dev) {
    tnode_t *t = (tnode_t *)kmalloc(sizeof *t);
    if (!t) return 0;
    kmemset(t, 0, sizeof *t);
    t->n.refs = 1; t->n.type = type; t->n.mode = mode & 07777;
    t->n.uid = c ? c->euid : 0; t->n.gid = c ? c->egid : 0;
    t->n.nlink = type == LX_NT_DIR ? 2 : 1;
    t->n.size = type == LX_NT_DIR ? 4096 : 0;
    u64 f = irq_save(); t->n.ino = s_ino++; irq_restore(f);
    t->n.dev = dev;
    t->n.atime = t->n.mtime = t->n.ctime = now();
    t->n.ops = &tmp_ops; t->n.shared_ok = type == LX_NT_REG;
    return t;
}

/* A file's pages: a radix tree of 512-way nodes. Leaves hold frame numbers,
 * interior nodes pointers; the tree grows a level only when a page lands past
 * what it covers, so a sparse file costs nodes for the pages it has, not an
 * array sized by its highest offset. Depth 3 covers 2^36 pages. */
#define RB 9u
#define RN 512u
static void *zalloc(u32 bytes) { void *p = kmalloc(bytes); if (p) kmemset(p, 0, bytes); return p; }

/* The slot of page i, made with its path if make is set; NULL when none. Lock held. */
static u32 *slot(tnode_t *t, u64 i, bool make) {
    if (!t->pages) {
        if (!make) return 0;
        if (!(t->pages = zalloc(RN * sizeof(u32)))) return 0;
        t->depth = 0;
    }
    while (i >> (RB * (t->depth + 1u))) {               /* past what the tree covers: a level on top */
        if (!make || t->depth >= 3) return 0;
        void **top = (void **)zalloc(RN * sizeof(void *));
        if (!top) return 0;
        top[0] = t->pages; t->pages = top; t->depth++;
    }
    void *node = t->pages;
    for (u32 d = t->depth; d > 0; d--) {
        void **in = (void **)node;
        u32 k = (u32)(i >> (RB * d)) & (RN - 1);
        if (!in[k]) {
            if (!make) return 0;
            if (!(in[k] = zalloc(d == 1 ? RN * sizeof(u32) : RN * sizeof(void *)))) return 0;
        }
        node = in[k];
    }
    return &((u32 *)node)[i & (RN - 1)];
}

/* Frames of pages >= keep under node (covering pages from base) go, and nodes wholly past keep. */
static void drop(void *node, u32 d, u64 base, u64 keep) {
    if (d == 0) {
        u32 *l = (u32 *)node;
        for (u32 k = 0; k < RN; k++) if (base + k >= keep && l[k]) { page_ref_put(l[k]); l[k] = 0; }
        return;
    }
    void **in = (void **)node;
    u64 span = 1ULL << (RB * d);
    for (u32 k = 0; k < RN; k++) {
        if (!in[k]) continue;
        u64 b = base + (u64)k * span;
        if (b + span <= keep) continue;
        drop(in[k], d - 1, b, keep);
        if (b >= keep) { kfree(in[k]); in[k] = 0; }
    }
}
/* Frames past page `keep` go (truncate, release). Lock held. */
static void drop_pages(tnode_t *t, u64 keep) {
    if (!t->pages) return;
    drop(t->pages, t->depth, 0, keep);
    if (keep == 0) { kfree(t->pages); t->pages = 0; t->depth = 0; }
}

static void t_release(lx_node_t *n) {
    tnode_t *t = T(n);
    drop_pages(t, 0);
    for (u32 i = 0; i < t->nents; i++) { kfree(t->ents[i].name); lx_node_put(t->ents[i].node); }
    if (t->ents) kfree(t->ents);
    if (t->target) kfree(t->target);
    if (n->name) kfree(n->name);
    kfree(t);
}

/* The frame of page i, made (zeroed) if it is a hole and make is set; 0 when none. Lock held. */
static u32 page_of(tnode_t *t, u64 i, bool make) {
    if (make && !lx_can_commit(2 * PAGE_SIZE)) return 0;   /* the page, and room for its tree nodes */
    u32 *s = slot(t, i, make);
    if (!s) return 0;
    if (!*s && make) {
        u32 fr = pmm_alloc_frame();
        if (fr == ~0u) return 0;
        kmemset((void *)(uintptr_t)((u64)fr * PAGE_SIZE), 0, PAGE_SIZE);
        page_ref_get(fr);
        *s = fr;
    }
    return *s;
}

static i64 t_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    tnode_t *t = T(n);
    if (n->type == LX_NT_DIR) return -LX_EISDIR;
    u64 f = irq_save();
    if (off >= n->size) { irq_restore(f); return 0; }
    if (len > n->size - off) len = n->size - off;
    for (u64 done = 0; done < len;) {
        u64 pos = off + done, in = pos % PAGE_SIZE;
        u64 k = PAGE_SIZE - in < len - done ? PAGE_SIZE - in : len - done;
        u32 fr = page_of(t, pos / PAGE_SIZE, false);
        if (fr) kmemcpy((u8 *)kbuf + done, (u8 *)(uintptr_t)((u64)fr * PAGE_SIZE) + in, (size_t)k);
        else kmemset((u8 *)kbuf + done, 0, (size_t)k);
        done += k;
    }
    n->atime = now();
    irq_restore(f);
    return (i64)len;
}

static i64 t_write(lx_node_t *n, u64 off, const void *kbuf, u64 len) {
    tnode_t *t = T(n);
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    if (off + len < off || off + len > (1ULL << 40)) return -LX_EFBIG;
    if (n->seals & (LX_SEAL_WRITE | LX_SEAL_FUTURE)) return -LX_EPERM;
    if ((n->seals & LX_SEAL_GROW) && off + len > n->size) return -LX_EPERM;
    u64 f = irq_save();
    u64 done = 0;
    while (done < len) {
        u64 pos = off + done, in = pos % PAGE_SIZE;
        u64 k = PAGE_SIZE - in < len - done ? PAGE_SIZE - in : len - done;
        u32 fr = page_of(t, pos / PAGE_SIZE, true);
        if (!fr) break;
        kmemcpy((u8 *)(uintptr_t)((u64)fr * PAGE_SIZE) + in, (const u8 *)kbuf + done, (size_t)k);
        done += k;
    }
    if (off + done > n->size) n->size = off + done;
    if (done) n->mtime = n->ctime = now();
    irq_restore(f);
    return done ? (i64)done : -LX_ENOSPC;
}

static u32 t_getpage(lx_node_t *n, u64 index) {
    u64 f = irq_save();
    u32 fr = n->type == LX_NT_REG ? page_of(T(n), index, true) : 0;
    if (fr) page_ref_get(fr);
    irq_restore(f);
    return fr ? fr : ~0u;
}

static int t_truncate(lx_node_t *n, u64 size) {
    tnode_t *t = T(n);
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    if (size > (1ULL << 40)) return -LX_EFBIG;
    if (((n->seals & LX_SEAL_SHRINK) && size < n->size) || ((n->seals & LX_SEAL_GROW) && size > n->size)) return -LX_EPERM;
    u64 f = irq_save();
    if (size < n->size) {
        drop_pages(t, (size + PAGE_SIZE - 1) / PAGE_SIZE);
        u32 fr = size % PAGE_SIZE ? page_of(t, size / PAGE_SIZE, false) : 0;   /* the cut page's tail reads as zeroes */
        if (fr) kmemset((u8 *)(uintptr_t)((u64)fr * PAGE_SIZE) + size % PAGE_SIZE, 0, PAGE_SIZE - size % PAGE_SIZE);
    }
    n->size = size;
    n->mtime = n->ctime = now();
    irq_restore(f);
    return 0;
}

/* ── directories ──────────────────────────────────────────────────────────── */
static int find(tnode_t *d, const char *name, u32 len) {
    for (u32 i = 0; i < d->nents; i++)
        if (kstrlen(d->ents[i].name) == len && !kstrncmp(d->ents[i].name, name, len)) return (int)i;
    return -1;
}

static int t_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    u64 f = irq_save();
    int i = find(T(dir), name, len);
    if (i >= 0) { *out = T(dir)->ents[i].node; (*out)->refs++; }
    irq_restore(f);
    return i >= 0 ? 0 : -LX_ENOENT;
}

static int t_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    tnode_t *d = T(dir);
    static const u8 dt[] = { 0, LX_DT_REG, LX_DT_DIR, LX_DT_LNK, LX_DT_CHR, 1, 12 };
    u64 f = irq_save();
    u64 i = *cookie;
    int rc = 1;
    if (i < 2) { kstrncpy(name, i ? ".." : ".", LX_NAME_MAX); *ino = i && d->parent ? d->parent->n.ino : dir->ino; *dtype = LX_DT_DIR; }
    else if (i - 2 < d->nents) {
        lx_node_t *c = d->ents[i - 2].node;
        kstrncpy(name, d->ents[i - 2].name, LX_NAME_MAX);
        *ino = c->ino; *dtype = c->type <= LX_NT_SOCK ? dt[c->type] : 0;
    } else rc = 0;
    if (rc) (*cookie)++;
    irq_restore(f);
    return rc;
}

/* Link node under name in d (takes the reference). Lock held; name is kmalloc'd. */
static int link_in(tnode_t *d, char *name, lx_node_t *node) {
    if (d->nents == d->cap) {
        u32 cap = d->cap ? d->cap * 2 : 8;
        tent_t *ne = (tent_t *)kmalloc(cap * sizeof(tent_t));
        if (!ne) return -LX_ENOSPC;
        if (d->ents) { kmemcpy(ne, d->ents, d->nents * sizeof(tent_t)); kfree(d->ents); }
        d->ents = ne; d->cap = cap;
    }
    d->ents[d->nents].name = name; d->ents[d->nents].node = node; d->nents++;
    if (node->type == LX_NT_DIR) { d->n.nlink++; T(node)->parent = d; }
    d->n.mtime = d->n.ctime = now();
    return 0;
}
/* Remove entry i of d; returns its node (the reference passes to the caller). Lock held. */
static lx_node_t *unlink_at(tnode_t *d, u32 i) {
    lx_node_t *node = d->ents[i].node;
    kfree(d->ents[i].name);
    for (u32 j = i; j + 1 < d->nents; j++) d->ents[j] = d->ents[j + 1];
    d->nents--;
    if (node->type == LX_NT_DIR) { d->n.nlink--; T(node)->parent = 0; }
    d->n.mtime = d->n.ctime = now();
    return node;
}

static char *dupname(const char *name) {
    u32 len = (u32)kstrlen(name);
    char *s = (char *)kmalloc(len + 1);
    if (s) kmemcpy(s, name, len + 1);
    return s;
}

/* Make a node of type under name in dir; *out held when out is given. */
static int make(lx_node_t *dir, const char *name, u8 type, u32 mode, const cred_t *c, const char *target, lx_node_t **out) {
    tnode_t *t = tnew(type, mode, c, dir->dev);
    char *nm = dupname(name);
    char *tg = target ? dupname(target) : 0;
    if (!t || !nm || (target && !tg)) { if (t) kfree(t); if (nm) kfree(nm); if (tg) kfree(tg); return -LX_ENOSPC; }
    if (tg) { t->target = tg; t->n.size = kstrlen(tg); t->n.mode = 0777; }
    if (dir->mode & 02000) t->n.gid = dir->gid;          /* setgid directory */
    u64 f = irq_save();
    int rc = find(T(dir), name, (u32)kstrlen(name)) >= 0 ? -LX_EEXIST : dir->nlink == 0 ? -LX_ENOENT : 0;
    if (!rc) rc = link_in(T(dir), nm, &t->n);
    if (!rc && out) { t->n.refs++; *out = &t->n; }
    irq_restore(f);
    if (rc) { kfree(nm); t_release(&t->n); }
    return rc;
}
static int t_create(lx_node_t *dir, const char *name, u32 mode, const cred_t *c, lx_node_t **out) {
    return make(dir, name, LX_NT_REG, mode, c, 0, out);
}
static int t_mkdir(lx_node_t *dir, const char *name, u32 mode, const cred_t *c) {
    return make(dir, name, LX_NT_DIR, mode, c, 0, 0);
}
static int t_mknod(lx_node_t *dir, const char *name, u8 type, u32 mode, const cred_t *c, lx_node_t **out) {
    return make(dir, name, type, mode, c, 0, out);
}
static int t_symlink(lx_node_t *dir, const char *name, const char *target, const cred_t *c) {
    return make(dir, name, LX_NT_LNK, 0777, c, target, 0);
}
static int t_link(lx_node_t *dir, const char *name, lx_node_t *node) {
    char *nm = dupname(name);
    if (!nm) return -LX_ENOSPC;
    u64 f = irq_save();
    int rc = find(T(dir), name, (u32)kstrlen(name)) >= 0 ? -LX_EEXIST : dir->nlink == 0 || node->nlink == 0 ? -LX_ENOENT : link_in(T(dir), nm, node);
    if (!rc) { node->refs++; node->nlink++; node->ctime = now(); }
    irq_restore(f);
    if (rc) kfree(nm);
    return rc;
}
/* node lost one of its names. */
static void unnamed(lx_node_t *node) { node->nlink = node->type == LX_NT_DIR || !node->nlink ? 0 : node->nlink - 1; node->ctime = now(); }
static int t_readlink(lx_node_t *n, char *buf, u32 cap) {
    if (n->type != LX_NT_LNK || !T(n)->target) return -LX_EINVAL;
    kstrncpy(buf, T(n)->target, cap - 1);
    buf[cap - 1] = 0;
    return (int)kstrlen(buf);
}

static int t_remove(lx_node_t *dir, const char *name, bool want_dir) {
    tnode_t *d = T(dir);
    u64 f = irq_save();
    int i = find(d, name, (u32)kstrlen(name));
    int rc = i < 0 ? -LX_ENOENT : 0;
    lx_node_t *node = rc ? 0 : d->ents[i].node;
    if (!rc && want_dir && node->type != LX_NT_DIR) rc = -LX_ENOTDIR;
    if (!rc && !want_dir && node->type == LX_NT_DIR) rc = -LX_EISDIR;
    if (!rc && want_dir && T(node)->nents) rc = -LX_ENOTEMPTY;
    if (!rc) { unlink_at(d, (u32)i); unnamed(node); }
    irq_restore(f);
    if (!rc) lx_node_put(node);
    return rc;
}
static int t_unlink(lx_node_t *dir, const char *name) { return t_remove(dir, name, false); }
static int t_rmdir(lx_node_t *dir, const char *name) { return t_remove(dir, name, true); }

#define RENAME_NOREPLACE 1
static int t_rename(lx_node_t *odir, const char *oname, lx_node_t *ndir, const char *nname, u32 flags) {
    if (flags & ~(u32)RENAME_NOREPLACE) return -LX_EINVAL;
    char *nm = dupname(nname);
    if (!nm) return -LX_ENOSPC;
    tnode_t *od = T(odir), *nd = T(ndir);
    lx_node_t *gone = 0;
    u64 f = irq_save();
    int oi = find(od, oname, (u32)kstrlen(oname));
    int rc = oi < 0 ? -LX_ENOENT : 0;
    lx_node_t *node = rc ? 0 : od->ents[oi].node;
    if (!rc && node->type == LX_NT_DIR)                     /* not into itself or below it */
        for (tnode_t *a = nd; a; a = a->parent) if (&a->n == node) { rc = -LX_EINVAL; break; }
    int ni = rc ? -1 : find(nd, nname, (u32)kstrlen(nname));
    if (!rc && ni >= 0) {
        lx_node_t *old = nd->ents[ni].node;
        if (old == node) { irq_restore(f); kfree(nm); return 0; }   /* two names for one node: nothing to do */
        if (flags & RENAME_NOREPLACE) rc = -LX_EEXIST;
        else if (node->type == LX_NT_DIR && old->type != LX_NT_DIR) rc = -LX_ENOTDIR;
        else if (node->type != LX_NT_DIR && old->type == LX_NT_DIR) rc = -LX_EISDIR;
        else if (old->type == LX_NT_DIR && T(old)->nents) rc = -LX_ENOTEMPTY;
        if (!rc) { gone = unlink_at(nd, (u32)ni); unnamed(gone); if (od == nd && ni < oi) oi--; }
    }
    if (!rc) {
        node = unlink_at(od, (u32)oi);
        rc = link_in(nd, nm, node);
        if (rc) { lx_node_put(node); }              /* out of memory for the entry: the file is lost, as a failed unlink+link */
        else { nm = 0; node->ctime = now(); }
    }
    irq_restore(f);
    if (nm) kfree(nm);
    if (gone) lx_node_put(gone);
    return rc;
}

static int t_setattr(lx_node_t *n, const lx_attr_t *a) {
    u64 f = irq_save();
    if (a->valid & LX_ATTR_MODE) n->mode = a->mode & 07777;
    if (a->valid & LX_ATTR_UID) n->uid = a->uid;
    if (a->valid & LX_ATTR_GID) n->gid = a->gid;
    if (a->valid & LX_ATTR_ATIME) n->atime = a->atime;
    if (a->valid & LX_ATTR_MTIME) n->mtime = a->mtime;
    n->ctime = now();
    irq_restore(f);
    return 0;
}

static const lx_node_ops_t tmp_ops = {
    .read = t_read, .write = t_write, .lookup = t_lookup, .readdir = t_readdir, .readlink = t_readlink,
    .getpage = t_getpage, .release = t_release,
    .create = t_create, .mkdir = t_mkdir, .unlink = t_unlink, .rmdir = t_rmdir, .rename = t_rename,
    .link = t_link, .symlink = t_symlink, .mknod = t_mknod, .truncate = t_truncate, .setattr = t_setattr,
};

/* A fresh, empty tmpfs; its root directory, held. */
lx_node_t *lx_fs_tmp_new(u32 mode, u32 uid, u32 gid) {
    u64 f = irq_save(); u32 dev = 0x0f10 + s_dev++; irq_restore(f);
    tnode_t *t = tnew(LX_NT_DIR, mode, 0, dev);
    if (!t) return 0;
    t->n.uid = uid; t->n.gid = gid;
    return &t->n;
}
lx_node_t *lx_fs_tmp_file(u32 uid, u32 gid) {
    static u32 s_memdev;
    if (!s_memdev) s_memdev = ++s_dev + 0x100;
    tnode_t *t = tnew(LX_NT_REG, 0777, 0, s_memdev);
    if (!t) return 0;
    t->n.uid = uid; t->n.gid = gid; t->n.nlink = 0;
    return &t->n;
}
