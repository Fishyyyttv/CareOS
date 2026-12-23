/* CareOS kernel/linux/lx_sock.c -- the socket system calls (see lx_sock.h).
 *
 * User memory is touched only outside the lock, through a kernel buffer; what
 * is about to be received is preceded by a check that its place is writable,
 * so a bad pointer costs no data. */
#include "lx_sock.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);
#define UP(a) ((void *)(uintptr_t)(a))

#define MSG_OOB      1u
#define MSG_PEEK     2u
#define MSG_CTRUNC   8u
#define MSG_TRUNC    0x20u
#define MSG_DONTWAIT 0x40u
#define MSG_WAITALL  0x100u
#define MSG_ERRQUEUE 0x2000u
#define MSG_NOSIGNAL 0x4000u
#define MSG_WAITFORONE 0x10000u
#define MSG_CMSG_CLOEXEC 0x40000000u
#define O_CLOEXEC  0x80000u
#define O_NONBLOCK 0x800u
#define SOL_SOCKET 1
#define SCM_RIGHTS 1
#define SCM_CREDENTIALS 2
#define SCM_MAX_FD 253u
#define IOV_MAX 1024u
#define BYTES_MAX 0x7FFFF000u

/* ── the objects ──────────────────────────────────────────────────────────── */
static lx_sock_t *s_all;
lx_sock_t *lx_sock_first(void) { return s_all; }
lx_ucred_t lx_sock_mycred(void) {
    cred_t *c = cred_of_current(); lx_proc_t *p = lx_proc_current();
    return (lx_ucred_t){ p ? p->pid : 0, c ? c->euid : 0, c ? c->egid : 0 };
}
lx_sock_t *lx_sock_new(u8 family, u8 type, int proto, const lx_sock_ops_t *ops) {
    lx_sock_t *s = (lx_sock_t *)kmalloc(sizeof *s);
    if (!s) return 0;
    kmemset(s, 0, sizeof *s);
    s->family = family; s->type = type; s->proto = proto; s->ops = ops; s->refs = 1;
    s->opt[7] = s->opt[8] = (i32)LX_SOCK_BUF;              /* SO_SNDBUF, SO_RCVBUF */
    lx_waitq_init(&s->wq);
    s->opt[18] = 1;                                        /* SO_RCVLOWAT */
    u64 f = lx_irq_save();
    s->next = s_all; s_all = s;
    lx_irq_restore(f);
    return s;
}
static void end(lx_sock_t *s) {
    u64 f = lx_irq_save();
    bool was = s->dead; s->dead = true;
    lx_waitq_wake(&s->wq);
    lx_irq_restore(f);
    if (!was) s->ops->end(s);
}
void lx_sock_put(lx_sock_t *s) {
    u64 f = lx_irq_save();
    u32 left = --s->refs;
    if (!left) for (lx_sock_t **p = &s_all; *p; p = &(*p)->next) if (*p == s) { *p = s->next; break; }
    lx_irq_restore(f);
    if (!left) kfree(s);
}
void lx_sock_drop(lx_sock_t *s) { if (!s->users) end(s); lx_sock_put(s); }
void lx_sock_hold(lx_sock_t *s) { u64 f = lx_irq_save(); s->refs++; s->users++; lx_irq_restore(f); }
void lx_sock_release(lx_sock_t *s) {
    u64 f = lx_irq_save();
    u32 left = --s->users;
    lx_irq_restore(f);
    if (!left) end(s);
    lx_sock_put(s);
}
void lx_sock_purge(void) {
    for (;;) {
        u64 f = lx_irq_save();
        lx_sock_t *s = s_all;
        while (s && (s->dead || s->kernel)) s = s->next;
        if (s) s->refs++;
        lx_irq_restore(f);
        if (!s) return;
        end(s);
        lx_sock_put(s);
    }
}
void lx_fds_release(lx_fd_t *fds, u32 n) {
    for (u32 i = 0; i < n; i++) lx_obj_release(&fds[i]);
    kfree(fds);
}
u32 lx_sock_poll(lx_sock_t *s, bool sub) {
    if (sub) lx_waitq_add(&s->wq);
    return s->ops->poll(s);
}

