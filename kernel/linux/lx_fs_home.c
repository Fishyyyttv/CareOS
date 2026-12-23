/* CareOS kernel/linux/lx_fs_home.c -- the folders of the Linux disk that
 * programs write to: /home, /root and /apps (the rest of the disk stays as it was
 * made, lx_fs_disk.c).
 *
 * One node per inode in use, or used not long ago. A file's pages are frames
 * the node owns, as in tmpfs, so MAP_SHARED writes are the file; a page newer
 * than the disk is marked. Everything new goes to the disk together (flush):
 * first contents, then a commit of the volume's structure (ext2w.h). That
 * happens on fsync, some seconds after a change, when much is waiting, and at
 * shutdown; a power cut leaves the state of the last one. A page's block is
 * chosen when the page is first written, so a full disk is heard of by the
 * write that fills it.
 *
 * The volume's lock (lxdisk_lock) covers everything here that may touch the
 * disk; interrupts off covers page trees, reference counts and the node table. */
#include "lx.h"
#include "lx_vfs.h"
#include "lx_pgtree.h"
#include "pcache.h"
#include "pageref.h"
#include "blk.h"

#define BUCKETS     1024u
#define NODES_KEPT  2048u              /* nodes nobody uses are let go past this many */
#define DIRTY_MAX   16384u             /* 64 MiB waiting: the writer writes it itself */
#define FLUSH_MS    5000u
#define RUN         32u                /* pages per disk write */

typedef struct hnode { lx_node_t n; ext2v_inode_t in; struct hnode *next; lx_pgtree_t pg; bool changed; } hnode_t;
#define H(n) ((hnode_t *)(n))

static ext2w_t *s_w;
static hnode_t *s_tab[BUCKETS];
static u32 s_nodes, s_dirty;           /* s_dirty: pages waiting, over all files */
static u32 s_kept;                     /* of them still there after a flush: mapped, they count as changed for good */
static u32 s_changed;                  /* nodes put() has not seen yet: a block each for the next commit */
static volatile bool s_waiting; static u32 s_since;
static bool s_told;
static u8 *s_run;
static u32 s_making;                    /* an inode that has no node yet */

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }
static u8 *mem(u32 fr) { return (u8 *)(uintptr_t)((u64)fr * PAGE_SIZE); }
static u32 now(void) { return (u32)(lx_realtime_ms() / 1000); }
static void waiting(void) { if (!s_waiting) { s_since = timer_ms(); s_waiting = true; } }
static const lx_node_ops_t home_ops;
static void changed(hnode_t *h, bool yes) { if (h->changed != yes) { h->changed = yes; s_changed += yes ? 1u : ~0u; } }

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
static u8 dt_of(u8 type) { static const u8 dt[] = { 0, LX_DT_REG, LX_DT_DIR, LX_DT_LNK, LX_DT_CHR, LX_DT_FIFO, LX_DT_SOCK }; return dt[type]; }

