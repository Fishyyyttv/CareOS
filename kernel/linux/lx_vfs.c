/* CareOS kernel/linux/lx_vfs.c -- guest nodes, mounts and the path walk.
 * See lx_vfs.h. One CPU runs user tasks, so interrupts off guards the
 * reference counts and the mount table. */
#include "lx.h"
#include "lx_vfs.h"
#include "lx_side.h"

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

/* ── nodes and open files ─────────────────────────────────────────────────── */
lx_node_t *lx_node_hold(lx_node_t *n) {
    if (!n) return n;
    u64 f = irq_save(); n->refs++; irq_restore(f);
    return n;
}
void lx_node_put(lx_node_t *n) {
    if (!n) return;
    u64 f = irq_save();
    void (*end)(lx_node_t *) = !--n->refs && !n->cached && n->ops ? n->ops->release : 0;
    irq_restore(f);                                      /* a cached node may be gone from here on */
    if (end) end(n);
}

u32 lx_node_stmode(const lx_node_t *n) {
    static const u32 fmt[] = { 0, 0100000, 0040000, 0120000, 0020000, 0010000, 0140000 };
    return (n->type <= LX_NT_SOCK ? fmt[n->type] : 0) | (n->mode & 07777);
}

int lx_node_access(lx_node_t *n, const cred_t *c, u32 want) {
    if (!c) c = cred_of_current();
    if (n->ops && n->ops->access) return n->ops->access(n, c, want);
    if (!want || !c) return 0;                        /* kernel tasks are trusted */
    u32 m = n->mode;
    if (c->euid == 0) {                               /* root: anything, but x needs some x bit on files */
        if ((want & ACC_X) && n->type != LX_NT_DIR && !(m & 0111)) return -LX_EACCES;
        return 0;
    }
    u32 bits = c->euid == n->uid ? (m >> 6) & 7 : c->egid == n->gid ? (m >> 3) & 7 : m & 7;
    return (bits & want) == want ? 0 : -LX_EACCES;
}

void lx_node_set_name(lx_node_t *n, const char *path) {
    if (!n || n->name || !path || !path[0]) return;
    u32 len = (u32)kstrlen(path);
    char *s = (char *)kmalloc(len + 1);
    if (!s) return;
    kmemcpy(s, path, len + 1);
    u64 f = irq_save();
    if (!n->name) { n->name = s; s = 0; }
    irq_restore(f);
    if (s) kfree(s);
}

lx_file_t *lx_file_new(lx_node_t *node, const char *canon) {
    lx_file_t *f = (lx_file_t *)kmalloc(sizeof *f);
    if (!f) { lx_node_put(node); return 0; }
    lx_node_set_name(node, canon);
    kmemset(f, 0, sizeof *f);
    f->refs = 1; f->node = node;
    kstrncpy(f->path, canon, sizeof f->path - 1);
    return f;
}
void lx_file_hold(lx_file_t *f) { u64 i = irq_save(); f->refs++; irq_restore(i); }
void lx_file_put(lx_file_t *f) {
    u64 i = irq_save();
    u32 left = --f->refs;
    irq_restore(i);
    if (left) return;
    lx_lock_drop(f, 0);
    lx_notify(f->path, (f->wr ? LX_IN_CLOSE_WRITE : LX_IN_CLOSE_NOWRITE) | (f->node->type == LX_NT_DIR ? LX_IN_ISDIR : 0));
    lx_node_put(f->node);
    kfree(f);
}

/* ── an empty directory (the root when there is no Linux disk) ────────────── */
static int empty_lookup(lx_node_t *d, const char *n, u32 l, lx_node_t **o) { (void)d; (void)n; (void)l; (void)o; return -LX_ENOENT; }
static int empty_readdir(lx_node_t *d, u64 *ck, char name[LX_NAME_MAX + 1], u64 *ino, u8 *t) {
    if (*ck >= 2) return 0;
    kstrncpy(name, *ck ? ".." : ".", LX_NAME_MAX); *ino = d->ino; *t = LX_DT_DIR; (*ck)++;
    return 1;
}
static const lx_node_ops_t empty_ops = { .lookup = empty_lookup, .readdir = empty_readdir };
lx_node_t *lx_fs_empty_dir(void) {
    lx_node_t *n = (lx_node_t *)kmalloc(sizeof *n);
    if (!n) return 0;
    kmemset(n, 0, sizeof *n);
    n->refs = 1; n->type = LX_NT_DIR; n->mode = 0755; n->nlink = 2; n->ino = 1; n->dev = 0x0f00 + 1;
    n->ops = &empty_ops;
    return n;
}

/* ── mounts ───────────────────────────────────────────────────────────────── */
#define LX_MOUNTS 32
static struct { char path[LX_PATH_MAX]; lx_node_t *root; } s_mnt[LX_MOUNTS];
static u32 s_nmnt;