static int sock_new(u64 family, u64 type, u64 proto, lx_sock_t **out) {
    u32 t = (u32)type & 0xF;
    const lx_sock_ops_t *ops;
    if ((u32)type & ~(0xFu | O_CLOEXEC | O_NONBLOCK)) return -LX_EINVAL;
    if (family == LX_AF_UNIX) {
        if (proto > 1) return -LX_EPROTONOSUPPORT;
        if (t == 3) t = LX_SOCK_DGRAM;                     /* SOCK_RAW: as Linux */
        if (t != LX_SOCK_STREAM && t != LX_SOCK_DGRAM && t != LX_SOCK_SEQPACKET) return -LX_ESOCKTNOSUPPORT;
        proto = 0;
        ops = &lx_unix_ops;
    } else if (family == LX_AF_INET) {
        if (t != LX_SOCK_STREAM && t != LX_SOCK_DGRAM) return -LX_ESOCKTNOSUPPORT;
        u32 want = t == LX_SOCK_STREAM ? 6 : 17;
        if (proto && proto != want) return -LX_EPROTONOSUPPORT;
        proto = want;
        ops = &lx_inet_ops;
    } else if (family == LX_AF_NETLINK) {
        if (t != 3 && t != LX_SOCK_DGRAM) return -LX_ESOCKTNOSUPPORT;
        if (proto != 0 && proto != 15) return -LX_EPROTONOSUPPORT;     /* NETLINK_ROUTE, NETLINK_KOBJECT_UEVENT */
        ops = &lx_netlink_ops;
    } else return -LX_EAFNOSUPPORT;
    lx_sock_t *s = lx_sock_new((u8)family, (u8)t, (int)proto, ops);
    if (!s) return -LX_ENOMEM;
    if (family == LX_AF_INET && lx_inet_init(s)) { lx_sock_drop(s); return -LX_ENOBUFS; }
    if (family == LX_AF_NETLINK && lx_netlink_init(s)) { lx_sock_drop(s); return -LX_ENOBUFS; }
    s->nonblock = (type & O_NONBLOCK) != 0;
    *out = s;
    return 0;
}
/* The socket behind fd, held for this call. */
static lx_sock_t *get(u64 fd, i64 *err) {
    u64 f = lx_irq_save();
    lx_fd_t *x = lx_fd_get(fd);
    lx_sock_t *s = x && x->kind == LX_FD_SOCK ? (lx_sock_t *)x->obj : 0;
    if (s) s->refs++;
    lx_irq_restore(f);
    *err = x ? -LX_ENOTSOCK : -LX_EBADF;
    return s;
}

/* ── waiting ──────────────────────────────────────────────────────────────── */
u32 lx_sock_deadline(u32 timeo) { u32 d = timeo ? timer_ms_up() + timeo : 0; return timeo && !d ? 1 : d; }
int lx_sock_block(lx_sock_t *s, u32 deadline) {
    if (deadline && (i32)(timer_ms_fine() - deadline) >= 0) return -LX_EAGAIN;
    if (lx_signal_pending_interrupts()) return deadline ? -LX_EINTR : -LX_ERESTARTSYS;
    lx_waitq_add(&s->wq);
    lx_block_slice(deadline);
    lx_waitq_del(&s->wq);
    return 0;
}

/* ── a walk over the caller's iovec ───────────────────────────────────────── */
typedef struct { u64 *v; u32 n, i; u64 off, left; u64 one[2]; } iov_t;      /* v: base, length pairs */
static void iov_one(iov_t *c, u64 base, u64 len) {
    c->one[0] = base; c->one[1] = len > BYTES_MAX ? BYTES_MAX : len;
    c->v = c->one; c->n = 1; c->i = 0; c->off = 0; c->left = c->one[1];
}
static i64 iov_load(iov_t *c, u64 uiov, u64 n, int too_many) {
    kmemset(c, 0, sizeof *c);
    if (n > IOV_MAX) return too_many;
    c->n = (u32)n;
    if (!n) return 0;
    c->v = (u64 *)kmalloc(n * 16);
    if (!c->v) return -LX_ENOMEM;
    if (copy_from_user(c->v, UP(uiov), (u32)n * 16)) { kfree(c->v); return -LX_EFAULT; }
    for (u32 i = 0; i < n; i++) {
        if ((i64)c->v[2 * i + 1] < 0) { kfree(c->v); return -LX_EINVAL; }
        if (c->v[2 * i + 1] > BYTES_MAX - c->left) c->v[2 * i + 1] = BYTES_MAX - c->left;
        c->left += c->v[2 * i + 1];
    }
    return 0;
}
static void iov_free(iov_t *c) { if (c->v && c->v != c->one) kfree(c->v); }
/* The next n bytes: into k, out of k, or (k NULL) only checked for writing, without moving on. */
static i64 iov_step(iov_t *c, u8 *k, u32 n, bool out) {
    u32 i = c->i; u64 off = c->off;
    while (n) {
        if (i >= c->n) return -LX_EFAULT;
        u64 have = c->v[2 * i + 1] - off, at = c->v[2 * i] + off;
        u32 m = have < n ? (u32)have : n;
        if (!m) { i++; off = 0; continue; }
        if (!k ? lx_fault_in(at, m, true) : out ? copy_to_user(UP(at), k, m) : copy_from_user(k, UP(at), m)) return -LX_EFAULT;
        if (k) { k += m; c->left -= m; }
        n -= m; off += m;
    }
    if (k) { c->i = i; c->off = off; }
    return 0;
}