/* ── nodes (lock held) ────────────────────────────────────────────────────── */
static hnode_t *node_make(const ext2v_inode_t *in) {
    hnode_t *h = (hnode_t *)kmalloc(sizeof *h);
    if (!h) return 0;
    kmemset(h, 0, sizeof *h);
    lx_node_t *n = &h->n;
    h->in = *in;
    n->refs = 1; n->cached = true;                       /* refs 0: nobody has it; the table does */
    n->type = type_of(in->mode); n->mode = in->mode & 07777;
    n->uid = in->uid; n->gid = in->gid; n->nlink = in->links;
    n->size = in->size; n->ino = in->ino; n->dev = LX_DEV_HOME;
    n->atime = in->atime; n->mtime = in->mtime; n->ctime = in->ctime;
    n->ops = &home_ops; n->shared_ok = n->type == LX_NT_REG;
    u64 f = irq_save();
    h->next = s_tab[in->ino % BUCKETS]; s_tab[in->ino % BUCKETS] = h; s_nodes++;
    irq_restore(f);
    return h;
}
static hnode_t *node_find(u32 ino) {                      /* held */
    u64 f = irq_save();
    hnode_t *h = s_tab[ino % BUCKETS];
    while (h && h->in.ino != ino) h = h->next;
    if (h) h->n.refs++;
    irq_restore(f);
    return h;
}
static int node_get(u32 ino, lx_node_t **out) {
    hnode_t *h = node_find(ino); ext2v_inode_t in;
    if (!h) {
        int rc = ext2v_inode(ext2w_volume(s_w), ino, &in);
        if (rc) return rc;
        if (!(h = node_make(&in))) return -LX_ENOMEM;
    }
    *out = &h->n;
    return 0;
}
/* Interrupts off, refs 0: out of the table and gone, with its pages. */
static void node_end(hnode_t *h) {
    hnode_t **p = &s_tab[h->in.ino % BUCKETS];
    while (*p != h) p = &(*p)->next;
    *p = h->next; s_nodes--;
    s_dirty -= h->pg.dirty; changed(h, false);
    lx_pg_drop(&h->pg, 0);
    if (h->n.name) kfree(h->n.name);
    kfree(h);
}
/* The node's fields into the volume. */
static int put(hnode_t *h) {
    lx_node_t *n = &h->n;
    h->in.mode = (u16)((h->in.mode & 0170000) | (n->mode & 07777));
    h->in.uid = n->uid; h->in.gid = n->gid; h->in.links = (u16)n->nlink;
    h->in.atime = (u32)n->atime; h->in.mtime = (u32)n->mtime; h->in.ctime = (u32)n->ctime;
    if (n->type == LX_NT_REG) h->in.size = n->size; else n->size = h->in.size;
    changed(h, false);
    waiting();
    return ext2w_put_inode(s_w, &h->in);
}

/* ── to the disk (lock held) ──────────────────────────────────────────────── */
static int write_pages(hnode_t *h) {
    ext2v_t *v = ext2w_volume(s_w);
    u64 i = 0, first = 0, blk = 0; u32 n = 0; int rc = 0;
    for (;;) {
        u64 f = irq_save();
        u32 s = lx_pg_next(&h->pg, &i, LX_PG_DIRTY), fr = LX_PG_FRAME(s);
        if (s) page_ref_get(fr);
        irq_restore(f);
        u64 b = 0;
        if (s && ext2v_bmap(v, &h->in, i, &b)) { rc = -LX_EIO; b = 0; }
        if (n && (!s || n == RUN || i != first + n || b != blk + n)) {
            if (lxdisk_write(blk * PAGE_SIZE, n * PAGE_SIZE, s_run)) rc = -LX_EIO;
            n = 0;
        }
        if (!s) return rc;
        f = irq_save();
        u32 *sl = lx_pg_slot(&h->pg, i, false);
        if (b && sl && LX_PG_FRAME(*sl) == fr) {
            u64 end = h->n.size > i * PAGE_SIZE ? h->n.size - i * PAGE_SIZE : 0;
            u8 *to = s_run + n * PAGE_SIZE;
            kmemcpy(to, mem(fr), PAGE_SIZE);
            if (end < PAGE_SIZE) kmemset(to + end, 0, (size_t)(PAGE_SIZE - end));
            if (!n) { first = i; blk = b; }
            n++;
        }
        /* Clean now, unless a program has it mapped and may be writing. */
        if (sl && (*sl & LX_PG_DIRTY) && LX_PG_FRAME(*sl) == fr && !(h->n.shmap && page_ref_count(fr) > 2)) { *sl &= ~LX_PG_DIRTY; h->pg.dirty--; s_dirty--; }
        irq_restore(f);
        page_ref_put(fr);
        i++;
    }
}
static int flush(void) {
    static u32 orphans[EXT2W_ORPHANS]; u32 no = 0; int rc = 0;
    if (!ext2w_writable(s_w)) return -LX_EIO;
    if (s_making) orphans[no++] = s_making;
    s_waiting = false;
    for (u32 b = 0; b < BUCKETS && !rc; b++) for (hnode_t **p = &s_tab[b], *h; (h = *p) && !rc;) {
        u64 f = irq_save();
        bool gone = !h->n.nlink && !h->n.refs;
        if (gone) h->n.refs = 1;                          /* nobody can find it any more: ours */
        irq_restore(f);
        if (gone) {
            rc = ext2w_free_inode(s_w, &h->in, now());
            f = irq_save(); node_end(h); irq_restore(f);
            continue;
        }
        if (h->pg.dirty && (rc = write_pages(h))) ext2w_give_up(s_w);      /* as after a failed commit: no later one may say all is well */
        if (!rc && h->changed) rc = put(h);
        if (!h->n.nlink && no < EXT2W_ORPHANS) orphans[no++] = h->in.ino;
        p = &h->next;
    }
    s_waiting = false; s_kept = s_dirty;
    if (!rc) rc = ext2w_commit(s_w, orphans, no);
    if (rc) waiting();
    if (rc && !ext2w_writable(s_w) && !s_told) { s_told = true; serial_write("[linux] the disk does not take writes any more: files in the home folder are as last saved\n"); }
    return rc;
}
/* After every change: not too much may wait. */
static int settle(int rc) {
    if (s_kept > s_dirty) s_kept = s_dirty;
    if (ext2w_writable(s_w) && (ext2w_pending(s_w) + s_changed > EXT2W_FULL / 2 || s_dirty - s_kept > DIRTY_MAX)) flush();
    lxdisk_unlock();
    return rc;
}
static bool s_stopped;
static bool writable(void) { return ext2w_writable(s_w); }
/* Out of room, perhaps only until what was deleted is off the disk: once more after a flush. */
#define ROOM(rc, call) do { if (((rc) = (call)) == -LX_ENOSPC && !flush()) (rc) = (call); } while (0)

