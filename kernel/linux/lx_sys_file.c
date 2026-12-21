/* CareOS kernel/linux/lx_sys_file.c -- file descriptors and read-only files.
 * Phase 1: paths resolve straight into the CareOS VFS (guest root = CareOS
 * root; the /linux root arrives in phase 3). Nothing can be written. */
#include "lx.h"
#include "cred.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);
#define UNUSED6 (void)a; (void)b; (void)c; (void)d; (void)e; (void)f

#define AT_FDCWD        (-100)
#define AT_EMPTY_PATH   0x1000
#define O_ACCMODE       3
#define O_CREAT         0x40
#define O_TRUNC         0x200
#define O_APPEND        0x400
#define O_DIRECTORY     0x10000
#define O_CLOEXEC       0x80000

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
/* Every fd closes (the process ended, or its copy failed). */
void lx_fd_free(lx_proc_t *p) {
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

/* Copy a user path (NUL-terminated, < FS_PATH_MAX). */
static int get_path(u64 up, char *out) {
    if (!up) return -LX_EFAULT;
    for (u32 i = 0; i < FS_PATH_MAX; i++) {
        if (copy_from_user(&out[i], (const void *)(uintptr_t)(up + i), 1)) return -LX_EFAULT;
        if (!out[i]) return 0;
    }
    return -LX_ENAMETOOLONG;
}

/* base + rel, lexically normalized ("." and ".." and "//"), into out. */
static int join_norm(const char *base, const char *rel, char *out) {
    char tmp[FS_PATH_MAX * 2];
    u32 n = 0;
    if (rel[0] != '/') { for (const char *s = base; *s && n < sizeof tmp - 1; s++) tmp[n++] = *s; if (n < sizeof tmp - 1) tmp[n++] = '/'; }
    for (const char *s = rel; *s && n < sizeof tmp - 1; s++) tmp[n++] = *s;
    tmp[n] = 0;
    u32 o = 0; out[o++] = '/';
    const char *s = tmp;
    while (*s) {
        while (*s == '/') s++;
        const char *t = s; while (*t && *t != '/') t++;
        u32 len = (u32)(t - s);
        if (len == 0) break;
        if (len == 1 && s[0] == '.') { s = t; continue; }
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (o > 1) { o--; while (o > 1 && out[o - 1] != '/') o--; if (o > 1) o--; }
            s = t; continue;
        }
        if (o > 1) { if (o >= FS_PATH_MAX - 1) return -LX_ENAMETOOLONG; out[o++] = '/'; }
        if (o + len >= FS_PATH_MAX) return -LX_ENAMETOOLONG;
        kmemcpy(out + o, s, len); o += len;
        s = t;
    }
    out[o] = 0;
    return 0;
}

/* Resolve (dirfd, user path) to an absolute normalized path. */
static int at_path(i64 dirfd, u64 upath, char *abs, bool allow_empty) {
    char rel[FS_PATH_MAX];
    int rc = get_path(upath, rel);
    if (rc) return rc;
    lx_proc_t *p = proc();
    if (!rel[0]) {
        if (!allow_empty) return -LX_ENOENT;
        if (dirfd == AT_FDCWD) { kstrncpy(abs, p->cwd, FS_PATH_MAX - 1); return 0; }
        lx_fd_t *f = lx_fd_get((u64)dirfd);
        if (!f) return -LX_EBADF;
        if (f->kind == LX_FD_STDIO) return 1;                /* caller: stat of a stdio fd */
        kstrncpy(abs, f->path, FS_PATH_MAX - 1); return 0;
    }
    const char *base = p->cwd;
    if (rel[0] != '/' && dirfd != AT_FDCWD) {
        lx_fd_t *f = lx_fd_get((u64)dirfd);
        if (!f) return -LX_EBADF;
        if (f->kind != LX_FD_DIR) return -LX_ENOTDIR;
        base = f->path;
    }
    return join_norm(base, rel, abs);
}

/* CareOS mode bits apply to guests exactly as to native programs: search (x)
 * on every directory on the way, then `want` on the node itself. */
static int lx_access(const fs_node_t *n, u32 want) {
    return vfs_access_path(cred_of_current(), n, want) ? -LX_EACCES : 0;
}

/* Resolve abs and check access. A missing node reports EACCES when a
 * directory on the way may not be searched, ENOENT otherwise (as Linux). */