/* ── sending ──────────────────────────────────────────────────────────────── */
static void sigpipe(void) {
    lx_kinfo_t k = { 0, task_current()->id, 0, 0 };
    lx_signal_send_thread(lx_thread_current(), 13, &k);
}
static i64 send_try(lx_sock_t *s, lx_skout_t *o, bool wait, u32 deadline) {
    i64 r;
    u64 f = lx_irq_save();
    while ((r = s->ops->send(s, o)) == -LX_EAGAIN && wait) { int e = lx_sock_block(s, deadline); if (e) { r = e; break; } }
    lx_irq_restore(f);
    if (s->ops->kick) s->ops->kick(s);
    return r;
}
static i64 do_send(lx_sock_t *s, iov_t *c, lx_skout_t *o, u32 flags) {
    if (flags & MSG_OOB) return -LX_EOPNOTSUPP;
    bool wait = !s->nonblock && !(flags & MSG_DONTWAIT);
    u32 deadline = lx_sock_deadline(s->sndtimeo);
    if (o->to && s->ops->resolve && s->type == LX_SOCK_DGRAM) { int rc = s->ops->resolve(s, o->to, o->tolen, &o->dst); if (rc) return rc; }
    bool stream = s->type == LX_SOCK_STREAM;
    u64 total = c->left;
    if (!stream && total > LX_SOCK_BUF) return -LX_EMSGSIZE;
    u32 size = stream && total > LX_SOCK_CHUNK ? LX_SOCK_CHUNK : (u32)total;
    u8 *k = (u8 *)kmalloc(size ? size : 1);
    if (!k) return -LX_ENOBUFS;
    i64 r = 0; u64 done = 0;
    do {
        u32 n = c->left < size ? (u32)c->left : size;
        if (iov_step(c, k, n, false)) { r = -LX_EFAULT; break; }
        for (u32 at = 0; ; ) {
            o->buf = k + at; o->n = n - at;
            r = send_try(s, o, wait, deadline);
            if (r < 0) break;
            at += (u32)r; done += (u64)r;
            if (at >= n || !stream) break;
        }
    } while (r >= 0 && c->left);
    kfree(k);
    if (r == -LX_EPIPE && !done && stream && !(flags & MSG_NOSIGNAL)) sigpipe();
    return done || r >= 0 ? (i64)done : r;
}

typedef struct { u64 name; u32 namelen, pad; u64 iov, iovlen, control, controllen; u32 flags, pad2; } umsg_t;   /* struct msghdr */

