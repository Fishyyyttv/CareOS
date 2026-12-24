/* CareOS kernel/linux/lx_sys_file.c -- file descriptors and the file syscalls.
 * Paths go through the guest file layer (lx_vfs.c): the CareOS-Linux disk at
 * "/", the CareOS VFS at "/careos". An open file or directory is an
 * lx_file_t (offset shared by dup and fork, as on Linux). */
#include "lx.h"
#include "lx_sock.h"
#include "lx_vfs.h"
#include "cred.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);
#define UNUSED6 (void)a; (void)b; (void)c; (void)d; (void)e; (void)f

#define AT_FDCWD            (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_EMPTY_PATH       0x1000
#define O_ACCMODE       3
#define O_CREAT         0x40
#define O_EXCL          0x80
#define O_TRUNC         0x200
#define O_APPEND        0x400
#define O_DIRECTORY     0x10000
#define O_NOFOLLOW      0x20000
#define O_CLOEXEC       0x80000
#define O_PATH          0x200000

static lx_proc_t *proc(void) { return lx_proc_current(); }

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)

/* The fd table: 64-entry chunks made as fds are needed, up to LX_FD_LIMIT.
 * A chunk never moves, so a thread blocked inside read() keeps a valid
 * lx_fd_t while another thread opens more files. */
static lx_fd_t *slot(const lx_proc_t *p, u32 i) {
    lx_fd_t *c = i < LX_FD_LIMIT ? p->fdc[i / LX_FD_CHUNK] : 0;
    return c ? &c[i % LX_FD_CHUNK] : 0;
}
static lx_fd_t *slot_make(lx_proc_t *p, u32 i) {
    if (i >= LX_FD_LIMIT) return 0;
    u32 k = i / LX_FD_CHUNK;
    if (!p->fdc[k]) {
        lx_fd_t *c = (lx_fd_t *)kmalloc(sizeof(lx_fd_t) * LX_FD_CHUNK);
        if (!c) return 0;
        kmemset(c, 0, sizeof(lx_fd_t) * LX_FD_CHUNK);
        u64 f; IRQ_OFF(f);
        if (!p->fdc[k]) { p->fdc[k] = c; c = 0; }
        IRQ_ON(f);
        if (c) kfree(c);                               /* another thread made it first */
    }
    return &p->fdc[k][i % LX_FD_CHUNK];
}

lx_fd_t *lx_fd_get(u64 fd64) {
    i32 fd = (i32)fd64;                              /* Linux fds are ints: upper bits ignored */
    lx_proc_t *p = proc();
    if (!p || fd < 0) return 0;
    lx_fd_t *x = slot(p, (u32)fd);
    return x && x->kind != LX_FD_FREE && x->kind != LX_FD_CLAIMED ? x : 0;
}

void lx_fd_init(lx_proc_t *p) {                    /* chunk 0 comes with the process */
    for (u32 i = 0; i < 3; i++) { p->fdc[0][i].kind = LX_FD_STDIO; p->fdc[0][i].std = (u8)i; }
    kstrncpy(p->cwd, "/", sizeof p->cwd - 1);
    p->umask = 022;
}

int lx_fd_copy(lx_proc_t *dst, const lx_proc_t *src) {
    for (u32 k = 0; k < LX_FD_LIMIT / LX_FD_CHUNK; k++) {
        if (!src->fdc[k]) continue;
        if (!slot_make(dst, k * LX_FD_CHUNK)) return -LX_ENOMEM;
        u64 f; IRQ_OFF(f);                           /* a sibling may be opening or closing */
        kmemcpy(dst->fdc[k], src->fdc[k], sizeof(lx_fd_t) * LX_FD_CHUNK);
        for (u32 i = 0; i < LX_FD_CHUNK; i++) {
            lx_fd_t *d = &dst->fdc[k][i];
            if (d->kind == LX_FD_CLAIMED) kmemset(d, 0, sizeof *d);
            else if (d->kind != LX_FD_FREE) lx_obj_hold(d);
        }
        IRQ_ON(f);
    }
    return 0;
}
/* A process that closes any fd of a file gives up its locks on it. */
static void fd_closed(lx_fd_t *old) {
    if (old->kind == LX_FD_FILE && old->obj) lx_lock_drop(proc(), ((lx_file_t *)old->obj)->node);
    lx_obj_release(old);
}
/* Every fd closes (the process ended, or its copy failed). */
void lx_fd_free(lx_proc_t *p) {
    lx_lock_drop(p, 0);
    for (u32 k = 0; k < LX_FD_LIMIT / LX_FD_CHUNK; k++) {
        lx_fd_t *c = p->fdc[k];
        if (!c) continue;
        p->fdc[k] = 0;
        for (u32 i = 0; i < LX_FD_CHUNK; i++) lx_obj_release(&c[i]);
        kfree(c);
    }
}

/* The lowest free fd >= from, claimed (kind set) so another thread cannot take it too. */
static int fd_alloc(lx_proc_t *p, u32 from) {
    for (u32 i = from; i < LX_FD_LIMIT; i++) {
        lx_fd_t *s = slot_make(p, i);
        if (!s) return i % LX_FD_CHUNK ? -LX_EMFILE : -LX_ENOMEM;
        u64 f; IRQ_OFF(f);
        bool mine = s->kind == LX_FD_FREE;
        if (mine) { kmemset(s, 0, sizeof *s); s->kind = LX_FD_CLAIMED; }
        IRQ_ON(f);
        if (mine) return (int)i;
    }
    return -LX_EMFILE;
}

i64 lx_fd_install(u8 kind, void *obj, u32 flags) {
    lx_proc_t *p = proc();
    int fd = fd_alloc(p, 0);
    if (fd < 0) return fd;
    lx_fd_t *s = slot(p, (u32)fd);
    u64 f; IRQ_OFF(f);                               /* filled, then published by its kind */
    kmemset(s, 0, sizeof *s);
    s->obj = obj; s->flags = flags; s->kind = kind;
    lx_obj_hold(s);
    IRQ_ON(f);
    return fd;
}

/* The open file behind fd, held (a sibling may close the fd meanwhile), with
 * the fd's kind and open flags; NULL if not a file/dir. */
static lx_file_t *fd_file_fl(u64 fd, u8 *kind, u32 *flags) {
    u64 f; IRQ_OFF(f);
    lx_fd_t *x = lx_fd_get(fd);
    lx_file_t *fl = x && (x->kind == LX_FD_FILE || x->kind == LX_FD_DIR) ? (lx_file_t *)x->obj : 0;
    if (fl) { lx_file_hold(fl); if (kind) *kind = x->kind; if (flags) *flags = x->flags; }
    IRQ_ON(f);
    return fl;
}
static lx_file_t *fd_file(u64 fd, u8 *kind) { return fd_file_fl(fd, kind, 0); }

/* Copy a user path (NUL-terminated, < LX_PATH_MAX). */
static int get_path(u64 up, char *out) {
    if (!up) return -LX_EFAULT;
    for (u32 i = 0; i < LX_PATH_MAX; i++) {
        if (copy_from_user(&out[i], (const void *)(uintptr_t)(up + i), 1)) return -LX_EFAULT;
        if (!out[i]) return 0;
    }
    return -LX_ENAMETOOLONG;
}

/* Resolve (dirfd, user path). Returns 0 with *out held and canon set; 1 when
 * the path is empty, AT_EMPTY_PATH is given and dirfd is a stdio fd, 2 when
 * it is a pipe / eventfd / epoll fd (the caller handles both); or -errno. */
static int at_walk(i64 dirfd, u64 upath, u32 wflags, bool allow_empty, lx_node_t **out, char *canon, char *last) {
    char *rel = (char *)kmalloc(LX_PATH_MAX);
    if (!rel) return -LX_ENOMEM;
    int rc = get_path(upath, rel);
    lx_proc_t *p = proc();
    if (!rc && !rel[0]) {
        if (!allow_empty) rc = -LX_ENOENT;
        else if (dirfd == AT_FDCWD) rc = lx_walk(0, "/", p->cwd, wflags & ~(u32)LX_WALK_PARENT, out, canon, last);
        else {
            u8 k; lx_file_t *fl = fd_file((u64)dirfd, &k);
            lx_fd_t *x = fl ? 0 : lx_fd_get((u64)dirfd);
            if (fl) { *out = lx_node_hold(fl->node); kstrncpy(canon, fl->path, LX_PATH_MAX - 1); lx_file_put(fl); }
            else rc = x && x->kind == LX_FD_STDIO ? 1 : x ? 2 : -LX_EBADF;
        }
        kfree(rel);
        return rc;
    }
    if (!rc) {
        char *base = (char *)kmalloc(LX_PATH_MAX);
        if (!base) rc = -LX_ENOMEM;
        else {
            kstrncpy(base, p->cwd, LX_PATH_MAX - 1);
            u64 bdev = p->cwd_dev, bino = p->cwd_ino;      /* relative paths start at the directory held */
            if (rel[0] != '/' && dirfd != AT_FDCWD) {
                u8 k; lx_file_t *fl = fd_file((u64)dirfd, &k);
                if (!fl) rc = lx_fd_get((u64)dirfd) ? -LX_ENOTDIR : -LX_EBADF;
                else {
                    if (k != LX_FD_DIR) rc = -LX_ENOTDIR;
                    kstrncpy(base, fl->path, LX_PATH_MAX - 1);
                    bdev = fl->node->dev; bino = fl->node->ino;
                    lx_file_put(fl);
                }
            }
            if (!rc) rc = lx_walk_at(0, base, bdev, bino, rel, wflags, out, canon, last);
            kfree(base);
        }
    }
    kfree(rel);
    return rc;
}