static int lookup(const char *abs, u32 want, fs_node_t **out) {
    fs_node_t *n = vfs_resolve_path(abs);
    if (n) { *out = n; return lx_access(n, want); }
    char dir[FS_PATH_MAX];
    kstrncpy(dir, abs, FS_PATH_MAX - 1); dir[FS_PATH_MAX - 1] = 0;
    for (;;) {
        char *slash = 0;
        for (char *p = dir; *p; p++) if (*p == '/') slash = p;
        if (!slash) return -LX_ENOENT;
        if (slash == dir) slash[1] = 0; else *slash = 0;
        fs_node_t *d = vfs_resolve_path(dir);
        if (d) return d->type != FS_DIR ? -LX_ENOTDIR : lx_access(d, ACC_X) ? -LX_EACCES : -LX_ENOENT;
        if (slash == dir) return -LX_ENOENT;
    }
}

static int ensure_data(fs_node_t *n);
/* execve: absolute path of a user path, after the CareOS checks for executing it. */
int lx_exec_lookup(u64 upath, char *abs, fs_node_t **out) {
    int rc = at_path(AT_FDCWD, upath, abs, false);
    if (rc) return rc < 0 ? rc : -LX_ENOENT;
    if (!kstrcmp(abs, "/proc/self/exe")) kstrncpy(abs, proc()->exe, FS_PATH_MAX - 1);   /* busybox sh re-runs itself */
    rc = lookup(abs, ACC_X, out);
    if (rc) return rc;
    if ((*out)->type != FS_FILE) return -LX_EACCES;
    return ensure_data(*out);
}

void lx_fd_close_on_exec(lx_proc_t *p) {
    for (u32 i = 0; i < LX_FD_LIMIT; i++) {
        lx_fd_t *s = slot(p, i);
        if (s && s->kind != LX_FD_FREE && s->kind != LX_FD_CLAIMED && (s->flags & O_CLOEXEC)) { lx_fd_t old = *s; kmemset(s, 0, sizeof *s); lx_obj_release(&old); }
    }
}

static int ensure_data(fs_node_t *n) {
    if (n->type != FS_FILE) return 0;
    if (n->inode_num && !n->data && n->size) { char dummy; int r = vfs_read(n, &dummy, 1); if (r == -13) return -LX_EACCES; }
    return 0;
}

/* ── open / close / dup ───────────────────────────────────────────────────── */
static i64 do_open(i64 dirfd, u64 upath, u64 flags) {
    lx_proc_t *p = proc();
    char abs[FS_PATH_MAX];
    int rc = at_path(dirfd, upath, abs, false);
    if (rc) return rc;
    if ((flags & O_ACCMODE) != 0 || (flags & (O_CREAT | O_TRUNC | O_APPEND))) return -LX_EROFS;
    fs_node_t *n;
    if ((rc = lookup(abs, ACC_R, &n))) return rc;
    if ((flags & O_DIRECTORY) && n->type != FS_DIR) return -LX_ENOTDIR;
    if ((rc = ensure_data(n))) return rc;
    int fd = fd_alloc(p, 0);
    if (fd < 0) return fd;
    lx_fd_t *f = slot(p, (u32)fd);
    u64 irq; IRQ_OFF(irq);                           /* filled, then published by its kind */
    kmemset(f, 0, sizeof *f);
    f->node = n; f->flags = (u32)flags;
    kstrncpy(f->path, abs, sizeof f->path - 1);
    f->kind = n->type == FS_DIR ? LX_FD_DIR : LX_FD_FILE;
    IRQ_ON(irq);
    return fd;
}
i64 lx_sys_open(u64 path, u64 flags, u64 mode, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6; (void)mode;
    return do_open(AT_FDCWD, path, flags);
}
i64 lx_sys_openat(u64 dirfd, u64 path, u64 flags, u64 mode, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6; (void)mode;
    return do_open((i64)(i32)dirfd, path, flags);
}
i64 lx_sys_close(u64 fd, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    u64 irq; IRQ_OFF(irq);
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) { IRQ_ON(irq); return -LX_EBADF; }
    lx_fd_t old = *x;
    kmemset(x, 0, sizeof *x);
    IRQ_ON(irq);
    lx_obj_release(&old);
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
    if (old.kind != LX_FD_FREE && old.kind != LX_FD_CLAIMED) lx_obj_release(&old);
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
    case 3: return x->flags & ~(u32)O_CLOEXEC;                                                       /* F_GETFL */
    case 4: x->flags = (x->flags & ~(u32)0xC00) | ((u32)arg & 0xC00); return 0;                     /* F_SETFL: O_APPEND, O_NONBLOCK */
    default: return -LX_EINVAL;
    }
}

