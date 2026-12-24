/* CareOS kernel/linux/lx_fs_careos.c -- the CareOS VFS at /careos.
 * CareOS mode bits apply as for native programs (vfs_access_path), and so does
 * their rule for changes: only in the home of the person the program runs for,
 * and there not CareOS's own settings (names with a dot, rc.care).
 *
 * The CareOS VFS has no lock: the desktop, its apps and its dialogs hold
 * pointers into it. So a program never changes it, or has it read something
 * from the disk, by itself. It asks; the desktop does that between two frames
 * (lx_care_tick), while nothing of its own is under way. What is in memory
 * already is read directly, with interrupts off.
 *
 * A CareOS file's place in memory is used again after it: a node here knows the
 * file by its id too, and an open file that was deleted says ESTALE. */
#include "lx.h"
#include "lx_vfs.h"
#include "pageref.h"
#include "../ext2.h"

#define CARE_DEV 0x0801u
#define BRIDGE   256u
#define KEPT     512u                                     /* nodes; past that those nobody has go */
#define FOLDER   32u                                      /* what a CareOS folder holds */
#define DEEP     14u                                      /* folders in folders (homefs keeps 16) */

typedef struct cnode { lx_node_t n; fs_node_t *f; u32 id; struct cnode *next; } cnode_t;
#define C(n) ((cnode_t *)(n))
static cnode_t *s_map[BRIDGE]; static u32 s_count;

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static const lx_node_ops_t care_ops;

static u64 ino_of(const fs_node_t *f) { return f->inode_num ? f->inode_num : 0x100000000ull + f->id; }
static bool here(const cnode_t *c) { return c->f->id == c->id; }
static bool loaded(const fs_node_t *d) { return !d->inode_num || d->children_loaded; }

/* The home f is in or is, e.g. /home/user; *top: f's part directly in it (f, or a folder f is in), NULL for the home itself. */
static fs_node_t *home_of(fs_node_t *f, fs_node_t **top) {
    fs_node_t *last = 0, *root = vfs_root();
    for (; f && f->parent; last = f, f = f->parent)
        if (f->parent->parent == root && !kstrcmp(f->parent->name, "home")) { if (top) *top = last; return f; }
    return 0;
}
static bool own_name(const char *name) { return name[0] == '.' || !kstrcmp(name, "rc.care"); }
static bool is_home(const fs_node_t *h, const cred_t *c) { const user_t *u = h && c && c->euid ? (const user_t *)user_get_by_uid(c->euid) : 0; return u && !kstrcmp(u->name, h->name); }

/* Interrupts off. */
static void refresh(cnode_t *c) {
    fs_node_t *f = c->f;
    if (!here(c)) return;
    c->n.size = f->type == FS_FILE ? f->size : 4096;
    c->n.mode = f->permissions & 0777;
    c->n.uid = f->uid; c->n.gid = f->gid;
    c->n.atime = c->n.mtime = c->n.ctime = f->mtime;
}
static void tidy(void) {
    for (u32 b = 0; b < BRIDGE; b++) for (cnode_t **p = &s_map[b]; *p;) {
        cnode_t *c = *p;
        if (c->n.refs) { p = &c->next; continue; }
        *p = c->next; s_count--;
        if (c->n.name) kfree(c->n.name);
        kfree(c);
    }
}
/* The node of f, held; NULL: no memory, or f is not id any more. */
static lx_node_t *wrap(fs_node_t *f, u32 id) {
    const cred_t *cr = cred_of_current();
    cnode_t *fresh = (cnode_t *)kmalloc(sizeof *fresh);
    if (!fresh) return 0;
    kmemset(fresh, 0, sizeof *fresh);
    u64 fl = irq_save();
    if (f->id != id) { irq_restore(fl); kfree(fresh); return 0; }
    /* Files from before CareOS had owners, or from its small store, which keeps none, are the home's person's. */
    if (!f->uid && cr && is_home(home_of(f, 0), cr)) { f->uid = cr->euid; f->gid = cr->egid; }
    u32 b = id % BRIDGE;
    cnode_t *c = s_map[b];
    while (c && c->id != id) c = c->next;
    if (!c) {
        if (s_count >= KEPT) tidy();
        c = fresh; fresh = 0;
        c->f = f; c->id = id;
        c->n.cached = true;                               /* refs 0: nobody has it; the table does */
        c->n.type = f->type == FS_DIR ? LX_NT_DIR : LX_NT_REG;
        c->n.nlink = f->type == FS_DIR ? 2 : 1;
        c->n.ino = ino_of(f); c->n.dev = CARE_DEV;
        c->n.ops = &care_ops;
        c->next = s_map[b]; s_map[b] = c; s_count++;
    }
    c->n.refs++; refresh(c);
    irq_restore(fl);
    if (fresh) kfree(fresh);
    return &c->n;
}