/* ── pages ────────────────────────────────────────────────────────────────── */
/* Page i in memory (lock held): its frame with a reference for the caller, or ~0. mark: it is about to be written. */
static u32 have(hnode_t *h, u64 i) { u64 f = irq_save(); u32 *s = lx_pg_slot(&h->pg, i, false), fr = s ? LX_PG_FRAME(*s) : 0; irq_restore(f); return fr; }
/* Page i lies in block b. How many from it on to read together: more than one if
 * the one before it is in memory (a file read from start to end). */
static u32 run_of(hnode_t *h, u64 i, u64 b) {
    u64 pages = (h->n.size + PAGE_SIZE - 1) / PAGE_SIZE, q; u32 n = 1;
    if ((i && !have(h, i - 1)) || !lx_can_commit(64 * PAGE_SIZE)) return 1;
    while (n < RUN && i + n < pages && !have(h, i + n) && !ext2v_bmap(ext2w_volume(s_w), &h->in, i + n, &q) && q == b + n) n++;
    return n;
}
/* s_run holds n pages from i on; the first is the caller's business. */
static void keep_run(hnode_t *h, u64 i, u32 n) {
    for (u32 k = 1; k < n; k++) {
        u32 fr = pmm_alloc_frame_high();
        if (fr == ~0u) return;
        page_ref_get(fr);
        kmemcpy(mem(fr), s_run + k * PAGE_SIZE, PAGE_SIZE);
        u64 end = h->n.size > (i + k) * PAGE_SIZE ? h->n.size - (i + k) * PAGE_SIZE : 0;
        if (end < PAGE_SIZE) kmemset(mem(fr) + end, 0, (size_t)(PAGE_SIZE - end));
        u64 f = irq_save();
        u32 *s = lx_pg_slot(&h->pg, i + k, true);
        if (s && !*s) { *s = fr; h->pg.pages++; fr = ~0u; }
        irq_restore(f);
        if (fr != ~0u) page_ref_put(fr);
    }
}
static u32 page_in(hnode_t *h, u64 i, bool mark) {
    u64 f = irq_save();
    u32 *s = lx_pg_slot(&h->pg, i, false), fr = s ? LX_PG_FRAME(*s) : 0;
    if (!fr) {
        irq_restore(f);
        if (!lx_can_commit(2 * PAGE_SIZE)) return ~0u;
        if ((fr = pmm_alloc_frame_high()) == ~0u) return ~0u;
        page_ref_get(fr);
        u64 b = 0;
        int rc = i * PAGE_SIZE < h->in.size || h->in.blocks512 ? ext2v_bmap(ext2w_volume(s_w), &h->in, i, &b) : 0;
        u32 n = !rc && b ? run_of(h, i, b) : 0;
        if (n > 1) { rc = lxdisk_read(b * PAGE_SIZE, n * PAGE_SIZE, s_run); if (!rc) { kmemcpy(mem(fr), s_run, PAGE_SIZE); keep_run(h, i, n); } }
        else if (n) rc = lxdisk_read(b * PAGE_SIZE, PAGE_SIZE, mem(fr)); else kmemset(mem(fr), 0, PAGE_SIZE);
        u64 end = h->n.size > i * PAGE_SIZE ? h->n.size - i * PAGE_SIZE : 0;
        if (end < PAGE_SIZE) kmemset(mem(fr) + end, 0, (size_t)(PAGE_SIZE - end));
        f = irq_save();
        s = rc ? 0 : lx_pg_slot(&h->pg, i, true);
        if (!s) { irq_restore(f); page_ref_put(fr); return ~0u; }
        *s = fr; h->pg.pages++;                           /* nobody else put one there: we have the lock */
    }
    if (mark && !(*s & LX_PG_DIRTY)) { *s |= LX_PG_DIRTY; h->pg.dirty++; s_dirty++; }
    page_ref_get(fr);
    irq_restore(f);
    return fr;
}
/* As page_in, for writing: marked, and with a block to go to. */
static int page_out(hnode_t *h, u64 i, u32 *fr) {
    u64 f = irq_save();
    u32 *s = lx_pg_slot(&h->pg, i, false); bool had = s && (*s & LX_PG_DIRTY);
    irq_restore(f);
    if ((*fr = page_in(h, i, true)) == ~0u) return -LX_ENOMEM;
    waiting();
    u64 b; int rc = 0;
    if (!had) ROOM(rc, ext2w_block(s_w, &h->in, i, &b, 0));
    f = irq_save();                                       /* the flush in ROOM may have unmarked it; one without a block is not to be kept */
    s = lx_pg_slot(&h->pg, i, false);
    if (s && *s && !(*s & LX_PG_DIRTY) == !rc) { *s ^= LX_PG_DIRTY; if (rc) { h->pg.dirty--; s_dirty--; } else { h->pg.dirty++; s_dirty++; } }
    irq_restore(f);
    if (rc) page_ref_put(*fr);
    return rc;
}

