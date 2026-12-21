/* CareOS kernel/linux/lx_sys_file.c -- file descriptors and the file syscalls.
 * Paths go through the guest file layer (lx_vfs.c): the CareOS-Linux disk at
 * "/", the CareOS VFS at "/careos". An open file or directory is an
 * lx_file_t (offset shared by dup and fork, as on Linux). */
#include "lx.h"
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

/* The open file behind fd, held (a sibling may close the fd meanwhile); NULL if not a file/dir. */
static lx_file_t *fd_file(u64 fd, u8 *kind) {
    u64 f; IRQ_OFF(f);
    lx_fd_t *x = lx_fd_get(fd);
    lx_file_t *fl = x && (x->kind == LX_FD_FILE || x->kind == LX_FD_DIR) ? (lx_file_t *)x->obj : 0;
    if (fl) { lx_file_hold(fl); if (kind) *kind = x->kind; }
    IRQ_ON(f);
    return fl;
}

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
            if (rel[0] != '/' && dirfd != AT_FDCWD) {
                u8 k; lx_file_t *fl = fd_file((u64)dirfd, &k);
                if (!fl) rc = lx_fd_get((u64)dirfd) ? -LX_ENOTDIR : -LX_EBADF;
                else { if (k != LX_FD_DIR) rc = -LX_ENOTDIR; kstrncpy(base, fl->path, LX_PATH_MAX - 1); lx_file_put(fl); }
            }
            if (!rc) rc = lx_walk(0, base, rel, wflags, out, canon, last);
            kfree(base);
        }
    }
    kfree(rel);
    return rc;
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
        if (s && s->kind != LX_FD_FREE && s->kind != LX_FD_CLAIMED && (s->flags & O_CLOEXEC)) { lx_fd_t old = *s; kmemset(s, 0, sizeof *s); lx_obj_release(&old); }
    }
}

/* ── open / close / dup ───────────────────────────────────────────────────── */
static i64 do_open(i64 dirfd, u64 upath, u64 flags) {
    lx_proc_t *p = proc();
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    u32 wf = (flags & O_NOFOLLOW) ? LX_WALK_NOFOLLOW : 0;
    int rc = at_walk(dirfd, upath, wf, false, &n, abs, 0);
    if (rc == -LX_ENOENT && (flags & O_CREAT)) {       /* nothing here can be created yet: read-only (tmpfs comes later) */
        char *last = (char *)kmalloc(LX_NAME_MAX + 1);
        int pr = last ? at_walk(dirfd, upath, LX_WALK_PARENT, false, &n, abs, last) : -LX_ENOMEM;
        if (!pr) { pr = n->type != LX_NT_DIR ? -LX_ENOTDIR : 0; lx_node_put(n); }   /* as Linux: EROFS before EACCES */
        if (last) kfree(last);
        rc = pr ? pr : -LX_EROFS;
    }
    if (rc) { kfree(abs); return rc; }
    bool writing = (flags & O_ACCMODE) != 0 || (flags & (O_TRUNC | O_APPEND));
    if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) rc = -LX_EEXIST;
    if (!rc && n->type == LX_NT_LNK) rc = -LX_ELOOP;                  /* O_NOFOLLOW on a link */
    if (!rc && (flags & O_DIRECTORY) && n->type != LX_NT_DIR) rc = -LX_ENOTDIR;
    if (!rc && writing && n->type == LX_NT_DIR) rc = -LX_EISDIR;
    if (!rc && !(flags & O_PATH)) {
        u32 want = ((flags & O_ACCMODE) != 1 ? ACC_R : 0) | (writing ? ACC_W : 0);
        rc = lx_node_access(n, 0, want);
        if (!rc && writing && !(n->ops && n->ops->write)) rc = -LX_EROFS;
    }
    lx_file_t *fl = rc ? 0 : lx_file_new(n, abs);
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
    lx_file_t *fl = fd_file(fd, 0);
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
    lx_file_t *fl = fd_file(fd, 0);
    if (!fl) return lx_fd_get(fd) ? -LX_ESPIPE : -LX_EBADF;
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
static i64 stat_fd(u64 fd, u64 ubuf) {
    lx_stat_t s;
    lx_file_t *fl = fd_file(fd, 0);
    if (fl) { fill_stat(&s, fl->node); lx_file_put(fl); return put_stat(ubuf, &s); }
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    kmemset(&s, 0, sizeof s);
    if (x->kind == LX_FD_STDIO) {
        s.mode = 0020000u | 0620u;  s.rdev = 0x8800; s.blksize = 1024; s.ino = 3 + x->std; s.nlink = 1;
    } else {                                          /* pipes are FIFOs; eventfd / epoll anonymous */
        s.mode = (x->kind == LX_FD_PIPE_R || x->kind == LX_FD_PIPE_W ? 0010000u : 0) | 0600u;
        s.ino = (u64)(uintptr_t)x->obj >> 4; s.nlink = 1; s.blksize = 4096; s.dev = 0x000c;
    }
    s.uid = user_current_uid();
    return put_stat(ubuf, &s);
}
i64 lx_sys_fstat(u64 fd, u64 buf, u64 c, u64 d, u64 e, u64 f) {
    u64 a = 0, b = 0; UNUSED6;
    return stat_fd(fd, buf);
}
i64 lx_sys_newfstatat(u64 dirfd, u64 path, u64 buf, u64 flags, u64 e, u64 f) {
    u64 a = 0, b = 0, c = 0, d = 0; UNUSED6;
    char *abs = (char *)kmalloc(LX_PATH_MAX);
    if (!abs) return -LX_ENOMEM;
    lx_node_t *n;
    int rc = at_walk((i64)(i32)dirfd, path, (flags & AT_SYMLINK_NOFOLLOW) ? LX_WALK_NOFOLLOW : 0,
                     (flags & AT_EMPTY_PATH) != 0, &n, abs, 0);
    kfree(abs);
    if (rc == 1 || rc == 2) return stat_fd((u64)(i64)(i32)dirfd, buf);
    if (rc) return rc;
    lx_stat_t s; fill_stat(&s, n);
    lx_node_put(n);
    return put_stat(buf, &s);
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
    u8 kind;
    lx_file_t *fl = fd_file(fd, &kind);
    if (!fl) return lx_fd_get(fd) ? -LX_ENOTDIR : -LX_EBADF;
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
    if (!rc) kstrncpy(proc()->cwd, canon, LX_PATH_MAX - 1);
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