/* ── asked by programs, done by the desktop ───────────────────────────────── */
enum { OP_LOAD, OP_DATA, OP_WRITE, OP_SIZE, OP_MAKE, OP_GONE, OP_MOVE, OP_ATTR, OP_SYNC };
enum { ASKED = 1, DOING };
typedef struct {
    u32 op, state; volatile bool done; int tid; i64 rc;
    cnode_t *a, *b;                                       /* the file or folder; the folder it goes to */
    const char *name, *to;
    const void *data; u64 off; u32 n, mode, uid, gid, flags; bool dir;
    const lx_attr_t *at;
    fs_node_t *f; u32 id;                                 /* what was found or made */
} ask_t;
#define ASKS 128u
static ask_t *s_ask[ASKS]; static volatile u32 s_nask;
static bool s_desktop;                                    /* its loop runs: only it does these */
static bool s_seen, s_busy; static u32 s_first, s_last;
extern void files_outside(fs_node_t *dir, fs_node_t *leaves);      /* apps/app_files.c: the windows that show dir */

static bool deep(fs_node_t *d, const char *name) {        /* too deep, or too long a path, to be kept */
    u32 k = 0, l = (u32)kstrlen(name) + 1;
    for (; d && d->parent; d = d->parent) { k++; l += (u32)kstrlen(d->name) + 1; }
    return k > DEEP || l >= FS_PATH_MAX - 8;
}
static bool in_memory(fs_node_t *f) { char x; return !f->inode_num || f->data || !f->size || vfs_read(f, &x, 1) >= 0; }
static i64 write_to(fs_node_t *f, u64 off, const void *data, u32 n) {
    static const char zero[4096];
    if (f->type != FS_FILE) return -LX_EISDIR;
    if (off > FS_FILE_MAX_BYTES || off + n > FS_FILE_MAX_BYTES) return -LX_EFBIG;
    u32 end = (u32)off + n;
    if (end > f->size && !vfs_room(f, end - f->size, end)) return -LX_ENOSPC;
    if (!in_memory(f)) return -LX_EIO;
    while (f->size < off) { u32 k = (u32)off - f->size; if (k > sizeof zero) k = sizeof zero; if (vfs_write_at(f, f->size, zero, k) != (int)k) return -LX_ENOSPC; }
    if (n && vfs_write_at(f, (u32)off, (const char *)data, n) != (int)n) return -LX_ENOSPC;
    vfs_flush_hint(f);
    return n;
}
static i64 resize(fs_node_t *f, u64 size) {
    if (size >= f->size) return size > FS_FILE_MAX_BYTES ? -LX_EFBIG : write_to(f, size, 0, 0);
    if (!in_memory(f)) return -LX_EIO;
    if (f->inode_num && ext2_truncate(f->inode_num, (u32)size)) return -LX_EIO;
    u64 fl = irq_save(); f->size = (u32)size; if (f->data && f->data_owned) f->data[size] = 0; f->mtime = vfs_now(); irq_restore(fl);
    vfs_touch(); vfs_flush_hint(f);
    return 0;
}
static i64 make(ask_t *o, fs_node_t *d) {
    if (vfs_find(d, o->name)) return -LX_EEXIST;
    if (deep(d, o->name)) return -LX_ENAMETOOLONG;
    if (d->child_count >= FOLDER || !vfs_nodes_free() || !vfs_room(d, 128, 0)) return -LX_ENOSPC;
    fs_node_t *f = o->dir ? vfs_mkdir(d, o->name) : vfs_mkfile(d, o->name);
    if (!f) return -LX_ENOSPC;
    f->uid = o->uid; f->gid = o->gid; f->permissions = o->mode & 0777;
    if (f->inode_num) ext2_set_attrs(f->inode_num, f->permissions, f->uid, f->gid);
    o->f = f; o->id = f->id;
    files_outside(d, 0);
    return 0;
}
static i64 gone(ask_t *o, fs_node_t *d) {
    fs_node_t *f = vfs_find(d, o->name);
    if (!f) return -LX_ENOENT;
    if ((f->type == FS_DIR) != o->dir) return o->dir ? -LX_ENOTDIR : -LX_EISDIR;
    if (o->dir) { vfs_find(f, ""); if (f->child_count) return -LX_ENOTEMPTY; }
    files_outside(d, f);
    return vfs_delete(f) ? -LX_EIO : 0;
}
static i64 move(ask_t *o, fs_node_t *d, fs_node_t *to) {
    fs_node_t *f = vfs_find(d, o->name), *old = vfs_find(to, o->to);
    if (!f) return -LX_ENOENT;
    if (old && (o->flags & 1)) return -LX_EEXIST;         /* RENAME_NOREPLACE */
    if (old == f) return 0;
    for (fs_node_t *a = to; a; a = a->parent) if (a == f) return -LX_EINVAL;
    if (deep(to, o->to)) return -LX_ENAMETOOLONG;
    if (old && old->type != f->type) return old->type == FS_DIR ? -LX_EISDIR : -LX_ENOTDIR;
    if (old && old->type == FS_DIR) { vfs_find(old, ""); if (old->child_count) return -LX_ENOTEMPTY; }
    if (!old && d != to && to->child_count >= FOLDER) return -LX_ENOSPC;
    files_outside(d, old); if (to != d) files_outside(to, old);
    return vfs_replace(f, to, o->to) ? -LX_EIO : 0;
}
static i64 carry_out(ask_t *o) {
    if (o->op == OP_SYNC) { vfs_home_settle(); return 0; }
    if (!here(o->a) || (o->b && !here(o->b))) return -LX_ESTALE;
    fs_node_t *f = o->a->f;
    if (o->op != OP_LOAD && o->op != OP_DATA) s_seen = true;
    switch (o->op) {
    case OP_LOAD: { fs_node_t *c = vfs_find(f, o->name); o->f = c; o->id = c ? c->id : 0; return 0; }
    case OP_DATA: return in_memory(f) ? 0 : -LX_EIO;
    case OP_WRITE: return write_to(f, o->off, o->data, o->n);
    case OP_SIZE: return resize(f, o->off);
    case OP_MAKE: return make(o, f);
    case OP_GONE: return gone(o, f);
    case OP_MOVE: return move(o, f, o->b->f);
    case OP_ATTR:
        if (o->at->valid & LX_ATTR_MODE) { f->permissions = o->at->mode & 0777; if (f->inode_num && ext2_set_attrs(f->inode_num, f->permissions, f->uid, f->gid)) return -LX_EIO; }
        if (o->at->valid & LX_ATTR_MTIME) f->mtime = (u32)o->at->mtime;
        return 0;
    }
    return -LX_EINVAL;
}
static void perform(ask_t *o) {
    vfs_home_batch(true);                                 /* the small store is written as a whole: not for every piece */
    o->rc = carry_out(o);
    vfs_home_batch(false);
    u64 fl = irq_save(); refresh(o->a); irq_restore(fl);
}
bool lx_care_tick(bool desktop) {
    if (desktop) s_desktop = true;
    else if (s_desktop && task_current_idx() != 0) return false;
    if (s_busy) return false;
    s_busy = true;
    for (u32 t0 = timer_ms(); s_nask && timer_ms() - t0 < 6;) {
        u64 fl = irq_save();
        ask_t *o = s_ask[0]; o->state = DOING;
        s_nask--; for (u32 i = 0; i < s_nask; i++) s_ask[i] = s_ask[i + 1];
        irq_restore(fl);
        perform(o);
        if (o->op != OP_LOAD && o->op != OP_DATA) { s_last = timer_ms(); if (!s_first) s_first = s_last ? s_last : 1; }
        int tid = o->tid;
        fl = irq_save(); o->done = true; task_wake(tid); irq_restore(fl);      /* o is gone from here on */
    }
    bool show = false;
    if (s_first && (timer_ms() - s_last > 400 || timer_ms() - s_first > 3000)) { vfs_home_settle(); s_first = 0; }
    if (s_seen) { static u32 s_shown; if (timer_ms() - s_shown > 200) { s_shown = timer_ms(); s_seen = false; show = true; } }
    s_busy = false;
    return show;
}
static i64 ask(ask_t *o) {
    if (task_current_idx() == 0 || !tasks_running()) { perform(o); return o->rc; }
    lx_thread_t *me = lx_thread_current();
    task_hold();                                          /* o is on this stack: until it is done, or taken back */
    o->tid = task_current_idx();
    for (bool in = false;;) {
        u64 fl = irq_save();
        if (!in && s_nask < ASKS) { o->state = ASKED; s_ask[s_nask++] = o; in = true; }
        irq_restore(fl);
        if (in) task_wake(0);                             /* it may rest until its next frame */
        if (task_wait_irq(&o->done, in ? 100 : 5)) break;
        if (!me || !me->doomed) continue;        /* being closed, and nobody has begun with it: never mind */
        fl = irq_save();
        bool mine = !in || o->state == ASKED;
        if (in && mine) { u32 k = 0; for (u32 i = 0; i < s_nask; i++) if (s_ask[i] != o) s_ask[k++] = s_ask[i]; s_nask = k; }
        irq_restore(fl);
        if (mine) { o->rc = -LX_EINTR; break; }
    }
    task_release();
    return o->rc;
}