static i64 h_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    if (n->type == LX_NT_DIR) return -LX_EISDIR;
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    for (u64 done = 0;;) {
        u64 pos = off + done, in = pos % PAGE_SIZE;
        if (done >= len || pos >= n->size) return (i64)done;
        u64 k = PAGE_SIZE - in < len - done ? PAGE_SIZE - in : len - done;
        if (k > n->size - pos) k = n->size - pos;
        u64 f = irq_save();
        u32 *s = lx_pg_slot(&H(n)->pg, pos / PAGE_SIZE, false), fr = s ? LX_PG_FRAME(*s) : 0;
        if (fr) page_ref_get(fr);
        irq_restore(f);
        if (!fr) { lxdisk_lock(); fr = page_in(H(n), pos / PAGE_SIZE, false); lxdisk_unlock(); }
        if (fr == ~0u && !lx_can_commit(2 * PAGE_SIZE) && lx_oom()) continue;
        if (fr == ~0u) return done ? (i64)done : -LX_EIO;
        kmemcpy((u8 *)kbuf + done, mem(fr) + in, (size_t)k);
        page_ref_put(fr);
        done += k;
    }
}
static i64 h_write(lx_node_t *n, u64 off, const void *kbuf, u64 len) {
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    if (off + len < off || off + len > (1ULL << 40)) return -LX_EFBIG;
    if (!writable()) return -LX_EIO;
    u64 done = 0; int rc = 0;
again:
    lxdisk_lock();
    changed(H(n), true);
    while (done < len) {
        u64 pos = off + done, in = pos % PAGE_SIZE; u32 fr;
        u64 k = PAGE_SIZE - in < len - done ? PAGE_SIZE - in : len - done;
        if ((rc = page_out(H(n), pos / PAGE_SIZE, &fr))) break;
        kmemcpy(mem(fr) + in, (const u8 *)kbuf + done, (size_t)k);
        page_ref_put(fr);
        done += k;
        if (off + done > n->size) n->size = off + done;
    }
    if (done) n->mtime = n->ctime = now();
    settle(0);
    if (rc == -LX_ENOMEM && !lx_can_commit(2 * PAGE_SIZE) && lx_oom()) { rc = 0; goto again; }
    return done || !len ? (i64)done : rc;
}
/* A page to map. Written through a shared mapping it changes without a word to us: it counts as changed from here on. */
static u32 h_getpage(lx_node_t *n, u64 i) {
    if (n->type != LX_NT_REG) return ~0u;
    u32 fr;
    lxdisk_lock();
    if (n->shmap && writable()) { if (page_out(H(n), i, &fr)) fr = ~0u; else n->mtime = now(), changed(H(n), true); }
    else fr = page_in(H(n), i, false);
    settle(0);
    return fr;
}
static int h_truncate(lx_node_t *n, u64 size) {
    hnode_t *h = H(n); int rc = 0; u32 fr;
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    if (size > (1ULL << 40)) return -LX_EFBIG;
    lxdisk_lock();
    u64 b = 0;
    if (size < n->size && size % PAGE_SIZE && !ext2v_bmap(ext2w_volume(s_w), &h->in, size / PAGE_SIZE, &b) && b && !(rc = page_out(h, size / PAGE_SIZE, &fr))) {
        kmemset(mem(fr) + size % PAGE_SIZE, 0, PAGE_SIZE - size % PAGE_SIZE);     /* the cut page's tail reads as zeroes */
        page_ref_put(fr);
    }
    if (!rc) rc = ext2w_truncate(s_w, &h->in, size);
    if (!rc) {
        u64 f = irq_save();
        u32 was = h->pg.dirty;
        lx_pg_drop(&h->pg, (size + PAGE_SIZE - 1) / PAGE_SIZE);
        s_dirty -= was - h->pg.dirty;
        n->size = size;
        irq_restore(f);
        n->mtime = n->ctime = now();
        rc = put(h);
    }
    return settle(rc);
}
static int h_sync(lx_node_t *n) {
    (void)n;
    lxdisk_lock();
    int rc = flush();
    lxdisk_unlock();
    return rc;
}