/* ── read / seek ──────────────────────────────────────────────────────────── */
static i64 file_read_at(lx_fd_t *x, u64 buf, u64 n, u64 off) {
    if (x->kind == LX_FD_DIR) return -LX_EISDIR;
    fs_node_t *nd = x->node;                         /* a sibling's close may clear the entry */
    if (!nd) return -LX_EBADF;
    if (off >= nd->size || !nd->data) return 0;
    u64 left = nd->size - off;
    if (n > left) n = left;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    return copy_to_user((void *)(uintptr_t)buf, nd->data + off, (u32)n) ? -LX_EFAULT : (i64)n;
}
i64 lx_file_read(u64 fd, u64 buf, u64 n) {
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind == LX_FD_STDIO) {
        if (x->std != 0) return -LX_EBADF;
        if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
        return lx_console_read(proc()->con, buf, n);
    }
    if (x->obj) return lx_obj_read(x, buf, n);
    i64 r = file_read_at(x, buf, n, x->off);
    if (r > 0) x->off += (u64)r;
    return r;
}
i64 lx_sys_pread64(u64 fd, u64 buf, u64 n, u64 off, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind != LX_FD_FILE && x->kind != LX_FD_DIR) return -LX_ESPIPE;
    if ((i64)off < 0) return -LX_EINVAL;
    return file_read_at(x, buf, n, off);
}
i64 lx_sys_lseek(u64 fd, u64 off, u64 whence, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind != LX_FD_FILE && x->kind != LX_FD_DIR) return -LX_ESPIPE;
    fs_node_t *nd = x->node;                         /* a sibling's close may clear the entry */
    i64 base = whence == 0 ? 0 : whence == 1 ? (i64)x->off : whence == 2 ? (i64)(x->kind == LX_FD_FILE && nd ? nd->size : 0) : -1;
    if (base < 0) return -LX_EINVAL;
    i64 pos = base + (i64)off;
    if (pos < 0) return -LX_EINVAL;
    x->off = (u64)pos;
    return pos;
}

/* ── stat ─────────────────────────────────────────────────────────────────── */
typedef struct {
    u64 dev, ino, nlink; u32 mode, uid, gid, pad0; u64 rdev; i64 size, blksize, blocks;
    i64 atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns; i64 reserved[3];
} lx_stat_t;

static void fill_stat(lx_stat_t *s, fs_node_t *n) {
    kmemset(s, 0, sizeof *s);
    s->dev = 0x0801;
    s->ino = n->inode_num ? n->inode_num : ((u64)(uintptr_t)n >> 4);
    s->nlink = n->type == FS_DIR ? 2 : 1;
    s->mode = (n->type == FS_DIR ? 0040000u : 0100000u) | (n->permissions & 0777u);
    s->uid = n->uid; s->gid = n->gid;
    s->size = n->type == FS_FILE ? n->size : 4096;
    s->blksize = 4096;
    s->blocks = (s->size + 511) / 512;
}
static i64 put_stat(u64 ubuf, lx_stat_t *s) {
    return copy_to_user((void *)(uintptr_t)ubuf, s, sizeof *s) ? -LX_EFAULT : 0;
}
static i64 stat_fd(lx_fd_t *x, u64 ubuf) {
    lx_stat_t s;
    if (x->kind == LX_FD_STDIO) {
        kmemset(&s, 0, sizeof s);
        s.mode = 0020000u | 0620u;  s.rdev = 0x8800; s.blksize = 1024; s.ino = 3 + x->std; s.nlink = 1;
        s.uid = user_current_uid();
        return put_stat(ubuf, &s);
    }
    if (x->obj) {                                     /* pipes are FIFOs; eventfd / epoll anonymous */
        kmemset(&s, 0, sizeof s);
        s.mode = (x->kind == LX_FD_PIPE_R || x->kind == LX_FD_PIPE_W ? 0010000u : 0) | 0600u;
        s.ino = (u64)(uintptr_t)x->obj >> 4; s.nlink = 1; s.blksize = 4096; s.dev = 0x000c;
        s.uid = user_current_uid();
        return put_stat(ubuf, &s);
    }
    fs_node_t *nd = x->node;
    if (!nd) return -LX_EBADF;
    fill_stat(&s, nd);
    return put_stat(ubuf, &s);
}
i64 lx_sys_fstat(u64 fd, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    return x ? stat_fd(x, buf) : -LX_EBADF;
}
i64 lx_sys_newfstatat(u64 dirfd, u64 path, u64 buf, u64 flags, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    char abs[FS_PATH_MAX];
    int rc = at_path((i64)(i32)dirfd, path, abs, (flags & AT_EMPTY_PATH) != 0);
    if (rc == 1) return stat_fd(lx_fd_get((u64)(i64)(i32)dirfd), buf);
    if (rc) return rc;
    fs_node_t *n;
    if ((rc = lookup(abs, 0, &n))) return rc;
    lx_stat_t s; fill_stat(&s, n);
    return put_stat(buf, &s);
}
i64 lx_sys_stat(u64 path, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return lx_sys_newfstatat((u64)(i64)AT_FDCWD, path, buf, 0, 0, 0);
}