/* The control messages of a send: descriptors (held) and credentials. */
static i64 parse_control(const umsg_t *m, lx_skout_t *o) {
    if (!m->control || !m->controllen) return 0;
    if (m->controllen > 8192) return -LX_ENOBUFS;
    u32 len = (u32)m->controllen, at = 0;
    u8 *k = (u8 *)kmalloc(len);
    if (!k) return -LX_ENOMEM;
    i64 rc = copy_from_user(k, UP(m->control), len) ? -LX_EFAULT : 0;
    while (!rc && at + 16 <= len) {
        u64 clen; i32 level, type;
        kmemcpy(&clen, k + at, 8); kmemcpy(&level, k + at + 8, 4); kmemcpy(&type, k + at + 12, 4);
        if (clen < 16 || clen > len - at) { rc = -LX_EINVAL; break; }
        const u8 *d = k + at + 16; u32 dl = (u32)clen - 16;
        if (level != SOL_SOCKET) { }                       /* another layer's: not ours to refuse */
        else if (type == SCM_RIGHTS) {
            u32 n = dl / 4;
            if (n && !o->fds && !(o->fds = (lx_fd_t *)kmalloc(SCM_MAX_FD * sizeof *o->fds))) rc = -LX_ENOMEM;
            if (o->nfds + n > SCM_MAX_FD) rc = -LX_EINVAL;
            u64 f = lx_irq_save();
            for (u32 i = 0; i < n && !rc; i++) {
                i32 fd; kmemcpy(&fd, d + 4 * i, 4);
                lx_fd_t *x = lx_fd_get((u64)(i64)fd);
                if (!x) { rc = -LX_EBADF; break; }
                o->fds[o->nfds] = *x; o->fds[o->nfds].flags &= ~O_CLOEXEC;
                lx_obj_hold(&o->fds[o->nfds++]);
            }
            lx_irq_restore(f);
        } else if (type == SCM_CREDENTIALS) {
            lx_ucred_t c;
            if (dl < sizeof c) { rc = -LX_EINVAL; break; }
            kmemcpy(&c, d, sizeof c);
            if (o->cred.uid && (c.pid != o->cred.pid || c.uid != o->cred.uid || c.gid != o->cred.gid)) rc = -LX_EPERM;
            else o->cred = c;
        } else rc = -LX_EINVAL;
        u64 step = (clen + 7) & ~7ULL;
        if (step > len - at) break;
        at += (u32)step;
    }
    kfree(k);
    return rc;
}
static i64 get_addr(u64 ua, u32 len, u8 k[LX_SA_MAX]) {
    if ((i32)len < 0 || len > LX_SA_MAX) return -LX_EINVAL;
    return len && copy_from_user(k, UP(ua), len) ? -LX_EFAULT : 0;
}
static i64 send_msg(lx_sock_t *s, iov_t *c, const umsg_t *m, u32 flags) {
    u8 to[LX_SA_MAX];
    lx_skout_t o; kmemset(&o, 0, sizeof o);
    o.cred = lx_sock_mycred();
    i64 rc = 0;
    if (m->name && m->namelen) { rc = get_addr(m->name, m->namelen, to); o.to = to; o.tolen = m->namelen; }
    if (!rc) rc = parse_control(m, &o);
    if (!rc) rc = do_send(s, c, &o, flags);
    if (o.fds) lx_fds_release(o.fds, o.nfds);              /* not taken: it was not sent */
    if (o.dst) lx_sock_put(o.dst);
    return rc;
}