/* ── folders ──────────────────────────────────────────────────────────────── */
static int look(lx_node_t *dir, const char *name, u32 len, u32 *ino) { return ext2w_lookup(s_w, &H(dir)->in, name, len, ino); }
static int touch(lx_node_t *n) { n->mtime = n->ctime = now(); return put(H(n)); }

static int h_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    if (dir->type != LX_NT_DIR) return -LX_ENOTDIR;
    u32 ino;
    lxdisk_lock();
    int rc = look(dir, name, len, &ino);
    if (!rc) rc = node_get(ino, out);
    lxdisk_unlock();
    return rc;
}
static int h_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    u32 i;
    lxdisk_lock();
    int rc = ext2w_dir_seek(s_w, &H(dir)->in, cookie);     /* what it stopped before may be gone */
    if (!rc) rc = ext2v_readdir(ext2w_volume(s_w), &H(dir)->in, cookie, name, &i, dtype);
    lxdisk_unlock();
    if (rc == 1) *ino = i;
    return rc;
}
static int h_readlink(lx_node_t *n, char *buf, u32 cap) {
    if (n->type != LX_NT_LNK) return -LX_EINVAL;
    lxdisk_lock();
    int rc = ext2v_readlink(ext2w_volume(s_w), &H(n)->in, buf, cap);
    lxdisk_unlock();
    return rc;
}