int lx_path_node(u64 upath, u32 wflags, lx_node_t **out, char canon[LX_PATH_MAX]) { return at_walk(AT_FDCWD, upath, wflags, false, out, canon, 0); }

/* A path that led nowhere may be /proc/self/fd/<n> for something without a name (a pipe, a memfd): n, or -1. */
static i64 fd_behind(i64 dirfd, u64 upath) {
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -1;
    lx_node_t *n; i64 fd = -1;
    if (!at_walk(dirfd, upath, LX_WALK_NOFOLLOW, false, &n, abs, 0)) { fd = lx_synth_fd(n, proc()->pid); lx_node_put(n); }
    kfree(abs);
    return fd;
}

/* execve: the program's node and canonical path, after the checks for executing it. */
int lx_exec_lookup(u64 upath, char *abs, lx_node_t **out) {
    char *raw = (char *)kmalloc(LX_PATH_MAX);
    if (!raw) return -LX_ENOMEM;
    int rc = get_path(upath, raw);
    if (!rc && !kstrcmp(raw, "/proc/self/exe")) kstrncpy(raw, proc()->exe, LX_PATH_MAX - 1);   /* busybox sh re-runs itself */
    if (!rc) rc = raw[0] ? lx_walk(0, proc()->cwd, raw, 0, out, abs, 0) : -LX_ENOENT;
    kfree(raw);
    if (rc) return rc;
    if ((*out)->type != LX_NT_REG || (rc = lx_node_access(*out, 0, ACC_X))) {
        lx_node_put(*out);
        return rc ? rc : -LX_EACCES;
    }
    return 0;
}

void lx_fd_close_on_exec(lx_proc_t *p) {
    for (u32 i = 0; i < LX_FD_LIMIT; i++) {
        lx_fd_t *s = slot(p, i);
        if (s && s->kind != LX_FD_FREE && s->kind != LX_FD_CLAIMED && (s->flags & O_CLOEXEC)) { lx_fd_t old = *s; kmemset(s, 0, sizeof *s); fd_closed(&old); }
    }
}

/* ── open / close / dup ───────────────────────────────────────────────────── */
static i64 do_open(i64 dirfd, u64 upath, u64 flags, u64 mode) {
    lx_proc_t *p = proc();
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    u32 wf = (flags & O_NOFOLLOW) ? LX_WALK_NOFOLLOW : 0;
    int rc = at_walk(dirfd, upath, wf, false, &n, abs, 0);
    bool created = false;
    if (rc == -LX_ENOENT && !(flags & O_NOFOLLOW)) {
        i64 fd = fd_behind(dirfd, upath);
        lx_file_t *fl = fd >= 0 ? fd_file((u64)fd, 0) : 0;
        if (fl) { n = lx_node_hold(fl->node); kstrncpy(abs, fl->path, LX_PATH_MAX - 1); lx_file_put(fl); rc = 0; }
    }
    if (rc == -LX_ENOENT && (flags & O_CREAT)) {       /* make it in its directory */
        char *last = (char *)kmalloc(LX_NAME_MAX + 1);
        lx_node_t *dir = 0;
        int pr = last ? at_walk(dirfd, upath, LX_WALK_PARENT, false, &dir, abs, last) : -LX_ENOMEM;
        if (!pr) {
            if (dir->type != LX_NT_DIR) pr = -LX_ENOTDIR;
            else if (!dir->ops || !dir->ops->create) pr = -LX_EROFS;           /* as Linux: EROFS before EACCES */
            else if (!(pr = lx_node_access(dir, 0, ACC_W | ACC_X)))
                pr = dir->ops->create(dir, last, (u32)mode & ~proc()->umask & 07777, cred_of_current(), &n);
            if (!pr) {                                                          /* its path: the directory's, then the name */
                u32 l = (u32)kstrlen(abs);
                if (l + 1 + kstrlen(last) >= LX_PATH_MAX) { lx_node_put(n); pr = -LX_ENAMETOOLONG; }
                else { if (l > 1) abs[l++] = '/'; kstrncpy(abs + l, last, LX_PATH_MAX - 1 - l); created = true; }
            }
            lx_node_put(dir);
        }
        if (last) kfree(last);
        rc = pr;
    }
    if (rc) { kfree(abs); return rc; }
    bool writing = (flags & O_ACCMODE) != 0 || (flags & (O_TRUNC | O_APPEND));
    if (!created && (flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) rc = -LX_EEXIST;
    if (!rc && n->type == LX_NT_SOCK && !(flags & O_PATH)) rc = -6;            /* ENXIO: sockets are connected to, not opened */
    if (!rc && n->type == LX_NT_LNK) rc = -LX_ELOOP;                  /* O_NOFOLLOW on a link */
    if (!rc && (flags & O_DIRECTORY) && n->type != LX_NT_DIR) rc = -LX_ENOTDIR;
    if (!rc && writing && n->type == LX_NT_DIR) rc = -LX_EISDIR;
    if (!rc && !(flags & O_PATH) && !created) {     /* a file it just made opens as asked, whatever its mode */
        u32 want = ((flags & O_ACCMODE) != 1 ? ACC_R : 0) | (writing ? ACC_W : 0);
        rc = lx_node_access(n, 0, want);
        if (!rc && writing && !(n->ops && n->ops->write)) rc = -LX_EROFS;
    }
    if (!rc && n->type == LX_NT_CHR && !(flags & O_PATH)) {
        i64 t = lx_pty_open((u32)n->rdev, (u32)flags);
        if (t != 1) { lx_node_put(n); kfree(abs); return t; }
    }
    if (!rc && !(flags & O_PATH) && (flags & O_TRUNC) && n->type == LX_NT_REG && (flags & O_ACCMODE) && n->size)
        if (!(rc = n->ops && n->ops->truncate ? n->ops->truncate(n, 0) : -LX_EROFS)) lx_notify(abs, LX_IN_MODIFY);
    if (!rc && created) lx_notify(abs, LX_IN_CREATE);
    lx_file_t *fl = rc ? 0 : lx_file_new(n, abs);
    if (fl) { fl->wr = (flags & O_ACCMODE) != 0; lx_notify(abs, LX_IN_OPEN | (n->type == LX_NT_DIR ? LX_IN_ISDIR : 0)); }
    kfree(abs);
    if (rc) { lx_node_put(n); return rc; }
    if (!fl) return -LX_ENOMEM;
    int fd = fd_alloc(p, 0);
    if (fd < 0) { lx_file_put(fl); return fd; }
    lx_fd_t *x = slot(p, (u32)fd);
    u64 irq; IRQ_OFF(irq);                           /* filled, then published by its kind */
    kmemset(x, 0, sizeof *x);
    x->obj = fl; x->flags = (u32)flags;
    x->kind = fl->node->type == LX_NT_DIR ? LX_FD_DIR : LX_FD_FILE;
    IRQ_ON(irq);
    return fd;
}
i64 lx_sys_open(u64 path, u64 flags, u64 mode, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return do_open(AT_FDCWD, path, flags, mode);
}
i64 lx_sys_creat(u64 path, u64 mode, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return do_open(AT_FDCWD, path, O_CREAT | O_TRUNC | 1, mode);
}
i64 lx_sys_openat(u64 dirfd, u64 path, u64 flags, u64 mode, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    return do_open((i64)(i32)dirfd, path, flags, mode);
}
i64 lx_sys_close(u64 fd, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    u64 irq; IRQ_OFF(irq);
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) { IRQ_ON(irq); return -LX_EBADF; }
    lx_fd_t old = *x;
    kmemset(x, 0, sizeof *x);
    IRQ_ON(irq);
    fd_closed(&old);
    return 0;
}
/* The new fd shares oldfd's object; close-on-exec is the new fd's own. */
static i64 dup_to(u64 oldfd, int newfd, bool cloexec) {
    lx_fd_t *d = slot_make(proc(), (u32)newfd);
    if (!d) return -LX_ENOMEM;
    u64 irq; IRQ_OFF(irq);                           /* copy and hold as one step */
    lx_fd_t *x = lx_fd_get(oldfd);
    if (!x) { if (d->kind == LX_FD_CLAIMED) d->kind = LX_FD_FREE; IRQ_ON(irq); return -LX_EBADF; }
    lx_fd_t old = *d;
    *d = *x;
    d->flags = cloexec ? (d->flags | O_CLOEXEC) : (d->flags & ~(u32)O_CLOEXEC);
    lx_obj_hold(d);
    IRQ_ON(irq);
    if (old.kind != LX_FD_FREE && old.kind != LX_FD_CLAIMED) fd_closed(&old);
    return newfd;
}
i64 lx_sys_dup(u64 fd, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    if (!lx_fd_get(fd)) return -LX_EBADF;
    int n = fd_alloc(proc(), 0);
    return n < 0 ? n : dup_to(fd, n, false);
}
i64 lx_sys_dup2(u64 fd, u64 nfd, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    i32 n2 = (i32)nfd;
    if (!lx_fd_get(fd) || n2 < 0 || n2 >= LX_FD_LIMIT) return -LX_EBADF;
    if ((i32)fd == n2) return n2;
    return dup_to(fd, n2, false);
}
i64 lx_sys_dup3(u64 fd, u64 nfd, u64 flags, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if ((i32)fd == (i32)nfd || (flags & ~(u64)O_CLOEXEC)) return -LX_EINVAL;
    i32 n2 = (i32)nfd;
    if (!lx_fd_get(fd) || n2 < 0 || n2 >= LX_FD_LIMIT) return -LX_EBADF;
    return dup_to(fd, n2, (flags & O_CLOEXEC) != 0);
}
i64 lx_sys_fcntl(u64 fd, u64 cmd, u64 arg, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    switch (cmd) {
    case 0: case 1030: { if ((i32)arg < 0 || (i32)arg >= LX_FD_LIMIT) return -LX_EINVAL; int n = fd_alloc(proc(), (u32)arg); return n < 0 ? n : dup_to(fd, n, cmd == 1030); }  /* F_DUPFD(_CLOEXEC) */
    case 1: return (x->flags & O_CLOEXEC) ? 1 : 0;                                                 /* F_GETFD */
    case 2: x->flags = (arg & 1) ? (x->flags | O_CLOEXEC) : (x->flags & ~(u32)O_CLOEXEC); return 0; /* F_SETFD */
    case 3: if (x->kind == LX_FD_SOCK) return 2 | (((lx_sock_t *)x->obj)->nonblock ? 0x800 : 0); return x->flags & ~(u32)O_CLOEXEC;                                                       /* F_GETFL */
    case 4: if (x->kind == LX_FD_SOCK) { ((lx_sock_t *)x->obj)->nonblock = (arg & 0x800) != 0; return 0; } x->flags = (x->flags & ~(u32)0xC00) | ((u32)arg & 0xC00); return 0;                     /* F_SETFL: O_APPEND, O_NONBLOCK */
    case 1033: case 1034: {                                          /* F_ADD_SEALS, F_GET_SEALS */
        if (x->kind != LX_FD_FILE) return -LX_EINVAL;
        u32 how = x->flags & O_ACCMODE;
        u64 irq; IRQ_OFF(irq);
        lx_node_t *n = ((lx_file_t *)x->obj)->node;
        i64 rc = 0;
        if (!(n->seals & LX_SEALS)) rc = -LX_EINVAL;
        else if (cmd == 1034) rc = n->seals & 31u;
        else if (arg & ~31ULL) rc = -LX_EINVAL;
        else if (!how || (n->seals & LX_SEAL_SEAL)) rc = -LX_EPERM;
        else if ((arg & LX_SEAL_WRITE) && !(n->seals & LX_SEAL_WRITE) && lx_node_shared_rw(n)) rc = -LX_EBUSY;
        else n->seals |= (u32)arg;
        IRQ_ON(irq);
        return rc;
    }
    case 5: case 6: case 7: case 36: case 37: case 38: {             /* F_GETLK, F_SETLK, F_SETLKW and F_OFD_* */
        u32 ofl; lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
        if (!fl) return -LX_EBADF;
        i64 rc = ofl & O_PATH ? -LX_EBADF : lx_lock_fcntl(fl, ofl, cmd, arg);
        lx_file_put(fl);
        return rc;
    }
    default: return -LX_EINVAL;
    }
}
i64 lx_sys_flock(u64 fd, u64 op, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u32 ofl; lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
    if (!fl) return -LX_EBADF;
    i64 rc = ofl & O_PATH ? -LX_EBADF : lx_lock_flock(fl, op);
    lx_file_put(fl);
    return rc;
}

