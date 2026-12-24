/* CareOS kernel/linux/lx_fs_disk.c -- the CareOS-Linux disk as guest nodes.
 * Read-only, but for the folders lx_fs_home.c takes over. One node per inode,
 * kept in a cache for good (ruling P3); file contents come through the page cache, so read() and
 * mmap share the same frames. */
#include "lx.h"
#include "lx_vfs.h"
#include "pcache.h"
#include "pageref.h"

#define DISK_DEV   0x0810u              /* 8:16, "sdb" */
#define DISK_KEY   (1ULL << 48)
#define ICACHE     2048u

typedef struct dnode { lx_node_t n; ext2v_inode_t in; struct dnode *next; } dnode_t;
static dnode_t *s_ic[ICACHE];

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static const lx_node_ops_t disk_ops;

static u8 type_of(u16 mode) {
    switch (mode & 0170000) {
    case 0040000: return LX_NT_DIR;
    case 0120000: return LX_NT_LNK;
    case 0020000: return LX_NT_CHR;
    case 0010000: return LX_NT_FIFO;
    case 0140000: return LX_NT_SOCK;
    default:      return LX_NT_REG;
    }
}

/* The node of inode ino, held. */
static int node_get(u32 ino, lx_node_t **out) {
    u32 b = ino % ICACHE;
    u64 f = irq_save();
    for (dnode_t *d = s_ic[b]; d; d = d->next)
        if (d->in.ino == ino) { d->n.refs++; irq_restore(f); *out = &d->n; return 0; }
    irq_restore(f);
    dnode_t *d = (dnode_t *)kmalloc(sizeof *d);
    if (!d) return -LX_ENOMEM;
    kmemset(d, 0, sizeof *d);
    lxdisk_lock();
    int rc = ext2v_inode(lxdisk_volume(), ino, &d->in);
    lxdisk_unlock();
    if (rc) { kfree(d); return rc; }
    lx_node_t *n = &d->n;
    n->refs = 2;                                         /* the cache's and the caller's */
    n->cached = true;
    n->type = type_of(d->in.mode);
    n->mode = d->in.mode & 07777;
    n->uid = d->in.uid; n->gid = d->in.gid; n->nlink = d->in.links;
    n->size = d->in.size; n->ino = ino; n->dev = DISK_DEV;
    n->atime = d->in.atime; n->mtime = d->in.mtime; n->ctime = d->in.ctime;
    n->ops = &disk_ops; n->priv = &d->in;
    f = irq_save();
    for (dnode_t *o = s_ic[b]; o; o = o->next)           /* another task made it meanwhile */
        if (o->in.ino == ino) { o->n.refs++; irq_restore(f); kfree(d); *out = &o->n; return 0; }
    d->next = s_ic[b]; s_ic[b] = d;
    irq_restore(f);
    *out = n;
    return 0;
}

#define DISK_KEY_OF(in) (DISK_KEY | (in)->ino)
#ifdef CAREOS_QA_WL
u32 lx_qa_ahead = 64;                                    /* 16, 32, 64: compared by desk/twice.txt */
#define AHEAD lx_qa_ahead
#else
#define AHEAD 64u                                        /* pages: what one command to the disk moves */
#endif
typedef struct { const u8 *b; u64 first; } ahead_t;
static int from_ahead(void *obj, u64 index, u8 *page) { const ahead_t *a = (const ahead_t *)obj; kmemcpy(page, a->b + (index - a->first) * PAGE_SIZE, PAGE_SIZE); return 0; }
/* Page index lies in block b, and its neighbours of the same 256 KiB mostly next
 * to it: all of them in one go, or a program that starts asks the disk ten
 * thousand times. false: not possible, the page is to be read alone. */