/* ── receiving ────────────────────────────────────────────────────────────── */
static i64 recv_try(lx_sock_t *s, lx_skin_t *in, bool wait, u32 deadline) {
    i64 r;
    u64 f = lx_irq_save();
    while ((r = s->ops->recv(s, in)) == -LX_EAGAIN && wait) { int e = lx_sock_block(s, deadline); if (e) { r = e; break; } }
    lx_irq_restore(f);
    if (s->ops->kick) s->ops->kick(s);
    return r;
}
/* in: what came with the first piece. Returns bytes placed; *whole: a datagram's true length. */
static i64 do_recv(lx_sock_t *s, iov_t *c, lx_skin_t *in, u32 flags, i64 *whole) {
    kmemset(in, 0, sizeof *in);
    if (flags & MSG_OOB) return -LX_EINVAL;
    if (flags & MSG_ERRQUEUE) return -LX_EAGAIN;
    bool wait = !s->nonblock && !(flags & MSG_DONTWAIT), stream = s->type == LX_SOCK_STREAM;
    u32 deadline = lx_sock_deadline(s->rcvtimeo);
    if (stream && !c->left) return 0;
    u64 most = stream ? 2 * LX_SOCK_CHUNK : LX_SOCK_BUF;
    u32 size = c->left < most ? (u32)c->left : (u32)most;
    if (!stream && size > 4096 && s->ops->unread(s) < size) { u32 u = s->ops->unread(s); if (u && !wait) size = u; }
    u8 *k = (u8 *)kmalloc(size ? size : 1);
    if (!k) return -LX_ENOMEM;
    in->peek = (flags & MSG_PEEK) != 0;
    i64 r, done = 0;
    for (;;) {
        u32 n = c->left < size ? (u32)c->left : size;
        if ((r = iov_step(c, 0, n, true))) break;
        lx_skin_t more; kmemset(&more, 0, sizeof more);
        lx_skin_t *q = done ? &more : in;
        q->buf = k; q->n = n; q->peek = in->peek;
        r = recv_try(s, q, wait, deadline);
        if (r <= 0) { if (more.fds) lx_fds_release(more.fds, more.nfds); break; }
        *whole = done + r;
        u32 put = (u64)r > n ? n : (u32)r;
        if (iov_step(c, k, put, true)) { r = -LX_EFAULT; break; }
        done += put;
        if (q == &more && more.fds) { in->fds = more.fds; in->nfds = more.nfds; }
        if (!stream || in->peek || q->stop || !c->left) break;
        if (s->ops->unread(s)) continue;
        if (!(flags & MSG_WAITALL) || (s->ops->poll(s) & (LX_POLLERR | LX_POLLHUP | LX_POLLRDHUP))) break;
    }
    kfree(k);
    in->buf = 0;
    return done || r >= 0 ? done : r;
}
static i64 put_addr(u64 ua, u64 ulen, const u8 *k, u32 len) {
    i32 room;
    if (copy_from_user(&room, UP(ulen), 4)) return -LX_EFAULT;
    if (room < 0) return -LX_EINVAL;
    u32 n = (u32)room < len ? (u32)room : len;
    if (n && copy_to_user(UP(ua), k, n)) return -LX_EFAULT;
    return copy_to_user(UP(ulen), &len, 4) ? -LX_EFAULT : 0;
}
/* One control message, as much of it as fits. */
static void put_cmsg(umsg_t *m, u64 *used, int type, const void *d, u32 n, u32 *mflags) {
    u64 room = m->controllen - *used;
    if (room < 16) { *mflags |= MSG_CTRUNC; return; }
    u64 len = 16 + (u64)n;
    if (len > room) { len = room; *mflags |= MSG_CTRUNC; }
    struct { u64 len; i32 level, type; } h = { len, SOL_SOCKET, type };
    if (copy_to_user(UP(m->control + *used), &h, 16) || (len > 16 && copy_to_user(UP(m->control + *used + 16), d, (u32)len - 16))) { *mflags |= MSG_CTRUNC; return; }
    u64 step = (16 + (u64)n + 7) & ~7ULL;
    *used += step < room ? step : room;
}
static void put_rights(umsg_t *m, u64 *used, lx_skin_t *in, u32 flags, u32 *mflags) {
    i32 got[SCM_MAX_FD]; u32 n = 0;
    u64 room = m->controllen - *used, fit = room >= 20 ? (room - 16) / 4 : 0;
    if (fit && lx_fault_in(m->control + *used, 16 + 4 * (fit < in->nfds ? fit : in->nfds), true)) fit = 0;
    while (n < in->nfds && n < fit) {
        lx_fd_t *x = &in->fds[n];
        i64 fd = lx_fd_install(x->kind, x->obj, x->flags | (flags & MSG_CMSG_CLOEXEC ? O_CLOEXEC : 0));
        if (fd < 0) break;
        if (x->kind == LX_FD_STDIO) { lx_fd_t *y = lx_fd_get((u64)fd); if (y) y->std = x->std; }
        got[n++] = (i32)fd;
    }
    if (n < in->nfds) *mflags |= MSG_CTRUNC;
    if (n) put_cmsg(m, used, SCM_RIGHTS, got, n * 4, mflags);
}
static i64 recv_msg(lx_sock_t *s, u64 umsg, u32 flags) {
    umsg_t m; iov_t c; lx_skin_t in; i64 whole = 0;
    if (copy_from_user(&m, UP(umsg), sizeof m)) return -LX_EFAULT;
    i64 r = iov_load(&c, m.iov, m.iovlen, -LX_EMSGSIZE);
    if (r) return r;
    r = do_recv(s, &c, &in, flags, &whole);
    iov_free(&c);
    u32 mf = flags & MSG_CMSG_CLOEXEC; u64 used = 0;
    if (r >= 0) {
        if (in.trunc) mf |= MSG_TRUNC;
        if (!m.control) m.controllen = 0;
        if (s->family == LX_AF_UNIX && s->opt[16]) put_cmsg(&m, &used, SCM_CREDENTIALS, &in.cred, sizeof in.cred, &mf);
        if (in.nfds) put_rights(&m, &used, &in, flags, &mf);
        if (in.trunc && (flags & MSG_TRUNC)) r = whole;
        if (m.name) {
            u32 room = m.namelen, n = in.fromlen < room ? in.fromlen : room;
            if ((i32)room < 0) r = -LX_EINVAL;
            else if (n && copy_to_user(UP(m.name), in.from, n)) r = -LX_EFAULT;
        }
        u64 z = used;
        if (copy_to_user(UP(umsg + 8), &in.fromlen, 4) || copy_to_user(UP(umsg + 40), &z, 8) || copy_to_user(UP(umsg + 48), &mf, 4)) r = -LX_EFAULT;
    }
    if (in.fds) lx_fds_release(in.fds, in.nfds);
    return r;
}