/* ── the file operations ──────────────────────────────────────────────────── */
static i64 c_read(lx_node_t *n, u64 off, void *kbuf, u64 len) {
    cnode_t *c = C(n); fs_node_t *f = c->f;
    if (n->type == LX_NT_DIR) return -LX_EISDIR;
    for (bool asked = false;; asked = true) {
        u64 fl = irq_save();
        i64 r = !here(c) ? -LX_ESTALE : off >= f->size ? 0 : 1;
        if (r == 1 && f->data) { r = (i64)(len > f->size - off ? f->size - off : len); kmemcpy(kbuf, f->data + off, (size_t)r); }
        else if (r == 1 && (asked || !f->inode_num)) r = 0;
        else if (r == 1) {
            irq_restore(fl);
            ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_DATA; o.a = c;
            if ((r = ask(&o))) return r;
            continue;
        }
        irq_restore(fl);
        return r;
    }
}
static i64 c_write(lx_node_t *n, u64 off, const void *kbuf, u64 len) {
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_WRITE; o.a = C(n); o.off = off; o.data = kbuf; o.n = (u32)len;
    return ask(&o);
}
static int c_truncate(lx_node_t *n, u64 size) {
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_SIZE; o.a = C(n); o.off = size;
    return (int)ask(&o);
}
static int c_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    cnode_t *c = C(dir); fs_node_t *d = c->f, *f = 0; char nm[FS_NAME_MAX]; u32 id = 0;
    if (len >= FS_NAME_MAX) return -LX_ENAMETOOLONG;
    kmemcpy(nm, name, len); nm[len] = 0;
    u64 fl = irq_save();
    bool ok = here(c), all = ok && loaded(d) && (!d->inode_num || d->child_count < FOLDER);
    for (u32 i = 0; ok && !f && i < d->child_count; i++) if (!kstrcmp(d->children[i]->name, nm)) { f = d->children[i]; id = f->id; }
    irq_restore(fl);
    if (!ok) return -LX_ENOENT;
    if (!f && !all) {
        ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_LOAD; o.a = c; o.name = nm;
        i64 rc = ask(&o); if (rc) return (int)rc;
        f = o.f; id = o.id;
    }
    if (!f) return -LX_ENOENT;
    *out = wrap(f, id);
    return *out ? 0 : f->id != id ? -LX_ENOENT : -LX_ENOMEM;
}
static int c_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    cnode_t *c = C(dir); fs_node_t *d = c->f;
    if (!loaded(d)) { ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_LOAD; o.a = c; o.name = ""; i64 rc = ask(&o); if (rc) return (int)rc; }
    u64 fl = irq_save(), i = *cookie; int r = 1;
    if (!here(c)) r = 0;
    else if (i < 2) { kstrncpy(name, i ? ".." : ".", LX_NAME_MAX); *ino = ino_of(i && d->parent ? d->parent : d); *dtype = LX_DT_DIR; }
    else if (i - 2 >= d->child_count) r = 0;
    else { fs_node_t *f = d->children[i - 2]; kstrncpy(name, f->name, LX_NAME_MAX); *ino = ino_of(f); *dtype = f->type == FS_DIR ? LX_DT_DIR : LX_DT_REG; }
    irq_restore(fl);
    if (r) (*cookie)++;
    return r;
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

