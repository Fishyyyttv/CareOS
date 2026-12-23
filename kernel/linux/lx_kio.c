/* CareOS kernel/linux/lx_kio.c -- see lx_kio.h. */
#include "lx_kio.h"
#include "lx_sock.h"

struct lx_sock *lxk_listen(const char *path, u32 uid, u32 gid) {
    lx_node_t *n = 0;
    u32 len = (u32)kstrlen(path) + 1;
    if (len > 108) return 0;
    lx_vfs_unlink_path(path);                              /* a name left behind */
    if (lx_vfs_mksock_owned(path, 0700, uid, gid, &n)) return 0;
    lx_sock_t *s = lx_sock_new(LX_AF_UNIX, LX_SOCK_STREAM, 0, &lx_unix_ops);
    if (!s) { lx_node_put(n); return 0; }
    u64 f = lx_irq_save();
    s->kernel = true; s->users = 1; s->node = n; s->bound = true;
    s->addr[0] = LX_AF_UNIX; s->addr[1] = 0; kmemcpy(s->addr + 2, path, len); s->addrlen = 2 + len;
    int rc = s->ops->listen(s, 16);
    lx_irq_restore(f);
    if (rc) { lx_sock_release(s); return 0; }
    return s;
}
struct lx_sock *lxk_connect(const char *path, u32 uid, u32 gid) {
    u8 a[2 + 108] = { LX_AF_UNIX, 0 }; u32 len = (u32)kstrlen(path) + 1;
    if (len > 108) return 0;
    kmemcpy(a + 2, path, len);
    lx_sock_t *s = lx_sock_new(LX_AF_UNIX, LX_SOCK_STREAM, 0, &lx_unix_ops);
    if (!s) return 0;
    u64 f = lx_irq_save();
    s->kernel = true; s->users = 1;
    int rc = s->ops->connect(s, a, 2 + len, true);
    if (!rc) s->peer->peercred = (lx_ucred_t){ 1, uid, gid };       /* nobody has accepted it yet */
    lx_irq_restore(f);
    if (rc) { lx_sock_release(s); return 0; }
    return s;
}
void lxk_unlisten(struct lx_sock *s, const char *path) { lx_vfs_unlink_path(path); lx_sock_release(s); }

struct lx_sock *lxk_accept(struct lx_sock *s, u32 *session) {
    lx_sock_t *n = 0;
    u64 f = lx_irq_save();
    int rc = s->ops->accept(s, &n);
    if (!rc) { n->users++; n->kernel = true; }             /* the reference it came with, and a "descriptor" */
    lx_irq_restore(f);
    if (rc) return 0;
    lx_proc_t *p = lx_proc_get(n->peercred.pid);
    *session = p ? p->session : 0;
    if (p) { p->shows = true; lx_proc_put(p); }
    return n;
}
void lxk_close(struct lx_sock *s) { lx_sock_release(s); }
void lxk_wait(struct lx_sock *const *s, u32 n, u32 until) {
    bool ready = false;
    u64 f = lx_irq_save();                                 /* from the look to the sleep: no wake-up is lost */
    for (u32 i = 0; i < n; i++) if (s[i]) { lx_waitq_add(&s[i]->wq); ready |= (s[i]->ops->poll(s[i]) & (LX_POLLIN | LX_POLLHUP | LX_POLLERR)) != 0; }
    if (!ready) task_block_timed(until ? until : 1);
    task_yield();
    for (u32 i = 0; i < n; i++) if (s[i]) lx_waitq_del(&s[i]->wq);
    lx_irq_restore(f);
}

i64 lxk_send(struct lx_sock *s, const u8 *b, u32 n, const lx_fd_t *fds, u32 nfds) {
    lx_skout_t o; kmemset(&o, 0, sizeof o);
    o.buf = b; o.n = n;
    if (nfds) {
        if (!(o.fds = (lx_fd_t *)kmalloc(nfds * sizeof *o.fds))) return 0;
        for (u32 i = 0; i < nfds; i++) { o.fds[i] = fds[i]; lx_obj_hold(&o.fds[i]); }
        o.nfds = nfds;
    }
    u64 f = lx_irq_save();
    i64 r = s->ops->send(s, &o);
    lx_irq_restore(f);
    if (o.nfds) lx_fds_release(o.fds, o.nfds);             /* not taken */
    return r == -LX_EAGAIN || r == -LX_ENOBUFS ? 0 : r;
}
i64 lxk_recv(struct lx_sock *s, u8 *b, u32 n, lx_fd_t **fds, u32 *nfds) {
    lx_skin_t in; kmemset(&in, 0, sizeof in);
    in.buf = b; in.n = n;
    u64 f = lx_irq_save();
    i64 r = s->ops->recv(s, &in);
    lx_irq_restore(f);
    *fds = in.fds; *nfds = in.nfds;
    return r == -LX_EAGAIN ? 0 : r == 0 ? -LX_EPIPE : r;
}