#define LINKS 32000u                                    /* as ext2: the count has 16 bits */
/* A new thing under name in dir; *out held when out is given. */
static int make(lx_node_t *dir, const char *name, u8 type, u32 mode, const cred_t *c, const char *target, lx_node_t **out) {
    static const u32 fmt[] = { 0, 0100000, 0040000, 0120000, 0020000, 0010000, 0140000 };
    hnode_t *d = H(dir), *h = 0; ext2v_inode_t in; u32 len = (u32)kstrlen(name), ino, t = now(); int rc;
    lxdisk_lock();
    if (!writable()) return settle(-LX_EROFS);
    if (!dir->nlink) return settle(-LX_ENOENT);
    if ((rc = look(dir, name, len, &ino)) != -LX_ENOENT) return settle(rc ? rc : -LX_EEXIST);
    if (type == LX_NT_DIR && dir->nlink >= LINKS) return settle(-LX_EMLINK);
    ROOM(rc, ext2w_new_inode(s_w, &d->in, (u16)(fmt[type] | (type == LX_NT_LNK ? 0777 : mode & 07777)), c ? c->euid : 0,
                             dir->mode & 02000 ? dir->gid : c ? c->egid : 0, t, &in));
    if (rc) return settle(rc);
    s_making = in.ino;
    if (target) ROOM(rc, ext2w_symlink(s_w, &in, target, (u32)kstrlen(target)));
    if (!rc && type == LX_NT_DIR) ROOM(rc, ext2w_dir_init(s_w, &in, d->in.ino));
    if (!rc && !(h = node_make(&in))) rc = -LX_ENOMEM;
    s_making = 0;
    if (!rc) ROOM(rc, ext2w_dir_add(s_w, &d->in, name, len, in.ino, dt_of(type)));
    if (rc) {
        if (h) { u64 f = irq_save(); node_end(h); irq_restore(f); }
        ext2w_free_inode(s_w, &in, t);
        return settle(rc);
    }
    h->n.nlink = type == LX_NT_DIR ? 2 : 1;
    if (type == LX_NT_DIR) dir->nlink++;
    if (!(rc = put(h))) rc = touch(dir);
    if (!rc && out) *out = &h->n; else lx_node_put(&h->n);
    return settle(rc);
}
static int h_create(lx_node_t *dir, const char *name, u32 mode, const cred_t *c, lx_node_t **out) { return make(dir, name, LX_NT_REG, mode, c, 0, out); }
static int h_mkdir(lx_node_t *dir, const char *name, u32 mode, const cred_t *c) { return make(dir, name, LX_NT_DIR, mode, c, 0, 0); }
static int h_mknod(lx_node_t *dir, const char *name, u8 type, u32 mode, const cred_t *c, lx_node_t **out) { return make(dir, name, type, mode, c, 0, out); }
static int h_symlink(lx_node_t *dir, const char *name, const char *target, const cred_t *c) { return make(dir, name, LX_NT_LNK, 0777, c, target, 0); }

static int h_link(lx_node_t *dir, const char *name, lx_node_t *n) {
    u32 ino, len = (u32)kstrlen(name); int rc;
    lxdisk_lock();
    if (!writable()) return settle(-LX_EROFS);
    if (!dir->nlink || !n->nlink) return settle(-LX_ENOENT);
    if (n->nlink >= LINKS) return settle(-LX_EMLINK);
    if ((rc = look(dir, name, len, &ino)) != -LX_ENOENT) return settle(rc ? rc : -LX_EEXIST);
    ROOM(rc, ext2w_dir_add(s_w, &H(dir)->in, name, len, (u32)n->ino, dt_of(n->type)));
    if (!rc) { n->nlink++; n->ctime = now(); if (!(rc = put(H(n)))) rc = touch(dir); }
    return settle(rc);
}
/* n lost a name (the last one: flush frees it once nobody has it open). */
static int unnamed(lx_node_t *n) {
    n->nlink = n->type == LX_NT_DIR || !n->nlink ? 0 : n->nlink - 1;
    n->ctime = now();
    return put(H(n));
}
static int h_remove(lx_node_t *dir, const char *name, bool want_dir) {
    u32 ino, len = (u32)kstrlen(name); lx_node_t *n = 0;
    lxdisk_lock();
    int rc = writable() ? look(dir, name, len, &ino) : -LX_EROFS;
    if (!rc) rc = node_get(ino, &n);
    if (!rc && want_dir && n->type != LX_NT_DIR) rc = -LX_ENOTDIR;
    if (!rc && !want_dir && n->type == LX_NT_DIR) rc = -LX_EISDIR;
    if (!rc && want_dir) { int e = ext2w_dir_empty(s_w, &H(n)->in); rc = e < 0 ? e : e ? 0 : -LX_ENOTEMPTY; }
    if (!rc) rc = ext2w_dir_del(s_w, &H(dir)->in, name, len);
    if (!rc) { if (want_dir) dir->nlink--; if (!(rc = unnamed(n))) rc = touch(dir); }
    if (n) lx_node_put(n);
    return settle(rc);
}
static int h_unlink(lx_node_t *dir, const char *name) { return h_remove(dir, name, false); }
static int h_rmdir(lx_node_t *dir, const char *name) { return h_remove(dir, name, true); }