int lx_mount(const char *canon, lx_node_t *root) {
    if (!root) return -LX_ENOMEM;
    u64 f = irq_save();
    for (u32 i = 0; i < s_nmnt; i++)
        if (!kstrcmp(s_mnt[i].path, canon)) { lx_node_t *old = s_mnt[i].root; s_mnt[i].root = root; irq_restore(f); lx_node_put(old); return 0; }
    if (s_nmnt >= LX_MOUNTS) { irq_restore(f); lx_node_put(root); return -LX_ENOMEM; }
    kstrncpy(s_mnt[s_nmnt].path, canon, LX_PATH_MAX - 1);
    s_mnt[s_nmnt].root = root;
    s_nmnt++;
    irq_restore(f);
    return 0;
}
/* The root mounted at canonical path p (held), or NULL. */
static lx_node_t *mounted_at(const char *p) {
    u64 f = irq_save();
    lx_node_t *r = 0;
    for (u32 i = 0; i < s_nmnt; i++) if (!kstrcmp(s_mnt[i].path, p)) { r = s_mnt[i].root; r->refs++; break; }
    irq_restore(f);
    return r;
}

bool lx_mount_at(u32 i, char *path, u32 cap, u32 *dev) {
    u64 f = irq_save();
    bool ok = i < s_nmnt;
    if (ok) { kstrncpy(path, s_mnt[i].path, cap - 1); path[cap - 1] = 0; *dev = (u32)s_mnt[i].root->dev; }
    irq_restore(f);
    return ok;
}

bool lx_is_mountpoint(const char *canon) {
    lx_node_t *r = mounted_at(canon);
    if (r) lx_node_put(r);
    return r != 0;
}

/* ── the walk ─────────────────────────────────────────────────────────────── */
#define WALK_DEPTH 256
#define WALK_LINKS 40

typedef struct {
    lx_node_t *node[WALK_DEPTH];
    u32 clen[WALK_DEPTH];             /* canonical length at each depth */
    u32 depth;
    char canon[LX_PATH_MAX];
    char rest[LX_PATH_MAX * 2];       /* path still to walk */
} walk_t;

static void pop_to(walk_t *w, u32 d) {
    while (w->depth > d) lx_node_put(w->node[w->depth--]);
    w->canon[w->clen[d]] = 0;
}
static void walk_free(walk_t *w) { pop_to(w, 0); lx_node_put(w->node[0]); }

static void mv(char *d, const char *s, u32 n) {
    if (d < s) for (u32 i = 0; i < n; i++) d[i] = s[i];
    else for (u32 i = n; i-- > 0;) d[i] = s[i];
}
/* rest := s1 + s2 (s2 may point into rest). */
static int set_rest(walk_t *w, const char *s1, const char *s2) {
    u32 a = (u32)kstrlen(s1), b = (u32)kstrlen(s2);
    if (a + b + 2 > sizeof w->rest) return -LX_ENAMETOOLONG;
    mv(w->rest + a + (b && a ? 1 : 0), s2, b + 1);
    kmemcpy(w->rest, s1, a);
    if (b && a) w->rest[a] = '/';
    return 0;
}

int lx_walk(const cred_t *c, const char *base, const char *path, u32 flags,
            lx_node_t **out, char canon[LX_PATH_MAX], char last[LX_NAME_MAX + 1]) {
    return lx_walk_at(c, base, 0, 0, path, flags, out, canon, last);
}

/* A relative path starts at the directory a dirfd (or the cwd) holds, not at
 * whatever its path names now: when base_ino is set, base is walked first
 * with no symlinks allowed and must arrive at (base_dev, base_ino), or the
 * walk fails with ENOENT (the directory was moved or replaced). */