/* ── read / seek ──────────────────────────────────────────────────────────── */
#define BOUNCE (64u * 1024u)
static i64 file_read_at(lx_file_t *fl, u64 ubuf, u64 n, u64 off) {
    lx_node_t *nd = fl->node;
    if (nd->type == LX_NT_DIR) return -LX_EISDIR;
    if (!nd->ops || !nd->ops->read) return -LX_EINVAL;
    if (n > 0x7FFFF000u) n = 0x7FFFF000u;
    u8 *k = (u8 *)kmalloc(n < BOUNCE ? (u32)(n ? n : 1) : BOUNCE);
    if (!k) return -LX_ENOMEM;
    i64 done = 0;
    while ((u64)done < n) {
        u64 want = n - (u64)done < BOUNCE ? n - (u64)done : BOUNCE;
        i64 r = nd->ops->read(nd, off + (u64)done, k, want);
        if (r < 0) { if (!done) done = r; break; }
        if (r && copy_to_user((void *)(uintptr_t)(ubuf + (u64)done), k, (u32)r)) { if (!done) done = -LX_EFAULT; break; }
        done += r;
        if ((u64)r < want) break;
    }
    kfree(k);
    return done;
}
i64 lx_file_read(u64 fd, u64 buf, u64 n) {
    u32 ofl = 0;
    lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
    if (fl && ((ofl & O_ACCMODE) == 1 || (ofl & O_PATH))) { lx_file_put(fl); return -LX_EBADF; }
    if (fl) {
        i64 r = file_read_at(fl, buf, n, fl->off);
        if (r > 0) fl->off += (u64)r;
        lx_file_put(fl);
        return r;
    }
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind == LX_FD_STDIO) {
        if (x->std != 0) return -LX_EBADF;
        if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
        return lx_console_read(proc()->con, buf, n);
    }
    return lx_obj_read(x, buf, n);
}
i64 lx_sys_pread64(u64 fd, u64 buf, u64 n, u64 off, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    u32 ofl = 0;
    lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
    if (!fl) return lx_fd_get(fd) ? -LX_ESPIPE : -LX_EBADF;
    if ((ofl & O_ACCMODE) == 1 || (ofl & O_PATH)) { lx_file_put(fl); return -LX_EBADF; }
    i64 r = (i64)off < 0 ? -LX_EINVAL : file_read_at(fl, buf, n, off);
    lx_file_put(fl);
    return r;
}
i64 lx_sys_lseek(u64 fd, u64 off, u64 whence, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    u8 kind;
    lx_file_t *fl = fd_file(fd, &kind);
    if (!fl) return lx_fd_get(fd) ? -LX_ESPIPE : -LX_EBADF;
    i64 base = whence == 0 ? 0 : whence == 1 ? (i64)fl->off : whence == 2 ? (i64)(kind == LX_FD_FILE ? fl->node->size : 0) : -1;
    i64 pos = base + (i64)off;
    i64 r = base < 0 || pos < 0 ? -LX_EINVAL : pos;
    if (r >= 0) fl->off = (u64)pos;
    lx_file_put(fl);
    return r;
}

/* ── stat ─────────────────────────────────────────────────────────────────── */
typedef struct {
    u64 dev, ino, nlink; u32 mode, uid, gid, pad0; u64 rdev; i64 size, blksize, blocks;
    i64 atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns; i64 reserved[3];
} lx_stat_t;

static void fill_stat(lx_stat_t *s, const lx_node_t *n) {
    kmemset(s, 0, sizeof *s);
    s->dev = n->dev; s->ino = n->ino; s->nlink = n->nlink ? n->nlink : 1;
    s->mode = lx_node_stmode(n);
    s->uid = n->uid; s->gid = n->gid; s->rdev = n->rdev;
    s->size = (i64)n->size;
    s->blksize = 4096;
    s->blocks = (s->size + 511) / 512;
    s->atime = n->atime; s->mtime = n->mtime; s->ctime = n->ctime;
}
static i64 put_stat(u64 ubuf, lx_stat_t *s) {
    return copy_to_user((void *)(uintptr_t)ubuf, s, sizeof *s) ? -LX_EFAULT : 0;
}
static i64 stat_fd_kernel(u64 fd, lx_stat_t *ps) {
    lx_stat_t s;
    lx_file_t *fl = fd_file(fd, 0);
    if (fl) { fill_stat(ps, fl->node); lx_file_put(fl); return 0; }
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    kmemset(&s, 0, sizeof s);
    if (x->kind == LX_FD_STDIO) {
        s.mode = 0020000u | 0620u;  s.rdev = 0x8800; s.blksize = 1024; s.ino = 3 + x->std; s.nlink = 1;
    } else if (x->kind == LX_FD_PTM || x->kind == LX_FD_PTS) {      /* as their nodes in /dev (lx_fs_synth.c) */
        u32 n = lx_pty_number((lx_pty_t *)x->obj); bool m = x->kind == LX_FD_PTM;
        s.mode = 0020000u | (m ? 0666u : 0620u); s.rdev = m ? 0x502 : 0x8800 + n; s.ino = m ? LX_INO_PTMX : LX_INO_PTS + n; s.dev = LX_DEV_DEV; s.nlink = 1; s.blksize = 1024;
    } else {                                          /* pipes are FIFOs; eventfd / epoll anonymous */
        s.mode = (x->kind == LX_FD_PIPE_R || x->kind == LX_FD_PIPE_W ? 0010000u : x->kind == LX_FD_SOCK ? 0140000u | 0177u : 0) | 0600u;
        s.ino = (u64)(uintptr_t)x->obj >> 4; s.nlink = 1; s.blksize = 4096; s.dev = 0x000c;
    }
    s.uid = user_current_uid();
    *ps = s;
    return 0;
}
static i64 stat_fd(u64 fd, u64 ubuf) {
    lx_stat_t s;
    i64 rc = stat_fd_kernel(fd, &s);
    return rc ? rc : put_stat(ubuf, &s);
}
i64 lx_sys_fstat(u64 fd, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return stat_fd(fd, buf);
}
static i64 stat_at(u64 dirfd, u64 path, u64 flags, lx_stat_t *s, lx_node_t **keep);
i64 lx_sys_newfstatat(u64 dirfd, u64 path, u64 buf, u64 flags, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    lx_stat_t s;
    i64 rc = stat_at(dirfd, path, flags, &s, 0);
    return rc ? rc : put_stat(buf, &s);
}
i64 lx_sys_stat(u64 path, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return lx_sys_newfstatat((u64)(i64)AT_FDCWD, path, buf, 0, 0, 0);
}
i64 lx_sys_lstat(u64 path, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return lx_sys_newfstatat((u64)(i64)AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW, 0, 0);
}