/* ── read, write and their vectors ────────────────────────────────────────── */
static i64 plain(lx_sock_t *s, iov_t *c, bool write, u32 flags) {
    if (write) {
        lx_skout_t o; kmemset(&o, 0, sizeof o);
        o.cred = lx_sock_mycred();
        return do_send(s, c, &o, flags);
    }
    lx_skin_t in; i64 whole;
    i64 r = do_recv(s, c, &in, flags, &whole);
    if (in.fds) lx_fds_release(in.fds, in.nfds);
    return r;
}
i64 lx_sock_rw(lx_sock_t *s, u64 ubuf, u64 n, bool write) {
    iov_t c; iov_one(&c, ubuf, n);
    return plain(s, &c, write, 0);
}
i64 lx_sock_rwv(u64 fd, u64 iov, u64 cnt, bool write) {
    i64 r; lx_sock_t *s = get(fd, &r);
    if (!s) return r;
    iov_t c; r = iov_load(&c, iov, cnt, -LX_EINVAL);
    if (!r) { r = plain(s, &c, write, 0); iov_free(&c); }
    lx_sock_put(s);
    return r;
}

/* ── the calls ────────────────────────────────────────────────────────────── */
#define ARGS u64 a, u64 b, u64 c, u64 d, u64 e, u64 f
#define UNUSED (void)a; (void)b; (void)c; (void)d; (void)e; (void)f