static lx_node_t *node_of(const lx_fd_t *f) {
    lx_node_t *n = f->kind == LX_FD_FILE && f->obj ? ((lx_file_t *)f->obj)->node : 0;
    return n && n->type == LX_NT_REG && n->ops && n->ops->read ? n : 0;
}
i64 lxk_size(const lx_fd_t *f) { lx_node_t *n = node_of(f); return n ? (i64)n->size : -1; }
bool lxk_read(const lx_fd_t *f, u64 off, void *to, u32 n) {
    lx_node_t *nd = node_of(f);
    return nd && nd->ops->read(nd, off, to, n) == (i64)n;
}
bool lxk_text(lx_fd_t *f, const char *s, u32 n) {
    lx_node_t *nd = lx_fs_tmp_file(0, 0);
    if (!nd) return false;
    if (nd->ops->write(nd, 0, s, n) != (i64)n) { lx_node_put(nd); return false; }
    nd->seals = LX_SEALS | LX_SEAL_SEAL | LX_SEAL_SHRINK | LX_SEAL_GROW | LX_SEAL_WRITE;
    lx_file_t *fl = lx_file_new(nd, "/memfd:careos (deleted)");
    if (!fl) { lx_node_put(nd); return false; }
    *f = (lx_fd_t){ .kind = LX_FD_FILE, .obj = fl };       /* the reference it came with */
    return true;
}
bool lxk_pipe(lx_fd_t *r, lx_fd_t *w) {
    lx_pipe_t *p = lx_pipe_new();
    if (!p) return false;
    *r = (lx_fd_t){ .kind = LX_FD_PIPE_R, .obj = p }; *w = (lx_fd_t){ .kind = LX_FD_PIPE_W, .obj = p };
    lx_obj_hold(r); lx_obj_hold(w);
    return true;
}
i64 lxk_pipe_read(lx_fd_t *r, u8 *b, u32 n) { return r->kind == LX_FD_PIPE_R ? lx_pipe_kio((lx_pipe_t *)r->obj, b, n, false) : 0; }
i64 lxk_pipe_write(lx_fd_t *w, const u8 *b, u32 n) { return w->kind == LX_FD_PIPE_W ? lx_pipe_kio((lx_pipe_t *)w->obj, (u8 *)(uintptr_t)b, n, true) : -LX_EPIPE; }

static lx_node_t *walk(const char *path, u8 type) {
    lx_node_t *n = 0; char *canon = (char *)kmalloc(LX_PATH_MAX);
    lx_vfs_init();
    int rc = canon ? lx_walk(0, "/", path, 0, &n, canon, 0) : -LX_ENOMEM;
    kfree(canon);
    if (rc) return 0;
    if (n->type == type && !lx_node_access(n, 0, ACC_R)) return n;
    lx_node_put(n);
    return 0;
}
i64 lxk_file(const char *path, void *buf, u32 cap) {
    task_hold();
    lx_node_t *n = walk(path, LX_NT_REG);
    i64 r = !n ? -LX_ENOENT : n->size > cap || !n->ops->read ? -LX_EFBIG : n->ops->read(n, 0, buf, n->size);
    if (n) lx_node_put(n);
    task_release();
    return r;
}
bool lxk_dir(const char *path, u64 *at, char name[256]) {
    task_hold();
    lx_node_t *n = walk(path, LX_NT_DIR);
    u64 ino; u8 type;
    bool more = n && n->ops->readdir && n->ops->readdir(n, at, name, &ino, &type) == 1;
    if (n) lx_node_put(n);
    task_release();
    return more;
}