/* ── directories ──────────────────────────────────────────────────────────── */
i64 lx_sys_getdents64(u64 fd, u64 buf, u64 len, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    u8 kind; u32 ofl = 0;
    lx_file_t *fl = fd_file_fl(fd, &kind, &ofl);
    if (!fl) return lx_fd_get(fd) ? -LX_ENOTDIR : -LX_EBADF;
    if (ofl & O_PATH) { lx_file_put(fl); return -LX_EBADF; }
    if (kind != LX_FD_DIR || !fl->node->ops || !fl->node->ops->readdir) { lx_file_put(fl); return -LX_ENOTDIR; }
    u8 *rec = (u8 *)kmalloc(24 + LX_NAME_MAX + 8);
    char *name = (char *)kmalloc(LX_NAME_MAX + 1);
    i64 used = 0;
    if (!rec || !name) used = -LX_ENOMEM;
    while (used >= 0) {
        u64 ck = fl->off, ino; u8 type;
        int r = fl->node->ops->readdir(fl->node, &ck, name, &ino, &type);
        if (r < 0) { if (!used) used = r; break; }
        if (r == 0) break;
        u64 nl = kstrlen(name);
        u64 reclen = (19 + nl + 1 + 7) & ~7ULL;
        if ((u64)used + reclen > len) { if (!used) used = -LX_EINVAL; break; }   /* fl->off stays: it comes next time */
        kmemset(rec, 0, reclen);
        i64 next = (i64)ck;
        kmemcpy(rec, &ino, 8); kmemcpy(rec + 8, &next, 8);
        u16 rl = (u16)reclen; kmemcpy(rec + 16, &rl, 2); rec[18] = type;
        kmemcpy(rec + 19, name, nl);
        if (copy_to_user((void *)(uintptr_t)(buf + (u64)used), rec, (u32)reclen)) { if (!used) used = -LX_EFAULT; break; }
        used += (i64)reclen;
        fl->off = ck;
    }
    if (rec) kfree(rec);
    if (name) kfree(name);
    lx_file_put(fl);
    return used;
}
i64 lx_sys_getcwd(u64 buf, u64 size, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    lx_proc_t *p = proc();
    u64 n = kstrlen(p->cwd) + 1;
    if (size < n) return -LX_ERANGE;
    return copy_to_user((void *)(uintptr_t)buf, p->cwd, (u32)n) ? -LX_EFAULT : (i64)n;
}
static i64 set_cwd(lx_node_t *n, const char *canon) {
    i64 rc = n->type != LX_NT_DIR ? -LX_ENOTDIR : lx_node_access(n, 0, ACC_X);
    if (!rc) { kstrncpy(proc()->cwd, canon, LX_PATH_MAX - 1); proc()->cwd_dev = n->dev; proc()->cwd_ino = n->ino; }
    lx_node_put(n);
    return rc;
}
i64 lx_sys_chdir(u64 path, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    i64 rc = at_walk(AT_FDCWD, path, 0, false, &n, abs, 0);
    if (!rc) rc = set_cwd(n, abs);
    kfree(abs);
    return rc;
}
i64 lx_sys_fchdir(u64 fd, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    lx_file_t *fl = fd_file(fd, 0);
    if (!fl) return lx_fd_get(fd) ? -LX_ENOTDIR : -LX_EBADF;
    i64 rc = set_cwd(lx_node_hold(fl->node), fl->path);
    lx_file_put(fl);
    return rc;
}
i64 lx_sys_faccessat(u64 dirfd, u64 path, u64 mode, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if (mode & ~7ULL) return -LX_EINVAL;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    i64 rc = at_walk((i64)(i32)dirfd, path, 0, false, &n, abs, 0);
    kfree(abs);
    if (rc) return rc;
    rc = lx_node_access(n, 0, (u32)mode & 7);          /* R_OK 4, W_OK 2, X_OK 1 */
    if (!rc && (mode & 2) && n->type != LX_NT_DIR && !(n->ops && n->ops->write)) rc = -LX_EROFS;
    lx_node_put(n);
    return rc;
}
i64 lx_sys_access(u64 path, u64 mode, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return lx_sys_faccessat((u64)(i64)AT_FDCWD, path, mode, 0, 0, 0);
}
i64 lx_sys_readlinkat(u64 dirfd, u64 path, u64 buf, u64 size, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    if ((i64)size <= 0) return -LX_EINVAL;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    char *raw = (char *)kmalloc(LX_PATH_MAX);
    i64 rc = abs && raw ? get_path(path, raw) : -LX_ENOMEM;
    if (!rc && !kstrcmp(raw, "/proc/self/exe")) {
        const char *exe = proc()->exe;
        u64 n = kstrlen(exe);
        if (n > size) n = size;
        rc = copy_to_user((void *)(uintptr_t)buf, exe, (u32)n) ? -LX_EFAULT : (i64)n;
        kfree(abs); kfree(raw);
        return rc;
    }
    lx_node_t *n = 0;
    if (!rc) rc = at_walk((i64)(i32)dirfd, path, LX_WALK_NOFOLLOW, false, &n, abs, 0);
    if (!rc) {
        if (n->type != LX_NT_LNK || !n->ops || !n->ops->readlink) rc = -LX_EINVAL;
        else {
            int len = n->ops->readlink(n, raw, LX_PATH_MAX);
            if (len < 0) rc = len;
            else {
                u64 k = (u64)len < size ? (u64)len : size;
                rc = copy_to_user((void *)(uintptr_t)buf, raw, (u32)k) ? -LX_EFAULT : (i64)k;
            }
        }
        lx_node_put(n);
    }
    if (abs) kfree(abs);
    if (raw) kfree(raw);
    return rc;
}
i64 lx_sys_readlink(u64 path, u64 buf, u64 size, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return lx_sys_readlinkat((u64)(i64)AT_FDCWD, path, buf, size, 0, 0);
}

/* ── the write side ───────────────────────────────────────────────────────── */
static u32 euid(void) { cred_t *c = cred_of_current(); return c ? c->euid : 0; }

static i64 file_write_at(lx_node_t *nd, u64 ubuf, u64 n, u64 off) {
    if (!nd->ops || !nd->ops->write) return -LX_EBADF;
    if (n > 0x7FFFF000u) n = 0x7FFFF000u;
    if (!n) return 0;
    u8 *k = (u8 *)kmalloc(n < BOUNCE ? (u32)n : BOUNCE);
    if (!k) return -LX_ENOMEM;
    i64 done = 0;
    while ((u64)done < n) {
        u64 want = n - (u64)done < BOUNCE ? n - (u64)done : BOUNCE;
        if (copy_from_user(k, (const void *)(uintptr_t)(ubuf + (u64)done), (u32)want)) { if (!done) done = -LX_EFAULT; break; }
        i64 r = nd->ops->write(nd, off + (u64)done, k, want);
        if (r < 0) { if (!done) done = r; break; }
        done += r;
        if ((u64)r < want) break;
    }
    kfree(k);
    return done;
}
/* The file behind fd if it is open for writing: held; else NULL with *err set. */
static lx_file_t *writable_fd(u64 fd, u32 *ofl, i64 *err) {
    u8 kind = 0;
    lx_file_t *fl = fd_file_fl(fd, &kind, ofl);
    *err = -LX_EBADF;
    if (!fl) return 0;
    if (kind == LX_FD_DIR) *err = -LX_EISDIR;
    else if ((*ofl & O_ACCMODE) && !(*ofl & O_PATH)) return fl;
    lx_file_put(fl);
    return 0;
}
i64 lx_file_write(u64 fd, u64 buf, u64 n) {
    u32 ofl; i64 err;
    lx_file_t *fl = writable_fd(fd, &ofl, &err);
    if (!fl) return err;
    u64 off = (ofl & O_APPEND) ? fl->node->size : fl->off;
    i64 r = file_write_at(fl->node, buf, n, off);
    if (r > 0) { fl->off = off + (u64)r; lx_notify(fl->path, LX_IN_MODIFY); }
    lx_file_put(fl);
    return r;
}
/* sendfile and copy_file_range: from file to file, a piece at a time (callers go on until it is done).
 * To anything else sendfile says EINVAL, and then programs read and write themselves. */