int lx_walk_at(const cred_t *c, const char *base, u64 base_dev, u64 base_ino, const char *path, u32 flags,
               lx_node_t **out, char canon[LX_PATH_MAX], char last[LX_NAME_MAX + 1]) {
    if (!path[0]) return -LX_ENOENT;
    lx_vfs_init();                                    /* the namespace is made on first use */
    if (!c) c = cred_of_current();
    walk_t *w = (walk_t *)kmalloc(sizeof *w);
    if (!w) return -LX_ENOMEM;
    w->depth = 0; w->clen[0] = 1; kstrncpy(w->canon, "/", 2);
    w->node[0] = mounted_at("/");
    if (!w->node[0]) { kfree(w); return -LX_ENOENT; }
    bool pinned = base_ino && path[0] != '/';         /* phase 1 walks base alone, then checks it */
    int rc = path[0] == '/' ? set_rest(w, "", path) : pinned ? set_rest(w, "", base) : set_rest(w, base, path);
    u32 plen = (u32)kstrlen(path);
    bool trailing = path[plen - 1] == '/';            /* "dir/" must be a directory, and follows links */
    u32 links = 0;
    char *name = (char *)kmalloc(LX_NAME_MAX + 1);
    char *target = (char *)kmalloc(LX_PATH_MAX);
    if (!name || !target) rc = -LX_ENOMEM;
    char *p = w->rest;
    while (!rc) {
        while (*p == '/') p++;
        if (!*p && pinned) {                           /* base walked: is it still the directory held? */
            pinned = false;
            lx_node_t *b = w->node[w->depth];
            if (b->dev != base_dev || b->ino != base_ino) { rc = -LX_ENOENT; break; }
            rc = set_rest(w, "", path);
            p = w->rest;
            continue;
        }
        if (!*p) break;
        char *e = p; while (*e && *e != '/') e++;
        u32 len = (u32)(e - p);
        char *q = e; while (*q == '/') q++;
        bool final = !*q && !pinned;                   /* nothing after this component */
        if (len > LX_NAME_MAX) { rc = -LX_ENAMETOOLONG; break; }
        lx_node_t *cur = w->node[w->depth];
        if (final && (flags & LX_WALK_PARENT)) {
            if (cur->type != LX_NT_DIR) { rc = -LX_ENOTDIR; break; }
            kmemcpy(last, p, len); last[len] = 0;
            p = e;
            goto done;
        }
        if (len == 1 && p[0] == '.') { if (cur->type != LX_NT_DIR) rc = -LX_ENOTDIR; p = e; continue; }
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            if (cur->type != LX_NT_DIR) { rc = -LX_ENOTDIR; break; }
            if (w->depth) pop_to(w, w->depth - 1);
            p = e; continue;
        }
        if (cur->type != LX_NT_DIR) { rc = -LX_ENOTDIR; break; }
        if ((rc = lx_node_access(cur, c, ACC_X))) break;
        kmemcpy(name, p, len); name[len] = 0;
        u32 cl = w->clen[w->depth];
        if (cl + (cl > 1) + len >= LX_PATH_MAX) { rc = -LX_ENAMETOOLONG; break; }
        if (cl > 1) w->canon[cl++] = '/';
        kmemcpy(w->canon + cl, name, len); w->canon[cl + len] = 0;
        lx_node_t *child = mounted_at(w->canon);
        if (!child) {
            rc = cur->ops && cur->ops->lookup ? cur->ops->lookup(cur, name, len, &child) : -LX_ENOENT;
            if (rc) { w->canon[w->clen[w->depth]] = 0; break; }
        }
        if (child->type == LX_NT_LNK && pinned) {     /* a canonical base has no links: it changed */
            w->canon[w->clen[w->depth]] = 0;
            lx_node_put(child); rc = -LX_ENOENT; break;
        }
        if (child->type == LX_NT_LNK && (!final || trailing || !(flags & LX_WALK_NOFOLLOW))) {
            w->canon[w->clen[w->depth]] = 0;
            if (++links > WALK_LINKS) { lx_node_put(child); rc = -LX_ELOOP; break; }
            int n = child->ops && child->ops->readlink ? child->ops->readlink(child, target, LX_PATH_MAX) : -LX_EINVAL;
            lx_node_put(child);
            if (n < 0) { rc = n; break; }
            if (n == 0) { rc = -LX_ENOENT; break; }
            if (target[0] == '/') pop_to(w, 0);
            rc = set_rest(w, target, e);               /* the target, then what was left */
            p = w->rest;
            continue;
        }
        if (w->depth + 1 >= WALK_DEPTH) { lx_node_put(child); rc = -LX_ENAMETOOLONG; break; }
        w->node[++w->depth] = child;
        w->clen[w->depth] = cl + len;
        p = e;
    }
    if (!rc && (flags & LX_WALK_PARENT)) rc = -LX_EEXIST;   /* the path names "/" or ends in "." / ".." */
    if (!rc && trailing && w->node[w->depth]->type != LX_NT_DIR) rc = -LX_ENOTDIR;
done:
    if (!rc) {
        *out = lx_node_hold(w->node[w->depth]);
        kstrncpy(canon, w->canon, LX_PATH_MAX - 1);
        (void)p;
    }
    if (name) kfree(name);
    if (target) kfree(target);
    walk_free(w);
    kfree(w);
    return rc;
}