static bool fill_ahead(ext2v_inode_t *in, u64 index, u64 b, u8 *page) {
    ext2v_t *v = lxdisk_volume();
    u64 lo = index, hi = index + 1, pages = (in->size + PAGE_SIZE - 1) / PAGE_SIZE, from = index & ~(u64)(AHEAD - 1), to = from + AHEAD, q;
    if (to > pages) to = pages;
    if (hi >= to && lo <= from) return false;
    if (pmm_free_count() < 2 * PC_RESERVE_FRAMES) return false;
    lxdisk_lock();
    while (lo > from && !pc_has(DISK_KEY_OF(in), lo - 1) && ext2v_bmap(v, in, lo - 1, &q) >= 0 && q && q + (index - lo + 1) == b) lo--;
    while (hi < to && !pc_has(DISK_KEY_OF(in), hi) && ext2v_bmap(v, in, hi, &q) >= 0 && q == b + (hi - index)) hi++;
    lxdisk_unlock();
    u32 n = (u32)(hi - lo);
    u8 *buf = n > 1 ? (u8 *)kmalloc(n * PAGE_SIZE) : 0;
    if (!buf) return false;
    bool ok = lxdisk_read((b - (index - lo)) * PAGE_SIZE, n * PAGE_SIZE, buf) >= 0;
    if (ok) {
        u64 end = in->size - lo * PAGE_SIZE;
        if (end < n * PAGE_SIZE) kmemset(buf + end, 0, (size_t)(n * PAGE_SIZE - end));
        kmemcpy(page, buf + (index - lo) * PAGE_SIZE, PAGE_SIZE);
        ahead_t a = { buf, lo };
        for (u64 i = lo; i < hi; i++) if (i != index) { u32 fr = pc_get(DISK_KEY_OF(in), i, from_ahead, &a); if (fr != PC_FAIL) page_ref_put(fr); }
    }
    kfree(buf);
    return ok;
}

static int fill(void *obj, u64 index, u8 *page) {
    ext2v_inode_t *in = (ext2v_inode_t *)obj;
    ext2v_t *v = lxdisk_volume();
    u64 at = index * PAGE_SIZE, b = 0, end = in->size > at ? in->size - at : 0;
    kmemset(page, 0, PAGE_SIZE);
    if (!end) return 0;
    lxdisk_lock();
    bool whole = ext2v_block_size(v) == PAGE_SIZE;
    i64 r = whole ? ext2v_bmap(v, in, index, &b) : ext2v_read(v, in, at, page, PAGE_SIZE);
    lxdisk_unlock();                                     /* the contents never change: read without holding others up */
    if (r >= 0 && whole && b && fill_ahead(in, index, b, page)) return 0;
    if (r >= 0 && whole && b) {
        r = lxdisk_read(b * PAGE_SIZE, PAGE_SIZE, page);
        if (end < PAGE_SIZE) kmemset(page + end, 0, (size_t)(PAGE_SIZE - end));
    }
    return r < 0 ? (int)r : 0;
}

static u32 d_getpage(lx_node_t *n, u64 index) {
    ext2v_inode_t *in = (ext2v_inode_t *)n->priv;
    return pc_get(DISK_KEY | in->ino, index, fill, in);
}

static i64 d_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    if (n->type == LX_NT_DIR) return -LX_EISDIR;
    if (off >= n->size) return 0;
    if (len > n->size - off) len = n->size - off;
    u8 *dst = (u8 *)kbuf;
    u64 done = 0;
    while (done < len) {
        u64 pos = off + done;
        u32 fr = d_getpage(n, pos / PAGE_SIZE);
        if (fr == PC_FAIL) return done ? (i64)done : -LX_EIO;
        u32 in = (u32)(pos % PAGE_SIZE);
        u64 k = PAGE_SIZE - in < len - done ? PAGE_SIZE - in : len - done;
        kmemcpy(dst + done, (u8 *)(uintptr_t)((u64)fr * PAGE_SIZE) + in, (size_t)k);
        page_ref_put(fr);
        done += k;
    }
    return (i64)done;
}

static int d_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    u32 ino;
    lxdisk_lock();
    int rc = ext2v_lookup(lxdisk_volume(), (ext2v_inode_t *)dir->priv, name, len, &ino);
    lxdisk_unlock();
    return rc ? rc : node_get(ino, out);
}

static int d_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    u32 i;
    lxdisk_lock();
    int rc = ext2v_readdir(lxdisk_volume(), (ext2v_inode_t *)dir->priv, cookie, name, &i, dtype);
    lxdisk_unlock();
    if (rc == 1) *ino = i;
    return rc;
}

static int d_readlink(lx_node_t *n, char *buf, u32 cap) {
    if (n->type != LX_NT_LNK) return -LX_EINVAL;
    lxdisk_lock();
    int rc = ext2v_readlink(lxdisk_volume(), (ext2v_inode_t *)n->priv, buf, cap);
    lxdisk_unlock();
    return rc;
}

static const lx_node_ops_t disk_ops = {
    .read = d_read, .lookup = d_lookup, .readdir = d_readdir, .readlink = d_readlink, .getpage = d_getpage,
};

lx_node_t *lx_fs_disk_root(void) {
    if (!lxdisk_volume()) return 0;
    lx_node_t *n;
    return node_get(EXT2V_ROOT, &n) ? 0 : n;
}