#define PIECE (1024u * 1024u)
static i64 copy_between(u64 in, u64 uin, u64 out, u64 uout, u64 n, bool send) {
    u32 ifl = 0, ofl = 0; i64 err, done = 0; u64 io, oo;
    lx_file_t *a = fd_file_fl(in, 0, &ifl), *b;
    if (!a || (ifl & O_ACCMODE) == 1 || (ifl & O_PATH)) { if (a) lx_file_put(a); return a || !lx_fd_get(in) ? -LX_EBADF : -LX_EINVAL; }
    if (!(b = writable_fd(out, &ofl, &err))) { lx_file_put(a); return err == -LX_EBADF && lx_fd_get(out) && lx_fd_get(out)->kind != LX_FD_FILE ? -LX_EINVAL : err; }
    u8 *k = 0;
    if ((uin && copy_from_user(&io, (const void *)(uintptr_t)uin, 8)) || (uout && copy_from_user(&oo, (const void *)(uintptr_t)uout, 8))) { done = -LX_EFAULT; goto end; }
    if (!uin) io = a->off;
    if (!uout) oo = ofl & O_APPEND ? b->node->size : b->off;
    if ((i64)io < 0 || (i64)oo < 0 || a->node->type != LX_NT_REG || b->node->type != LX_NT_REG || !a->node->ops->read || (send && (ofl & O_APPEND))) { done = -LX_EINVAL; goto end; }
    if (n > PIECE) n = PIECE;
    if (a->node == b->node && io < oo + n && oo < io + n) { done = n ? -LX_EINVAL : 0; goto end; }
    if (!(k = (u8 *)kmalloc(BOUNCE))) { done = -LX_ENOMEM; goto end; }
    while ((u64)done < n) {
        u64 want = n - (u64)done < BOUNCE ? n - (u64)done : BOUNCE;
        i64 r = a->node->ops->read(a->node, io + (u64)done, k, want);
        if (r > 0) r = b->node->ops->write(b->node, oo + (u64)done, k, (u64)r);
        if (r <= 0) { if (!done) done = r; break; }
        done += r;
    }
    if (done > 0) {
        io += (u64)done; oo += (u64)done;
        if (!uin) a->off = io; else if (copy_to_user((void *)(uintptr_t)uin, &io, 8)) done = -LX_EFAULT;
        if (!uout) b->off = oo; else if (copy_to_user((void *)(uintptr_t)uout, &oo, 8)) done = -LX_EFAULT;
        lx_notify(b->path, LX_IN_MODIFY);
    }
end:
    kfree(k); lx_file_put(a); lx_file_put(b);
    return done;
}
i64 lx_sys_sendfile(u64 out, u64 in, u64 uoff, u64 n, u64 e, u64 f) { u64 a = 0, b = 0, c = 0, d = 0; UNUSED6; return copy_between(in, uoff, out, 0, n, true); }
i64 lx_sys_copy_file_range(u64 in, u64 uin, u64 out, u64 uout, u64 n, u64 flags) { return flags ? -LX_EINVAL : copy_between(in, uin, out, uout, n, false); }
i64 lx_sys_pwrite64(u64 fd, u64 buf, u64 n, u64 off, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    u32 ofl; i64 err;
    lx_file_t *fl = writable_fd(fd, &ofl, &err);
    if (!fl) { lx_fd_t *x = lx_fd_get(fd); return x && x->kind != LX_FD_FILE && x->kind != LX_FD_DIR ? -LX_ESPIPE : err; }
    i64 r = (i64)off < 0 ? -LX_EINVAL : file_write_at(fl->node, buf, n, off);
    if (r > 0) lx_notify(fl->path, LX_IN_MODIFY);
    lx_file_put(fl);
    return r;
}
i64 lx_sys_fsync(u64 fd, u64 b, u64 c, u64 d, u64 e, u64 f) {   /* fsync, fdatasync, syncfs */
    u64 a = 0; UNUSED6;
    u64 irq = lx_irq_save();
    lx_fd_t *x = lx_fd_get(fd); bool open = x != 0;
    lx_file_t *fl = x && (x->kind == LX_FD_FILE || x->kind == LX_FD_DIR) ? (lx_file_t *)x->obj : 0;
    if (fl) lx_file_hold(fl);
    lx_irq_restore(irq);
    if (!open) return -LX_EBADF;
    if (!fl) return 0;
    i64 rc = fl->node->ops && fl->node->ops->sync ? fl->node->ops->sync(fl->node) : 0;
    lx_file_put(fl);
    return rc;
}
i64 lx_sys_sync(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { UNUSED6; lx_home_sync(); return 0; }
static i64 do_truncate(lx_node_t *n, i64 len) {
    if (len < 0) return -LX_EINVAL;
    if (n->type == LX_NT_DIR) return -LX_EISDIR;
    if (n->type != LX_NT_REG) return -LX_EINVAL;
    return n->ops && n->ops->truncate ? n->ops->truncate(n, (u64)len) : -LX_EROFS;
}
i64 lx_sys_ftruncate(u64 fd, u64 len, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u32 ofl; i64 err;
    lx_file_t *fl = writable_fd(fd, &ofl, &err);
    if (!fl) return err == -LX_EBADF && lx_fd_get(fd) ? -LX_EINVAL : err;
    i64 r = do_truncate(fl->node, (i64)len);
    if (!r) lx_notify(fl->path, LX_IN_MODIFY);
    lx_file_put(fl);
    return r;
}
i64 lx_sys_truncate(u64 path, u64 len, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    i64 rc = at_walk(AT_FDCWD, path, 0, false, &n, abs, 0);
    if (rc) { kfree(abs); return rc; }
    if (n->type != LX_NT_DIR && !(n->ops && n->ops->truncate)) rc = -LX_EROFS;
    if (!rc) rc = lx_node_access(n, 0, ACC_W);
    if (!rc) rc = do_truncate(n, (i64)len);
    if (!rc) lx_notify(abs, LX_IN_MODIFY);
    kfree(abs); lx_node_put(n);
    return rc;
}

/* A file in memory that has no name. */
i64 lx_sys_memfd_create(u64 uname, u64 flags, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    char path[64] = "/memfd:"; u32 n = 7;
    if (flags & ~3ULL) return -LX_EINVAL;                /* CLOEXEC, ALLOW_SEALING; no huge pages */
    for (char ch;; uname++) {
        if (copy_from_user(&ch, (const void *)(uintptr_t)uname, 1)) return -LX_EFAULT;
        if (!ch) break;
        if (n < sizeof path - 12) path[n++] = ch;
    }
    kmemcpy(path + n, " (deleted)", 11);
    cred_t *cr = cred_of_current();
    lx_node_t *nd = lx_fs_tmp_file(cr ? cr->euid : 0, cr ? cr->egid : 0);
    if (!nd) return -LX_ENOMEM;
    nd->seals = LX_SEALS | (flags & 2 ? 0 : LX_SEAL_SEAL);
    lx_file_t *fl = lx_file_new(nd, path);
    if (!fl) { lx_node_put(nd); return -LX_ENOMEM; }
    i64 r = lx_fd_install(LX_FD_FILE, fl, 2u | (flags & 1 ? O_CLOEXEC : 0));
    lx_file_put(fl);                                     /* the descriptor holds it now */
    return r;
}
i64 lx_sys_fallocate(u64 fd, u64 mode, u64 off, u64 len, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    u32 ofl; i64 err;
    if ((i64)off < 0 || (i64)len <= 0) return -LX_EINVAL;
    lx_file_t *fl = writable_fd(fd, &ofl, &err);
    if (!fl) { lx_fd_t *x = lx_fd_get(fd); return x && x->kind != LX_FD_FILE && x->kind != LX_FD_DIR ? -LX_ESPIPE : err; }
    i64 rc = 0;
    if (mode & ~1ULL) rc = -LX_EOPNOTSUPP;               /* only "make it this long" (or not: KEEP_SIZE) */
    else if (off + len > (1ULL << 40)) rc = -LX_EFBIG;
    else if (fl->node->dev == LX_DEV_HOME ? len / PAGE_SIZE >= lx_home_room() : !lx_can_commit(len)) rc = -LX_ENOSPC;
    else if (!mode && off + len > fl->node->size) rc = do_truncate(fl->node, (i64)(off + len));
    lx_file_put(fl);
    return rc;
}

/* (dirfd, path) → its directory (held), canonical path and final name. */
typedef struct { lx_node_t *dir; char canon[LX_PATH_MAX]; char last[LX_NAME_MAX + 1]; } at_parent_t;
static i64 parent_of(i64 dirfd, u64 upath, at_parent_t *ap) {
    i64 rc = at_walk(dirfd, upath, LX_WALK_PARENT, false, &ap->dir, ap->canon, ap->last);
    if (rc == -LX_EEXIST) return -LX_EBUSY;            /* "/" itself */
    return rc;
}
/* Is the name inside the parent a mount point? */
static bool child_is_mount(const at_parent_t *ap) {
    u32 l = (u32)kstrlen(ap->canon);
    if (l + 1 + kstrlen(ap->last) >= LX_PATH_MAX) return false;
    char *p = (char *)kmalloc(LX_PATH_MAX);
    if (!p) return false;
    ksprintf(p, l > 1 ? "%s/%s" : "%s%s", ap->canon, ap->last);
    bool m = lx_is_mountpoint(p);
    kfree(p);
    return m;
}
static bool dotname(const char *s) { return !kstrcmp(s, ".") || !kstrcmp(s, ".."); }
/* Write and search on dir; in a sticky directory only the owner of the entry
 * or of the directory (or root) may remove or rename it. */
static i64 may_change(lx_node_t *dir, lx_node_t *victim) {
    i64 rc = lx_node_access(dir, 0, ACC_W | ACC_X);
    if (rc || !victim || !(dir->mode & 01000)) return rc;
    u32 u = euid();
    return u == 0 || u == victim->uid || u == dir->uid ? 0 : -LX_EPERM;
}
static lx_node_t *lookup_in(at_parent_t *ap) {
    lx_node_t *n = 0;
    if (ap->dir->ops && ap->dir->ops->lookup && !dotname(ap->last) &&
        ap->dir->ops->lookup(ap->dir, ap->last, (u32)kstrlen(ap->last), &n)) n = 0;
    return n;
}

static i64 do_unlink(i64 dirfd, u64 upath, bool dir) {
    at_parent_t *ap = (at_parent_t *)kmalloc(sizeof *ap);
    if (!ap) return -LX_ENOMEM;
    i64 rc = parent_of(dirfd, upath, ap);
    if (rc) { kfree(ap); return rc; }
    lx_node_t *victim = lookup_in(ap);
    if (dotname(ap->last)) rc = dir ? (!kstrcmp(ap->last, ".") ? -LX_EINVAL : -LX_ENOTEMPTY) : -LX_EISDIR;
    else if (!victim) rc = -LX_ENOENT;
    else if (child_is_mount(ap)) rc = -LX_EBUSY;
    else if (!ap->dir->ops || !(dir ? ap->dir->ops->rmdir : ap->dir->ops->unlink)) rc = -LX_EROFS;
    else if (!(rc = may_change(ap->dir, victim)))
        rc = dir ? ap->dir->ops->rmdir(ap->dir, ap->last) : ap->dir->ops->unlink(ap->dir, ap->last);
    if (!rc) {
        if (dir || victim->nlink <= 1) lx_notify_gone(ap->canon, ap->last);
        lx_notify_in(ap->canon, ap->last, LX_IN_DELETE | (dir ? LX_IN_ISDIR : 0));
    }
    if (victim) lx_node_put(victim);
    lx_node_put(ap->dir);
    kfree(ap);
    return rc;
}
#define AT_REMOVEDIR 0x200
i64 lx_sys_unlink(u64 path, u64 b, u64 c, u64 d, u64 e, u64 f) { u64 a = 0; UNUSED6; return do_unlink(AT_FDCWD, path, false); }
i64 lx_sys_rmdir(u64 path, u64 b, u64 c, u64 d, u64 e, u64 f) { u64 a = 0; UNUSED6; return do_unlink(AT_FDCWD, path, true); }
i64 lx_sys_unlinkat(u64 dirfd, u64 path, u64 flags, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    if (flags & ~(u64)AT_REMOVEDIR) return -LX_EINVAL;
    return do_unlink((i64)(i32)dirfd, path, (flags & AT_REMOVEDIR) != 0);
}

/* mkdir and symlink: a new name in a directory. */
static i64 do_make(i64 dirfd, u64 upath, u32 mode, const char *target) {
    at_parent_t *ap = (at_parent_t *)kmalloc(sizeof *ap);
    if (!ap) return -LX_ENOMEM;
    i64 rc = parent_of(dirfd, upath, ap);
    if (rc) { kfree(ap); return rc == -LX_EBUSY ? -LX_EEXIST : rc; }
    lx_node_t *there = lookup_in(ap);
    if (there || dotname(ap->last) || child_is_mount(ap)) rc = -LX_EEXIST;
    else if (!ap->dir->ops || (target ? !ap->dir->ops->symlink : !ap->dir->ops->mkdir)) rc = -LX_EROFS;
    else if (!(rc = lx_node_access(ap->dir, 0, ACC_W | ACC_X)))
        rc = target ? ap->dir->ops->symlink(ap->dir, ap->last, target, cred_of_current())
                    : ap->dir->ops->mkdir(ap->dir, ap->last, mode & ~proc()->umask & 07777, cred_of_current());
    if (!rc) lx_notify_in(ap->canon, ap->last, LX_IN_CREATE | (target ? 0 : LX_IN_ISDIR));
    if (there) lx_node_put(there);
    lx_node_put(ap->dir);
    kfree(ap);
    return rc;
}
i64 lx_sys_mkdir(u64 path, u64 mode, u64 c, u64 d, u64 e, u64 f) { u64 a = 0, b = 0; UNUSED6; return do_make(AT_FDCWD, path, (u32)mode, 0); }
i64 lx_sys_mkdirat(u64 dirfd, u64 path, u64 mode, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return do_make((i64)(i32)dirfd, path, (u32)mode, 0);
}
static i64 do_symlink(u64 utarget, i64 dirfd, u64 upath) {
    char *t = (char *)kmalloc(LX_PATH_MAX);
    if (!t) return -LX_ENOMEM;
    i64 rc = get_path(utarget, t);
    if (!rc && !t[0]) rc = -LX_ENOENT;
    if (!rc) rc = do_make(dirfd, upath, 0777, t);
    kfree(t);
    return rc;
}
i64 lx_sys_symlink(u64 target, u64 path, u64 c, u64 d, u64 e, u64 f) { u64 a = 0, b = 0; UNUSED6; return do_symlink(target, AT_FDCWD, path); }
i64 lx_sys_symlinkat(u64 target, u64 dirfd, u64 path, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return do_symlink(target, (i64)(i32)dirfd, path);
}

static i64 do_rename(i64 ofd, u64 opath, i64 nfd, u64 npath, u32 flags) {
    at_parent_t *o = (at_parent_t *)kmalloc(sizeof *o), *n = (at_parent_t *)kmalloc(sizeof *n);
    if (!o || !n) { if (o) kfree(o); if (n) kfree(n); return -LX_ENOMEM; }
    i64 rc = parent_of(ofd, opath, o);
    if (rc) { kfree(o); kfree(n); return rc; }
    rc = parent_of(nfd, npath, n);
    if (rc) { lx_node_put(o->dir); kfree(o); kfree(n); return rc; }
    lx_node_t *src = lookup_in(o), *dst = lookup_in(n);
    if (dotname(o->last) || dotname(n->last)) rc = -LX_EBUSY;
    else if (!src) rc = -LX_ENOENT;
    else if (child_is_mount(o) || child_is_mount(n)) rc = -LX_EBUSY;
    else if (o->dir->dev != n->dir->dev) rc = -LX_EXDEV;
    else if (!o->dir->ops || !o->dir->ops->rename) rc = -LX_EROFS;
    else if (!(rc = may_change(o->dir, src)) && !(rc = may_change(n->dir, dst)))
        rc = o->dir->ops->rename(o->dir, o->last, n->dir, n->last, flags);
    if (!rc && src != dst) lx_notify_moved(o->canon, o->last, n->canon, n->last, src->type == LX_NT_DIR, dst != 0);
    if (src) lx_node_put(src);
    if (dst) lx_node_put(dst);
    lx_node_put(o->dir); lx_node_put(n->dir);
    kfree(o); kfree(n);
    return rc;
}
static i64 do_link(i64 ofd, u64 opath, i64 nfd, u64 npath, u32 wflags, bool empty_ok) {
    at_parent_t *ap = (at_parent_t *)kmalloc(sizeof *ap);
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    lx_node_t *n = 0;
    i64 rc = ap && abs ? at_walk(ofd, opath, wflags, empty_ok, &n, abs, 0) : -LX_ENOMEM;
    if (abs) kfree(abs);
    if (rc == 1 || rc == 2) rc = -LX_EXDEV;             /* stdio, pipes */
    if (!rc && !(rc = parent_of(nfd, npath, ap))) {
        lx_node_t *there = lookup_in(ap);
        if (there || dotname(ap->last)) rc = -LX_EEXIST;
        else if (n->type == LX_NT_DIR) rc = -LX_EPERM;
        else if (n->dev != ap->dir->dev) rc = -LX_EXDEV;
        else if (!ap->dir->ops || !ap->dir->ops->link) rc = ap->dir->ops && ap->dir->ops->create ? -LX_EPERM : -LX_EROFS;
        else if (!(rc = lx_node_access(ap->dir, 0, ACC_W | ACC_X))) rc = ap->dir->ops->link(ap->dir, ap->last, n);
        if (!rc) lx_notify_in(ap->canon, ap->last, LX_IN_CREATE);
        if (there) lx_node_put(there);
        lx_node_put(ap->dir);
    }
    if (n) lx_node_put(n);
    if (ap) kfree(ap);
    return rc;
}
i64 lx_sys_link(u64 op, u64 np, u64 c, u64 d, u64 e, u64 f) { u64 a = 0, b = 0; UNUSED6; return do_link(AT_FDCWD, op, AT_FDCWD, np, LX_WALK_NOFOLLOW, false); }
i64 lx_sys_linkat(u64 ofd, u64 op, u64 nfd, u64 np, u64 flags, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0, e = 0; UNUSED6;
    if (flags & ~0x1400ULL) return -LX_EINVAL;           /* AT_SYMLINK_FOLLOW, AT_EMPTY_PATH */
    return do_link((i64)(i32)ofd, op, (i64)(i32)nfd, np, flags & 0x400 ? 0 : LX_WALK_NOFOLLOW, (flags & 0x1000) != 0);
}
/* Pages are read when they are needed. */
i64 lx_sys_readahead(u64 fd, u64 off, u64 n, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6; (void)off; (void)n;
    lx_fd_t *x = lx_fd_get(fd);
    return !x ? -LX_EBADF : x->kind == LX_FD_FILE ? 0 : -LX_EINVAL;
}
i64 lx_sys_rename(u64 op, u64 np, u64 c, u64 d, u64 e, u64 f) { u64 a = 0, b = 0; UNUSED6; return do_rename(AT_FDCWD, op, AT_FDCWD, np, 0); }
i64 lx_sys_renameat(u64 ofd, u64 op, u64 nfd, u64 np, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    return do_rename((i64)(i32)ofd, op, (i64)(i32)nfd, np, 0);
}
i64 lx_sys_renameat2(u64 ofd, u64 op, u64 nfd, u64 np, u64 flags, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0, e = 0; UNUSED6;
    return do_rename((i64)(i32)ofd, op, (i64)(i32)nfd, np, (u32)flags);
}

static char *path_copy(const char *s);
/* chmod and utimensat: the owner (or root) changes a node's attributes. */
static i64 set_attr(lx_node_t *n, const lx_attr_t *at, bool owner_only) {
    if (!n->ops || !n->ops->setattr) return -LX_EROFS;
    u32 u = euid();
    if (u != 0 && u != n->uid && (owner_only || lx_node_access(n, 0, ACC_W))) return owner_only ? -LX_EPERM : -LX_EACCES;
    return n->ops->setattr(n, at);
}
/* *path: its canonical path, to be freed (when it went well). */
static i64 node_at(i64 dirfd, u64 upath, u32 wflags, bool empty_ok, lx_node_t **n, char **path) {
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    i64 rc = at_walk(dirfd, upath, wflags, empty_ok, n, abs, 0);
    if (rc) kfree(abs); else *path = abs;
    return rc == 1 || rc == 2 ? -LX_EPERM : rc;          /* stdio, pipes: nothing to change here */
}
static void changed(i64 rc, char *path, const lx_node_t *n) {
    if (!rc) lx_notify(path, LX_IN_ATTRIB | (n->type == LX_NT_DIR ? LX_IN_ISDIR : 0));
    kfree(path);
}
static i64 do_chmod(lx_node_t *n, char *path, u32 mode) {
    lx_attr_t at; kmemset(&at, 0, sizeof at);
    at.valid = LX_ATTR_MODE; at.mode = mode & 07777;
    i64 rc = set_attr(n, &at, true);
    changed(rc, path, n);
    lx_node_put(n);
    return rc;
}
i64 lx_sys_chmod(u64 path, u64 mode, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    lx_node_t *n; char *p; i64 rc = node_at(AT_FDCWD, path, 0, false, &n, &p);
    return rc ? rc : do_chmod(n, p, (u32)mode);
}
i64 lx_sys_fchmodat(u64 dirfd, u64 path, u64 mode, u64 flags, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    if (flags & AT_SYMLINK_NOFOLLOW) return -LX_EOPNOTSUPP;
    lx_node_t *n; char *p; i64 rc = node_at((i64)(i32)dirfd, path, 0, false, &n, &p);
    return rc ? rc : do_chmod(n, p, (u32)mode);
}
i64 lx_sys_fchmod(u64 fd, u64 mode, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    u32 ofl = 0;
    lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
    if (!fl) return lx_fd_get(fd) ? -LX_EPERM : -LX_EBADF;
    if (ofl & O_PATH) { lx_file_put(fl); return -LX_EBADF; }
    lx_node_t *n = lx_node_hold(fl->node);
    char *p = path_copy(fl->path);
    lx_file_put(fl);
    return do_chmod(n, p, (u32)mode);
}
/* Whose it is: only root gives things away; saying what is so already is fine. -1: as it is. */
static i64 do_chown(lx_node_t *n, char *path, u32 uid, u32 gid) {
    lx_attr_t at; kmemset(&at, 0, sizeof at); i64 rc = 0;
    if (uid != ~0u && uid != n->uid) { at.valid |= LX_ATTR_UID; at.uid = uid; }
    if (gid != ~0u && gid != n->gid) { at.valid |= LX_ATTR_GID; at.gid = gid; }
    if (at.valid) rc = euid() ? -LX_EPERM : set_attr(n, &at, true);
    if (at.valid) changed(rc, path, n); else kfree(path);
    lx_node_put(n);
    return rc;
}
i64 lx_sys_fchownat(u64 dirfd, u64 path, u64 uid, u64 gid, u64 flags, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0, e = 0; UNUSED6;
    if (flags & ~0x1100ULL) return -LX_EINVAL;           /* AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH */
    lx_node_t *n; char *p; i64 rc = node_at((i64)(i32)dirfd, path, flags & AT_SYMLINK_NOFOLLOW ? LX_WALK_NOFOLLOW : 0, (flags & 0x1000) != 0, &n, &p);
    return rc ? rc : do_chown(n, p, (u32)uid, (u32)gid);
}
i64 lx_sys_chown(u64 path, u64 uid, u64 gid, u64 d, u64 e, u64 f) { (void)d; (void)e; (void)f; return lx_sys_fchownat((u64)AT_FDCWD, path, uid, gid, 0, 0); }
i64 lx_sys_lchown(u64 path, u64 uid, u64 gid, u64 d, u64 e, u64 f) { (void)d; (void)e; (void)f; return lx_sys_fchownat((u64)AT_FDCWD, path, uid, gid, AT_SYMLINK_NOFOLLOW, 0); }
i64 lx_sys_fchown(u64 fd, u64 uid, u64 gid, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    u32 ofl = 0;
    lx_file_t *fl = fd_file_fl(fd, 0, &ofl);
    if (!fl) return lx_fd_get(fd) ? 0 : -LX_EBADF;       /* a pipe, a terminal: whoever has it */
    if (ofl & O_PATH) { lx_file_put(fl); return -LX_EBADF; }
    lx_node_t *n = lx_node_hold(fl->node);
    char *p = path_copy(fl->path);
    lx_file_put(fl);
    return do_chown(n, p, (u32)uid, (u32)gid);
}
/* preadv, pwritev and their newer forms (whose flags only hint). */
static i64 pvec(u64 fd, u64 iov, u64 cnt, u64 off, bool wr) {
    if (cnt > 1024 || (i64)off < 0) return -LX_EINVAL;
    i64 total = 0;
    for (u64 i = 0; i < cnt; i++) {
        u64 v[2];
        if (copy_from_user(v, (const void *)(uintptr_t)(iov + i * 16), sizeof v)) return total ? total : -LX_EFAULT;
        if (!v[1]) continue;
        i64 r = wr ? lx_sys_pwrite64(fd, v[0], v[1], off + (u64)total, 0, 0) : lx_sys_pread64(fd, v[0], v[1], off + (u64)total, 0, 0);
        if (r < 0) return total ? total : r;
        total += r;
        if ((u64)r < v[1]) break;
    }
    return total;
}
i64 lx_sys_preadv(u64 fd, u64 iov, u64 cnt, u64 off, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    return off == ~0ULL ? lx_sys_readv(fd, iov, cnt, 0, 0, 0) : pvec(fd, iov, cnt, off, false);
}
i64 lx_sys_pwritev(u64 fd, u64 iov, u64 cnt, u64 off, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    return off == ~0ULL ? lx_sys_writev(fd, iov, cnt, 0, 0, 0) : pvec(fd, iov, cnt, off, true);
}
static char *path_copy(const char *s) { u32 n = (u32)kstrlen(s) + 1; char *p = (char *)kmalloc(n); if (p) kmemcpy(p, s, n); return p; }
#define UTIME_NOW  ((1L << 30) - 1)
#define UTIME_OMIT ((1L << 30) - 2)
i64 lx_sys_utimensat(u64 dirfd, u64 path, u64 times, u64 flags, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    i64 ts[4];
    lx_attr_t at; kmemset(&at, 0, sizeof at);
    i64 now = (i64)(lx_realtime_ms() / 1000);
    bool explicit_times = false;
    if (times) {
        if (copy_from_user(ts, (const void *)(uintptr_t)times, sizeof ts)) return -LX_EFAULT;
        for (int i = 0; i < 2; i++) {
            i64 ns = ts[2 * i + 1];
            if (ns == UTIME_OMIT) continue;
            if (ns != UTIME_NOW && (ns < 0 || ns > 999999999)) return -LX_EINVAL;
            if (ns != UTIME_NOW) explicit_times = true;
            at.valid |= i ? LX_ATTR_MTIME : LX_ATTR_ATIME;
            if (i) at.mtime = ns == UTIME_NOW ? now : ts[2]; else at.atime = ns == UTIME_NOW ? now : ts[0];
        }
        if (!at.valid) return 0;
    } else { at.valid = LX_ATTR_ATIME | LX_ATTR_MTIME; at.atime = at.mtime = now; }
    lx_node_t *n; char *name = 0;
    i64 rc;
    if (!path) {                                          /* futimens: the fd itself */
        lx_file_t *fl = fd_file(dirfd, 0);
        if (!fl) return lx_fd_get(dirfd) ? -LX_EPERM : -LX_EBADF;
        n = lx_node_hold(fl->node); name = path_copy(fl->path);
        lx_file_put(fl);
    } else if ((rc = node_at((i64)(i32)dirfd, path, (flags & AT_SYMLINK_NOFOLLOW) ? LX_WALK_NOFOLLOW : 0,
                             (flags & AT_EMPTY_PATH) != 0, &n, &name))) return rc;
    rc = set_attr(n, &at, explicit_times);
    changed(rc, name, n);
    lx_node_put(n);
    return rc;
}
i64 lx_sys_umask(u64 mask, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    lx_proc_t *p = proc();
    u32 old = p->umask;
    p->umask = (u32)mask & 0777;
    return old;
}

/* ── statx, statfs, xattrs, fadvise ───────────────────────────────────────── */
/* What stat would report for (dirfd, path, flags): a node, a stdio fd or a pipe. */
static i64 stat_at(u64 dirfd, u64 path, u64 flags, lx_stat_t *s, lx_node_t **keep) {
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    int rc = at_walk((i64)(i32)dirfd, path, (flags & AT_SYMLINK_NOFOLLOW) ? LX_WALK_NOFOLLOW : 0,
                     (flags & AT_EMPTY_PATH) != 0, &n, abs, 0);
    kfree(abs);
    i64 fd = rc == 1 || rc == 2 ? (i64)(i32)dirfd : rc == -LX_ENOENT && !(flags & AT_SYMLINK_NOFOLLOW) ? fd_behind((i64)(i32)dirfd, path) : -1;
    if (fd >= 0) { if (keep) *keep = 0; return stat_fd_kernel((u64)fd, s); }      /* no file: what fstat says */
    if (rc) return rc;
    fill_stat(s, n);
    if (keep) *keep = n; else lx_node_put(n);
    return 0;
}

typedef struct { i64 sec; u32 nsec; i32 pad; } lx_sxts_t;
typedef struct {
    u32 mask, blksize; u64 attributes; u32 nlink, uid, gid; u16 mode, pad1;
    u64 ino, size, blocks, attributes_mask;
    lx_sxts_t atime, btime, ctime, mtime;
    u32 rdev_major, rdev_minor, dev_major, dev_minor;
    u64 spare[14];
} lx_statx_t;
#define STATX_BASIC_STATS 0x7ffu

/* Linux's dev_t split: major is bits 8..19 (+ 32..43), minor bits 0..7 (+ 20..31). */
static u32 dev_major(u64 d) { return (u32)(((d >> 8) & 0xfff) | ((d >> 32) & ~0xfffULL)); }
static u32 dev_minor(u64 d) { return (u32)((d & 0xff) | ((d >> 12) & ~0xffULL)); }

i64 lx_sys_statx(u64 dirfd, u64 path, u64 flags, u64 mask, u64 buf, u64 f) {
    (void)mask; (void)f;
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH | 0x800 /* AT_NO_AUTOMOUNT */ | 0x6000 /* AT_STATX_SYNC_TYPE */)) return -LX_EINVAL;
    lx_stat_t s;
    i64 rc = stat_at(dirfd, path, flags, &s, 0);
    if (rc) return rc;
    lx_statx_t x;
    kmemset(&x, 0, sizeof x);
    x.mask = STATX_BASIC_STATS; x.blksize = (u32)s.blksize; x.nlink = (u32)s.nlink;
    x.uid = s.uid; x.gid = s.gid; x.mode = (u16)s.mode; x.ino = s.ino; x.size = (u64)s.size; x.blocks = (u64)s.blocks;
    x.atime.sec = s.atime; x.mtime.sec = s.mtime; x.ctime.sec = s.ctime;
    x.rdev_major = dev_major(s.rdev); x.rdev_minor = dev_minor(s.rdev);
    x.dev_major = dev_major(s.dev); x.dev_minor = dev_minor(s.dev);
    return copy_to_user((void *)(uintptr_t)buf, &x, sizeof x) ? -LX_EFAULT : 0;
}