/* ── the namespace ────────────────────────────────────────────────────────── */
/* Writable places are tmpfs, empty at boot, except the home folders: those are on the disk when it takes writes. */
void lx_vfs_init(void) {
    if (s_nmnt) return;
    lx_node_t *root = lx_fs_disk_root();
    lx_node_t *apps = root ? lx_fs_home_root("apps") : 0;
    if (apps) { lx_mount("/apps", lx_node_hold(apps)); root = lx_fs_apps_new(root, apps); }
    lx_mount("/", root ? root : lx_fs_empty_dir());
    lx_mount("/careos", lx_fs_careos_root());
    lx_mount("/tmp", lx_fs_tmp_new(01777, 0, 0));
    lx_mount("/run", lx_fs_tmp_new(0755, 0, 0));
    lx_mount("/dev/shm", lx_fs_tmp_new(01777, 0, 0));
    lx_node_t *home = lx_fs_home_root("home"), *su = lx_fs_home_root("root");
    lx_mount("/home", home ? home : lx_fs_tmp_new(0755, 0, 0));
    lx_side_init(home ? lx_fs_home_root("side") : 0);
    lx_mount("/root", su ? su : lx_fs_tmp_new(0700, 0, 0));
    lx_mount("/dev", lx_fs_dev_new());
    lx_mount("/proc", lx_fs_proc_new());
    lx_mount("/sys", lx_fs_sys_new());
    lx_node_t *etc = 0;                               /* /etc: the disk's, with CareOS's users and network over it */
    if (root && root->ops && root->ops->lookup && root->ops->lookup(root, "etc", 3, &etc)) etc = 0;
    lx_mount("/etc", lx_fs_etc_new(etc));
}

int lx_vfs_mkfile_owned(const char *path, u32 mode, u32 uid, u32 gid, const void *data, u32 len) {
    cred_t c; kmemset(&c, 0, sizeof c);
    c.valid = true; c.uid = c.euid = uid; c.gid = c.egid = gid;
    char *canon = (char *)kmalloc(LX_PATH_MAX), *last = (char *)kmalloc(LX_NAME_MAX + 1);
    lx_node_t *dir = 0, *n = 0;
    int rc = canon && last ? lx_walk(0, "/", path, LX_WALK_PARENT, &dir, canon, last) : -LX_ENOMEM;
    if (!rc) {
        rc = dir->ops && dir->ops->create ? dir->ops->create(dir, last, mode, &c, &n) : -LX_EROFS;
        if (!rc) { if (n->ops && n->ops->write) n->ops->write(n, 0, data, len); lx_node_put(n); }
        lx_node_put(dir);
    }
    if (canon) kfree(canon);
    if (last) kfree(last);
    return rc;
}
int lx_vfs_mksock_owned(const char *path, u32 mode, u32 uid, u32 gid, lx_node_t **out) {
    cred_t c; kmemset(&c, 0, sizeof c);
    c.valid = true; c.uid = c.euid = uid; c.gid = c.egid = gid;
    char *canon = (char *)kmalloc(LX_PATH_MAX), *last = (char *)kmalloc(LX_NAME_MAX + 1);
    lx_node_t *dir = 0;
    int rc = canon && last ? lx_walk(0, "/", path, LX_WALK_PARENT, &dir, canon, last) : -LX_ENOMEM;
    if (!rc) { rc = dir->ops && dir->ops->mknod ? dir->ops->mknod(dir, last, LX_NT_SOCK, mode, &c, out) : -LX_EROFS; lx_node_put(dir); }
    if (canon) kfree(canon);
    if (last) kfree(last);
    return rc;
}
int lx_vfs_unlink_path(const char *path) {
    char *canon = (char *)kmalloc(LX_PATH_MAX), *last = (char *)kmalloc(LX_NAME_MAX + 1);
    lx_node_t *dir = 0;
    int rc = canon && last ? lx_walk(0, "/", path, LX_WALK_PARENT, &dir, canon, last) : -LX_ENOMEM;
    if (!rc) { rc = dir->ops && dir->ops->unlink ? dir->ops->unlink(dir, last) : -LX_EROFS; lx_node_put(dir); }
    if (canon) kfree(canon);
    if (last) kfree(last);
    return rc;
}

int lx_vfs_mkdir_owned(const char *path, u32 mode, u32 uid, u32 gid) {
    cred_t c; kmemset(&c, 0, sizeof c);
    c.valid = true; c.uid = c.euid = uid; c.gid = c.egid = gid;
    char *canon = (char *)kmalloc(LX_PATH_MAX), *last = (char *)kmalloc(LX_NAME_MAX + 1);
    lx_node_t *dir = 0, *n = 0;
    int rc = canon && last ? lx_walk(0, "/", path, LX_WALK_PARENT, &dir, canon, last) : -LX_ENOMEM;
    if (!rc) {
        if (dir->ops && dir->ops->lookup && !dir->ops->lookup(dir, last, (u32)kstrlen(last), &n)) { lx_node_put(n); rc = 0; }
        else rc = dir->ops && dir->ops->mkdir ? dir->ops->mkdir(dir, last, mode, &c) : -LX_EROFS;
        lx_node_put(dir);
    }
    if (canon) kfree(canon);
    if (last) kfree(last);
    return rc;
}