/* want: only if nn still is that file, unchanged since mtime, and nobody but the caller has it. */
static int rename_as(lx_node_t *od, const char *on, lx_node_t *nd, const char *nn, u32 flags, const lx_node_t *want, i64 mtime) {
    if (flags & ~1u) return -LX_EINVAL;                    /* RENAME_NOREPLACE */
    ext2v_t *v = ext2w_volume(s_w);
    u32 ino, was, ol = (u32)kstrlen(on), nl = (u32)kstrlen(nn); lx_node_t *n = 0, *old = 0;
    lxdisk_lock();
    int rc = writable() ? look(od, on, ol, &ino) : -LX_EROFS;
    if (!rc) rc = node_get(ino, &n);
    if (!rc && !nd->nlink) rc = -LX_ENOENT;
    bool folder = !rc && n->type == LX_NT_DIR;
    for (u32 at = (u32)nd->ino, up; folder && !rc && at != EXT2V_ROOT; at = up) {        /* not into itself or below it */
        ext2v_inode_t in;
        if (at == ino) rc = -LX_EINVAL;
        else if (!(rc = ext2v_inode(v, at, &in))) rc = ext2w_lookup(s_w, &in, "..", 2, &up);
    }
    if (!rc) {
        rc = look(nd, nn, nl, &was);
        if (rc == -LX_ENOENT) rc = 0;
        else if (!rc) rc = node_get(was, &old);
    }
    if (!rc && want && (old != want || want->refs != 2 || want->mtime != mtime)) rc = -LX_EEXIST;      /* 2: the caller and old */
    if (!rc && folder && !old && od != nd && nd->nlink >= LINKS) rc = -LX_EMLINK;
    if (!rc && old == n) { lx_node_put(old); lx_node_put(n); return settle(flags & 1 ? -LX_EEXIST : 0); }       /* two names for one file: nothing to do */
    if (!rc && old) {
        if (flags & 1) rc = -LX_EEXIST;
        else if (folder && old->type != LX_NT_DIR) rc = -LX_ENOTDIR;
        else if (!folder && old->type == LX_NT_DIR) rc = -LX_EISDIR;
        else if (folder) { int e = ext2w_dir_empty(s_w, &H(old)->in); rc = e < 0 ? e : e ? 0 : -LX_ENOTEMPTY; }
        if (!rc) rc = ext2w_dir_set(s_w, &H(nd)->in, nn, nl, ino, dt_of(n->type));
        if (!rc && folder) nd->nlink--;
        if (!rc) rc = unnamed(old);
    } else if (!rc) ROOM(rc, ext2w_dir_add(s_w, &H(nd)->in, nn, nl, ino, dt_of(n->type)));
    if (!rc) rc = ext2w_dir_del(s_w, &H(od)->in, on, ol);
    if (!rc && folder && od != nd) {
        rc = ext2w_dir_set(s_w, &H(n)->in, "..", 2, (u32)nd->ino, LX_DT_DIR);
        od->nlink--; nd->nlink++;
    }
    if (!rc) { n->ctime = now(); rc = put(H(n)); }
    if (!rc) rc = touch(od);
    if (!rc && nd != od) rc = touch(nd);
    if (old) lx_node_put(old);
    if (n) lx_node_put(n);
    return settle(rc);
}
static int h_rename(lx_node_t *od, const char *on, lx_node_t *nd, const char *nn, u32 flags) { return rename_as(od, on, nd, nn, flags, 0, 0); }
int lx_home_swap(lx_node_t *dir, const char *on, const char *nn, const lx_node_t *was, i64 mtime) { return rename_as(dir, on, dir, nn, 0, was, mtime); }
static int h_setattr(lx_node_t *n, const lx_attr_t *a) {
    lxdisk_lock();
    if (!writable()) return settle(-LX_EROFS);
    if (a->valid & LX_ATTR_MODE) n->mode = a->mode & 07777;
    if (a->valid & LX_ATTR_UID) n->uid = a->uid;
    if (a->valid & LX_ATTR_GID) n->gid = a->gid;
    if (a->valid & LX_ATTR_ATIME) n->atime = a->atime;
    if (a->valid & LX_ATTR_MTIME) n->mtime = a->mtime;
    n->ctime = now();
    return settle(put(H(n)));
}
static const lx_node_ops_t home_ops = {
    .read = h_read, .write = h_write, .lookup = h_lookup, .readdir = h_readdir, .readlink = h_readlink, .getpage = h_getpage,
    .create = h_create, .mkdir = h_mkdir, .unlink = h_unlink, .rmdir = h_rmdir, .rename = h_rename, .link = h_link,
    .symlink = h_symlink, .mknod = h_mknod, .truncate = h_truncate, .setattr = h_setattr, .sync = h_sync,
};