i64 lx_sys_socket(ARGS) {
    UNUSED;
    lx_sock_t *s;
    int rc = sock_new((u32)a, b, (u32)c, &s);
    if (rc) return rc;
    i64 fd = lx_fd_install(LX_FD_SOCK, s, 2 | ((u32)b & O_CLOEXEC));
    lx_sock_drop(s);
    return fd;
}
i64 lx_sys_socketpair(ARGS) {
    UNUSED;
    lx_sock_t *s[2] = {0, 0};
    if ((u32)a != LX_AF_UNIX) return (u32)a == LX_AF_INET ? -LX_EOPNOTSUPP : -LX_EAFNOSUPPORT;
    int rc = sock_new((u32)a, b, (u32)c, &s[0]);
    if (!rc) rc = sock_new((u32)a, b, (u32)c, &s[1]);
    i64 fd[2] = { rc, rc };
    if (!rc) {
        lx_unix_pair(s[0], s[1]);
        for (int i = 0; i < 2 && !rc; i++) if ((fd[i] = lx_fd_install(LX_FD_SOCK, s[i], 2 | ((u32)b & O_CLOEXEC))) < 0) rc = (int)fd[i];
        i32 out[2] = { (i32)fd[0], (i32)fd[1] };
        if (!rc && copy_to_user(UP(d), out, 8)) rc = -LX_EFAULT;
        if (rc) for (int i = 0; i < 2; i++) if (fd[i] >= 0) lx_sys_close((u64)fd[i], 0, 0, 0, 0, 0);
    }
    for (int i = 0; i < 2; i++) if (s[i]) lx_sock_drop(s[i]);
    return rc;
}
i64 lx_sys_bind(ARGS) {
    UNUSED;
    u8 k[LX_SA_MAX]; i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    r = get_addr(b, (u32)c, k);
    if (!r) r = s->ops->bind(s, k, (u32)c);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_connect(ARGS) {
    UNUSED;
    u8 k[LX_SA_MAX]; i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    r = get_addr(b, (u32)c, k);
    if (!r) r = s->ops->connect(s, k, (u32)c, s->nonblock);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_listen(ARGS) {
    UNUSED;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    u64 fl = lx_irq_save();
    r = s->ops->listen(s, (i32)b < 0 ? 4096 : (u32)b);
    lx_irq_restore(fl);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_accept4(ARGS) {
    UNUSED;
    if ((u32)d & ~(O_CLOEXEC | O_NONBLOCK)) return -LX_EINVAL;
    i64 r; lx_sock_t *s = get(a, &r), *n = 0;
    if (!s) return r;
    u32 deadline = lx_sock_deadline(s->rcvtimeo);
    u64 fl = lx_irq_save();
    while ((r = s->ops->accept(s, &n)) == -LX_EAGAIN && !s->nonblock) { int x = lx_sock_block(s, deadline); if (x) { r = x; break; } }
    lx_irq_restore(fl);
    if (!r) {
        n->nonblock = ((u32)d & O_NONBLOCK) != 0;
        r = lx_fd_install(LX_FD_SOCK, n, 2 | ((u32)d & O_CLOEXEC));
        if (r >= 0 && b) {
            u8 k[LX_SA_MAX];
            int len = s->ops->name(n, true, k);
            i64 rc = put_addr(b, c, k, len > 0 ? (u32)len : 0);
            if (rc) { lx_sys_close((u64)r, 0, 0, 0, 0, 0); r = rc; }
        }
        lx_sock_drop(n);
    }
    lx_sock_put(s);
    return r;
}
i64 lx_sys_accept(ARGS) { UNUSED; return lx_sys_accept4(a, b, c, 0, 0, 0); }
static i64 name_call(u64 fd, u64 ua, u64 ulen, bool peer) {
    u8 k[LX_SA_MAX]; i64 r; lx_sock_t *s = get(fd, &r);
    if (!s) return r;
    u64 f = lx_irq_save();
    r = s->ops->name(s, peer, k);
    lx_irq_restore(f);
    if (r >= 0) r = put_addr(ua, ulen, k, (u32)r);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_getsockname(ARGS) { UNUSED; return name_call(a, b, c, false); }
i64 lx_sys_getpeername(ARGS) { UNUSED; return name_call(a, b, c, true); }
i64 lx_sys_shutdown(ARGS) {
    UNUSED;
    if ((u32)b > 2) return -LX_EINVAL;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    u64 fl = lx_irq_save();
    r = s->ops->shutdown(s, (u32)b != 1, (u32)b != 0);
    lx_irq_restore(fl);
    if (s->ops->kick) s->ops->kick(s);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_sendto(ARGS) {
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    iov_t v; iov_one(&v, b, c);
    umsg_t m; kmemset(&m, 0, sizeof m); m.name = e; m.namelen = (u32)f;
    r = send_msg(s, &v, &m, (u32)d);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_recvfrom(ARGS) {
    i64 r, whole = 0; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    iov_t v; iov_one(&v, b, c);
    lx_skin_t in;
    r = do_recv(s, &v, &in, (u32)d, &whole);
    if (r >= 0 && in.trunc && ((u32)d & MSG_TRUNC)) r = whole;
    if (r >= 0 && e) { i64 rc = put_addr(e, f, in.from, in.fromlen); if (rc) r = rc; }
    if (in.fds) lx_fds_release(in.fds, in.nfds);
    lx_sock_put(s);
    return r;
}
static i64 sendmsg_one(lx_sock_t *s, u64 umsg, u32 flags) {
    umsg_t m; iov_t c;
    if (copy_from_user(&m, UP(umsg), sizeof m)) return -LX_EFAULT;
    i64 r = iov_load(&c, m.iov, m.iovlen, -LX_EMSGSIZE);
    if (r) return r;
    r = send_msg(s, &c, &m, flags);
    iov_free(&c);
    return r;
}
i64 lx_sys_sendmsg(ARGS) {
    UNUSED;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    r = sendmsg_one(s, b, (u32)c);
    lx_sock_put(s);
    return r;
}
i64 lx_sys_recvmsg(ARGS) {
    UNUSED;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    r = recv_msg(s, b, (u32)c);
    lx_sock_put(s);
    return r;
}
/* struct mmsghdr: a msghdr, then what was moved, 64 bytes in all. */
static i64 many(u64 fd, u64 vec, u32 n, u32 flags, bool out, u32 deadline) {
    i64 r = 0; u32 done = 0; lx_sock_t *s = get(fd, &r);
    if (!s) return r;
    if (n > IOV_MAX) n = IOV_MAX;
    for (r = 0; done < n; done++) {
        u64 at = vec + 64ULL * done;
        r = out ? sendmsg_one(s, at, flags) : recv_msg(s, at, flags & ~MSG_WAITFORONE);
        if (r < 0) break;
        u32 len = (u32)r;
        if (copy_to_user(UP(at + 56), &len, 4)) { r = -LX_EFAULT; break; }
        if (flags & MSG_WAITFORONE) flags |= MSG_DONTWAIT;
        if ((deadline && (i32)(timer_ms() - deadline) >= 0) || lx_signal_pending_interrupts()) { done++; break; }
    }
    lx_sock_put(s);
    return done ? (i64)done : r;
}
i64 lx_sys_sendmmsg(ARGS) { UNUSED; return many(a, b, (u32)c, (u32)d, true, 0); }
i64 lx_sys_recvmmsg(ARGS) {
    UNUSED;
    u32 deadline = 0;
    if (e) {
        i64 ts[2];
        if (copy_from_user(ts, UP(e), 16)) return -LX_EFAULT;
        if (ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000) return -LX_EINVAL;
        i64 ms = ts[0] > 2000000 ? 2000000000 : ts[0] * 1000 + ts[1] / 1000000;
        deadline = lx_sock_deadline(ms ? (u32)ms : 1);
    }
    return many(a, b, (u32)c, (u32)d, false, deadline);
}

/* ── options ──────────────────────────────────────────────────────────────── */
static bool remembered(int name) {                         /* accepted and told back; they change nothing here */
    switch (name) { case 1: case 2: case 5: case 6: case 9: case 10: case 12: case 15: case 16: case 18: case 29: case 35: case 36: return true; }
    return false;
}
i64 lx_sys_setsockopt(ARGS) {
    UNUSED;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    int level = (int)(u32)b, name = (int)(u32)c; u32 len = (u32)e;
    u8 v[64]; i32 i = 0;
    kmemset(v, 0, sizeof v);
    if ((i32)len < 0) r = -LX_EINVAL;
    else if (len && copy_from_user(v, UP(d), len < sizeof v ? len : (u32)sizeof v)) r = -LX_EFAULT;
    else r = 0;
    kmemcpy(&i, v, 4);
    if (r) { }
    else if (level != SOL_SOCKET) { u32 l = len < sizeof v ? len : (u32)sizeof v; r = s->ops->option ? s->ops->option(s, level, name, v, &l, true) : -LX_EOPNOTSUPP; }
    else if (name == 20 || name == 21) {                   /* SO_RCVTIMEO, SO_SNDTIMEO */
        i64 tv[2]; kmemcpy(tv, v, 16);
        if (len < 16) r = -LX_EINVAL;
        else if (tv[1] < 0 || tv[1] >= 1000000) r = -33;   /* EDOM */
        else {
            u32 ms = tv[0] < 0 ? 0 : tv[0] > 2000000 ? 2000000000u : (u32)(tv[0] * 1000 + (tv[1] + 999) / 1000);
            if (name == 20) s->rcvtimeo = ms; else s->sndtimeo = ms;
        }
    } else if (name == 13) r = len < 8 ? -LX_EINVAL : 0;   /* SO_LINGER: closing never waits */
    else if (len < 4) r = -LX_EINVAL;
    else if (name == 7 || name == 8 || name == 32 || name == 33) {    /* the buffers are fixed; the number is told back */
        i32 lo = name == 7 || name == 32 ? 2304 : 1152, hi = (i32)LX_SOCK_BUF;
        s->opt[name >= 32 ? name - 25 : name] = 2 * (i < lo ? lo : i > hi ? hi : i);
    } else if (remembered(name)) s->opt[name] = name == 12 || name == 18 || name == 36 ? i : i != 0;
    else r = s->family == LX_AF_NETLINK && (name == 26 || name == 27) ? 0 : -LX_ENOPROTOOPT;     /* a filter on what never comes */
    lx_sock_put(s);
    return r;
}
i64 lx_sys_getsockopt(ARGS) {
    UNUSED;
    i64 r; lx_sock_t *s = get(a, &r);
    if (!s) return r;
    int level = (int)(u32)b, name = (int)(u32)c;
    u8 v[128]; u32 have = 4, room = 0; i32 i = 0;
    kmemset(v, 0, sizeof v);
    r = 0;
    if (copy_from_user(&room, UP(e), 4)) r = -LX_EFAULT;
    else if ((i32)room < 0) r = -LX_EINVAL;
    else if (level != SOL_SOCKET) { have = sizeof v; r = s->ops->option ? s->ops->option(s, level, name, v, &have, false) : -LX_EOPNOTSUPP; }
    else {
        u64 fl = lx_irq_save();
        switch (name) {
        case 3:  i = s->type; break;                       /* SO_TYPE */
        case 4:  i = s->ops->error(s); break;              /* SO_ERROR */
        case 13: have = 8; break;                          /* SO_LINGER: off */
        case 17: if (s->family != LX_AF_UNIX) { r = -LX_ENOPROTOOPT; break; }
                 have = sizeof s->peercred; kmemcpy(v, &s->peercred, have);                    /* SO_PEERCRED */
                 if (!s->peer) { i32 none[3] = { 0, -1, -1 }; kmemcpy(v, none, 12); } break;
        case 20: case 21: { u32 ms = name == 20 ? s->rcvtimeo : s->sndtimeo; i64 tv[2] = { ms / 1000, (i64)(ms % 1000) * 1000 }; have = 16; kmemcpy(v, tv, 16); break; }
        case 30: i = s->listening; break;                  /* SO_ACCEPTCONN */
        case 38: i = s->proto; break;                      /* SO_PROTOCOL */
        case 39: i = s->family; break;                     /* SO_DOMAIN */
        case 19: i = 1; break;                             /* SO_SNDLOWAT */
        default: if (name == 7 || name == 8 || remembered(name)) i = s->opt[name]; else r = -LX_ENOPROTOOPT;
        }
        lx_irq_restore(fl);
        if (have == 4) kmemcpy(v, &i, 4);
    }
    if (!r) {
        u32 n = room < have ? room : have;
        if ((n && copy_to_user(UP(d), v, n)) || copy_to_user(UP(e), &n, 4)) r = -LX_EFAULT;
    }
    lx_sock_put(s);
    return r;
}