typedef struct { i64 type, bsize; u64 blocks, bfree, bavail, files, ffree; i32 fsid[2]; i64 namelen, frsize, flags, spare[4]; } lx_statfs_t;
static i64 put_statfs(u64 dev, u64 ubuf) {
    lx_statfs_t s;
    kmemset(&s, 0, sizeof s);
    s.bsize = s.frsize = 4096; s.namelen = 255;
    u64 freep = pmm_free_count();
    if (dev == 0x0810) { s.type = 0xEF53; s.flags = 1; s.blocks = lx_home_size(); }        /* ext2, read-only (ST_RDONLY) */
    else if (dev == LX_DEV_HOME) { s.type = 0xEF53; s.blocks = lx_home_size(); s.bfree = s.bavail = lx_home_room(); }     /* the same disk, writable */
    else if (dev == 0x0801) { u64 all = 64u << 20, fr = 0; vfs_home_space(&all, &fr); s.type = 0xEF53; s.namelen = FS_NAME_MAX - 1; s.blocks = all / 4096; s.bfree = s.bavail = fr / 4096; }      /* CareOS's files */
    else if (dev == 0x0016) s.type = 0x9fa0;                                             /* proc */
    else if (dev == 0x0017) { s.type = 0x62656572; s.flags = 1; }                        /* sysfs */
    else if (dev == 0x0018) { s.type = 0xEF53; s.flags = 1; }                            /* /etc */
    else { s.type = 0x01021994; s.blocks = pmm_ram_mib() * 256ULL; s.bfree = s.bavail = freep; }   /* tmpfs, devtmpfs */
    s.files = 1u << 20; s.ffree = 1u << 19;
    s.fsid[0] = (i32)dev;
    return copy_to_user((void *)(uintptr_t)ubuf, &s, sizeof s) ? -LX_EFAULT : 0;
}
i64 lx_sys_statfs(u64 path, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_stat_t s;
    i64 rc = stat_at((u64)(i64)AT_FDCWD, path, 0, &s, 0);
    return rc ? rc : put_statfs(s.dev, buf);
}
i64 lx_sys_fstatfs(u64 fd, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    lx_stat_t s;
    i64 rc = stat_fd_kernel(fd, &s);
    return rc ? rc : put_statfs(s.dev, buf);
}