/* ── now and then ─────────────────────────────────────────────────────────── */
/* Memory is short: pages the disk has go. Never waits. */
u32 lx_home_shrink(void) {
    u32 n = 0;
    u64 f = irq_save();
    for (u32 b = 0; b < BUCKETS; b++) for (hnode_t *h = s_tab[b]; h; h = h->next) n += lx_pg_shrink(&h->pg);
    irq_restore(f);
    return n;
}
static void forget(void) {                                /* lock held */
    for (u32 b = 0; b < BUCKETS && s_nodes > NODES_KEPT; b++) {
        u64 f = irq_save();
        for (hnode_t **p = &s_tab[b], *h; (h = *p);) {
            if (h->n.refs || !h->n.nlink || h->changed || h->pg.dirty) p = &h->next; else node_end(h);
        }
        irq_restore(f);
    }
}
static bool orphan_left(void) {
    bool yes = false;
    u64 f = irq_save();
    for (u32 b = 0; b < BUCKETS && !yes; b++) for (hnode_t *h = s_tab[b]; h; h = h->next) if (!h->n.nlink && !h->n.refs) { yes = true; break; }
    irq_restore(f);
    return yes;
}
static void keeper(void) {
    for (;;) {
        task_sleep_until(timer_ms() + 1000);
        if (orphan_left()) waiting();
        if (!(s_waiting && timer_ms() - s_since >= FLUSH_MS) && s_nodes <= NODES_KEPT) continue;
        lxdisk_lock();
        if (s_waiting && timer_ms() - s_since >= FLUSH_MS && writable()) flush();
        forget();
        lxdisk_unlock();
    }
}
static bool orphan_open(void) {                           /* a file without a name that a program still has */
    for (u32 b = 0; b < BUCKETS; b++) for (hnode_t *h = s_tab[b]; h; h = h->next) if (!h->n.nlink) return true;
    return false;
}
bool lx_home_broken(void) { return s_w && !s_stopped && !writable(); }
int lx_home_sync(void) { return s_w ? h_sync(0) : 0; }
/* The machine stops: everything to the disk, and nothing after it. */
void lx_home_stop(void) {
    if (!s_w) return;
    lx_apps_tidy();
    if (!lxdisk_lock_last()) return;
    s_stopped = true;
    int rc = flush();
    if (!rc) rc = orphan_open() ? 0 : ext2w_rest(s_w);
    serial_write(rc ? "[linux] home folder: not saved\n" : "[linux] home folder saved\n");
}
u64 lx_home_size(void) { return lxdisk_volume() ? ext2v_blocks(lxdisk_volume()) : 0; }
u64 lx_home_room(void) { return s_w ? ext2w_free_blocks(s_w) : 0; }

/* The disk's folder `name`, held; NULL when the disk cannot be written (memory is used instead). */
lx_node_t *lx_fs_home_root(const char *name) {
    ext2w_t *w = lxdisk_writer(); ext2v_inode_t root; u32 ino; lx_node_t *n = 0;
    if (!w || !ext2w_writable(w)) return 0;
    if (!s_run && !(s_run = (u8 *)kmalloc(RUN * PAGE_SIZE))) return 0;
    if (!s_w) { s_w = w; if (task_create("linux-disk", keeper) < 0) { s_w = 0; return 0; } }
    bool made = false;
again:
    lxdisk_lock();
    if (!ext2v_inode(ext2w_volume(w), EXT2V_ROOT, &root) && !ext2w_lookup(w, &root, name, (u32)kstrlen(name), &ino) && node_get(ino, &n)) n = 0;
    if (!n && !made && !node_get(EXT2V_ROOT, &n)) {     /* a disk from before there was such a folder */
        lxdisk_unlock();
        made = true;
        make(n, name, LX_NT_DIR, 0755, 0, 0, 0);
        lx_node_put(n); n = 0;
        goto again;
    }
    lxdisk_unlock();
    return n;
}