/* May the current program name something so in dir (or change what is there)? The folder's own bits were looked at. */
static int may_name(lx_node_t *dir, const char *name) {
    if (kstrlen(name) >= FS_NAME_MAX) return -LX_ENAMETOOLONG;
    u64 fl = irq_save(); fs_node_t *d = C(dir)->f, *top = 0, *h = here(C(dir)) ? home_of(d, &top) : 0; irq_restore(fl);
    return !h ? -LX_EROFS : h == d && own_name(name) ? -LX_EACCES : 0;
}
static int c_access(lx_node_t *n, const cred_t *c, u32 want) {
    if (!want) return 0;
    u64 fl = irq_save();
    fs_node_t *f = C(n)->f, *top = 0, *h; int rc = 0;
    if (!here(C(n))) rc = -LX_ESTALE;
    else if (vfs_access_path(c, f, want & ~(u32)ACC_W)) rc = -LX_EACCES;
    else if ((want & ACC_W) && c) {
        h = home_of(f, &top);
        if (!is_home(h, c)) rc = -LX_EROFS;
        else if ((top && own_name(top->name)) || vfs_access_path(c, f, ACC_W)) rc = -LX_EACCES;
    }
    irq_restore(fl);
    return rc;
}
static int make_one(lx_node_t *dir, const char *name, u32 mode, const cred_t *c, bool folder, lx_node_t **out) {
    int rc = may_name(dir, name);
    if (rc) return rc;
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_MAKE; o.a = C(dir); o.name = name; o.dir = folder;
    o.mode = mode; o.uid = c ? c->euid : 0; o.gid = c ? c->egid : 0;
    if ((rc = (int)ask(&o)) || !out) return rc;
    return (*out = wrap(o.f, o.id)) ? 0 : -LX_ENOMEM;
}
static int c_create(lx_node_t *dir, const char *name, u32 mode, const cred_t *c, lx_node_t **out) { return make_one(dir, name, mode, c, false, out); }
static int c_mkdir(lx_node_t *dir, const char *name, u32 mode, const cred_t *c) { return make_one(dir, name, mode, c, true, 0); }
static int remove_one(lx_node_t *dir, const char *name, bool folder) {
    int rc = may_name(dir, name);
    if (rc) return rc;
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_GONE; o.a = C(dir); o.name = name; o.dir = folder;
    return (int)ask(&o);
}
static int c_unlink(lx_node_t *dir, const char *name) { return remove_one(dir, name, false); }
static int c_rmdir(lx_node_t *dir, const char *name) { return remove_one(dir, name, true); }
static int c_rename(lx_node_t *od, const char *on, lx_node_t *nd, const char *nn, u32 flags) {
    if (flags & ~1u) return -LX_EINVAL;
    int rc = may_name(od, on);
    if (!rc) rc = may_name(nd, nn);
    if (rc) return rc;
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_MOVE; o.a = C(od); o.b = C(nd); o.name = on; o.to = nn; o.flags = flags;
    return (int)ask(&o);
}
static int c_setattr(lx_node_t *n, const lx_attr_t *at) {
    int rc = c_access(n, cred_of_current(), 0);
    u64 fl = irq_save(); fs_node_t *top = 0, *h = here(C(n)) ? home_of(C(n)->f, &top) : 0; bool no = top && own_name(top->name), mine = is_home(h, cred_of_current()); irq_restore(fl);
    if (rc || !mine || no) return rc ? rc : !mine ? -LX_EROFS : -LX_EACCES;
    ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_ATTR; o.a = C(n); o.at = at;
    return (int)ask(&o);
}
static int c_sync(lx_node_t *n) { ask_t o; kmemset(&o, 0, sizeof o); o.op = OP_SYNC; o.a = C(n); return (int)ask(&o); }

static const lx_node_ops_t care_ops = {
    .read = c_read, .write = c_write, .lookup = c_lookup, .readdir = c_readdir, .getpage = c_getpage, .access = c_access,
    .create = c_create, .mkdir = c_mkdir, .unlink = c_unlink, .rmdir = c_rmdir, .rename = c_rename,
    .truncate = c_truncate, .setattr = c_setattr, .sync = c_sync,
};

lx_node_t *lx_fs_careos_root(void) {
    fs_node_t *r = vfs_resolve_path("/");
    return r ? wrap(r, r->id) : 0;
}