/* ── directories ──────────────────────────────────────────────────────────── */
i64 lx_sys_getdents64(u64 fd, u64 buf, u64 len, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    if (x->kind != LX_FD_DIR) return -LX_ENOTDIR;
    fs_node_t *dir = x->node;
    if (!dir) return -LX_EBADF;
    u64 used = 0;
    for (;;) {
        u64 i = x->off;                                  /* 0 ".", 1 "..", 2.. children */
        const char *name; u8 type; u64 ino;
        if (i == 0) { name = "."; type = 4; ino = 1; }
        else if (i == 1) { name = ".."; type = 4; ino = 2; }
        else {
            if (i - 2 >= dir->child_count) break;
            fs_node_t *ch = dir->children[i - 2];
            if (!ch) { x->off++; continue; }
            name = ch->name; type = ch->type == FS_DIR ? 4 : 8;
            ino = ch->inode_num ? ch->inode_num : ((u64)(uintptr_t)ch >> 4);
        }
        u64 nl = kstrlen(name);
        u64 reclen = (19 + nl + 1 + 7) & ~7ULL;
        if (used + reclen > len) { if (used == 0) return -LX_EINVAL; break; }
        u8 rec[19 + FS_NAME_MAX + 8];
        kmemset(rec, 0, sizeof rec);
        i64 next = (i64)i + 1;
        kmemcpy(rec, &ino, 8); kmemcpy(rec + 8, &next, 8);
        u16 rl = (u16)reclen; kmemcpy(rec + 16, &rl, 2); rec[18] = type;
        kmemcpy(rec + 19, name, nl);
        if (copy_to_user((void *)(uintptr_t)(buf + used), rec, (u32)reclen)) return -LX_EFAULT;
        used += reclen;
        x->off++;
    }
    return (i64)used;
}
i64 lx_sys_getcwd(u64 buf, u64 size, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    lx_proc_t *p = proc();
    u64 n = kstrlen(p->cwd) + 1;
    if (size < n) return -LX_ERANGE;
    return copy_to_user((void *)(uintptr_t)buf, p->cwd, (u32)n) ? -LX_EFAULT : (i64)n;
}
i64 lx_sys_chdir(u64 path, u64 b, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0; UNUSED6;
    char abs[FS_PATH_MAX];
    int rc = at_path(AT_FDCWD, path, abs, false);
    if (rc) return rc;
    fs_node_t *n;
    if ((rc = lookup(abs, 0, &n))) return rc;
    if (n->type != FS_DIR) return -LX_ENOTDIR;
    if (lx_access(n, ACC_X)) return -LX_EACCES;
    kstrncpy(proc()->cwd, abs, FS_PATH_MAX - 1);
    return 0;
}
i64 lx_sys_faccessat(u64 dirfd, u64 path, u64 mode, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    char abs[FS_PATH_MAX];
    int rc = at_path((i64)(i32)dirfd, path, abs, false);
    if (rc) return rc;
    fs_node_t *n;
    if ((rc = lookup(abs, 0, &n))) return rc;
    if (mode & ~7ULL) return -LX_EINVAL;
    if (lx_access(n, (u32)mode & 5)) return -LX_EACCES;   /* R_OK 4, X_OK 1 */
    return (mode & 2) ? -LX_EROFS : 0;
}
i64 lx_sys_access(u64 path, u64 mode, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return lx_sys_faccessat((u64)(i64)AT_FDCWD, path, mode, 0, 0, 0);
}
i64 lx_sys_readlinkat(u64 dirfd, u64 path, u64 buf, u64 size, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    char abs[FS_PATH_MAX];
    int rc = at_path((i64)(i32)dirfd, path, abs, false);
    if (rc) return rc;
    if (!kstrcmp(abs, "/proc/self/exe")) {
        const char *exe = proc()->exe;
        u64 n = kstrlen(exe);
        if (n > size) n = size;
        return copy_to_user((void *)(uintptr_t)buf, exe, (u32)n) ? -LX_EFAULT : (i64)n;
    }
    fs_node_t *n;
    return (rc = lookup(abs, 0, &n)) ? rc : -LX_EINVAL;        /* no symlinks in the CareOS VFS */
}
i64 lx_sys_readlink(u64 path, u64 buf, u64 size, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0; UNUSED6;
    return lx_sys_readlinkat((u64)(i64)AT_FDCWD, path, buf, size, 0, 0);
}