/* Extended attributes: none are stored anywhere, so every name is absent and
 * every list empty -- after the path or fd itself checks out. */
static i64 xattr_target(u64 kind, u64 a, bool nofollow) {
    if (kind == 2) { lx_stat_t s; return stat_fd_kernel(a, &s); }
    lx_stat_t s;
    return stat_at((u64)(i64)AT_FDCWD, a, nofollow ? AT_SYMLINK_NOFOLLOW : 0, &s, 0);
}
i64 lx_sys_getxattr(u64 p, u64 n, u64 v, u64 s, u64 e, u64 f)  { (void)n; (void)v; (void)s; (void)e; (void)f; i64 rc = xattr_target(0, p, false); return rc ? rc : -LX_ENODATA; }
i64 lx_sys_lgetxattr(u64 p, u64 n, u64 v, u64 s, u64 e, u64 f) { (void)n; (void)v; (void)s; (void)e; (void)f; i64 rc = xattr_target(1, p, true); return rc ? rc : -LX_ENODATA; }
i64 lx_sys_fgetxattr(u64 fd, u64 n, u64 v, u64 s, u64 e, u64 f) { (void)n; (void)v; (void)s; (void)e; (void)f; i64 rc = xattr_target(2, fd, false); return rc ? rc : -LX_ENODATA; }
i64 lx_sys_listxattr(u64 p, u64 l, u64 s, u64 d, u64 e, u64 f)  { (void)l; (void)s; (void)d; (void)e; (void)f; return xattr_target(0, p, false); }
i64 lx_sys_llistxattr(u64 p, u64 l, u64 s, u64 d, u64 e, u64 f) { (void)l; (void)s; (void)d; (void)e; (void)f; return xattr_target(1, p, true); }
i64 lx_sys_flistxattr(u64 fd, u64 l, u64 s, u64 d, u64 e, u64 f) { (void)l; (void)s; (void)d; (void)e; (void)f; return xattr_target(2, fd, false); }

/* fadvise64: advice only; the page cache already reads ahead nothing and keeps what it can. */
i64 lx_sys_fadvise64(u64 fd, u64 off, u64 len, u64 advice, u64 e, u64 f) {
    (void)off; (void)len; (void)e; (void)f;
    if (!lx_fd_get(fd)) return -LX_EBADF;
    if (advice > 5) return -LX_EINVAL;
    lx_fd_t *x = lx_fd_get(fd);
    return (x->kind == LX_FD_PIPE_R || x->kind == LX_FD_PIPE_W) ? -LX_ESPIPE : 0;
}

/* close_range(first, last, flags): CLOSE_RANGE_CLOEXEC (4) marks instead of
 * closing; CLOSE_RANGE_UNSHARE (2) needs nothing (fd tables are not shared). */
i64 lx_sys_close_range(u64 first, u64 last, u64 flags, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    if ((flags & ~6ULL) || (u32)first > (u32)last) return -LX_EINVAL;
    u32 hi = (u32)last >= LX_FD_LIMIT ? LX_FD_LIMIT - 1 : (u32)last;
    for (u32 fd = (u32)first; fd <= hi && fd < LX_FD_LIMIT; fd++) {
        u64 irq; IRQ_OFF(irq);
        lx_fd_t *x = lx_fd_get(fd);
        if (!x) { IRQ_ON(irq); continue; }
        if (flags & 4) { x->flags |= O_CLOEXEC; IRQ_ON(irq); continue; }
        lx_fd_t old = *x;
        kmemset(x, 0, sizeof *x);
        IRQ_ON(irq);
        fd_closed(&old);
    }
    return 0;
}

/* The name of an AF_UNIX socket: made in its directory, or found (connecting
 * takes write permission). A relative path starts at the working directory. */
int lx_sock_node(const char *path, bool make, lx_node_t **out) {
    lx_proc_t *p = proc();
    at_parent_t *ap = (at_parent_t *)kmalloc(sizeof *ap);
    if (!ap) return -LX_ENOMEM;
    i64 rc = lx_walk_at(0, p->cwd, p->cwd_dev, p->cwd_ino, path, make ? LX_WALK_PARENT : 0, make ? &ap->dir : out, ap->canon, ap->last);
    if (!make) {
        if (!rc && (*out)->type != LX_NT_SOCK) rc = -LX_ECONNREFUSED;
        else if (!rc) rc = lx_node_access(*out, 0, ACC_W);
        else *out = 0;
        if (rc && *out) lx_node_put(*out);
    } else if (rc) { if (rc == -LX_EEXIST) rc = -LX_EADDRINUSE; }
    else {
        lx_node_t *there = lookup_in(ap);
        if (there || dotname(ap->last) || child_is_mount(ap)) rc = -LX_EADDRINUSE;
        else if (!ap->dir->ops || !ap->dir->ops->mknod) rc = -LX_EROFS;
        else if (!(rc = lx_node_access(ap->dir, 0, ACC_W | ACC_X)))
            rc = ap->dir->ops->mknod(ap->dir, ap->last, LX_NT_SOCK, 0777 & ~p->umask, cred_of_current(), out);
        if (rc == -LX_EEXIST) rc = -LX_EADDRINUSE;
        if (there) lx_node_put(there);
        lx_node_put(ap->dir);
    }
    kfree(ap);
    return (int)rc;
}
