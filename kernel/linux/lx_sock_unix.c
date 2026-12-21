/* CareOS kernel/linux/lx_sock_unix.c -- AF_UNIX: stream, datagram, seqpacket.
 *
 * What is sent goes straight into the receiver's queue as a message: data, the
 * sender's credentials and descriptors in flight. Ending a socket drops its
 * messages, which may hold the last descriptor of another socket, and so on;
 * that runs off one list, never by recursion. */
#include "lx_sock.h"

struct lx_skmsg {
    lx_skmsg_t *next;
    u32 charge, cap, off, len;              /* data[off, len) is unread */
    lx_ucred_t cred;
    lx_fd_t *fds; u32 nfds;
    u32 fromlen; u8 from[2 + 108];
    u8 data[];
};

/* ── dropping messages ────────────────────────────────────────────────────── */
static lx_skmsg_t *s_drop;
static bool s_dropping;
static void drop_all(lx_skmsg_t *m) {
    if (!m) return;
    lx_skmsg_t *t = m;
    while (t->next) t = t->next;
    u64 f = lx_irq_save();
    t->next = s_drop; s_drop = m;
    bool mine = !s_dropping;
    if (mine) s_dropping = true;
    while (mine && (m = s_drop)) {
        s_drop = m->next;
        lx_irq_restore(f);
        if (m->fds) lx_fds_release(m->fds, m->nfds);     /* may come back here: it only queues then */
        kfree(m);
        f = lx_irq_save();
    }
    if (mine) s_dropping = false;
    lx_irq_restore(f);
}

/* ── names ────────────────────────────────────────────────────────────────── */
/* A sockaddr_un as given: 0 and either path (NUL-terminated) or, for an abstract name, *abs. */
static int parse(const u8 *a, u32 len, char path[109], bool *abs) {
    if (len < 2 || len > 2 + 108) return -LX_EINVAL;
    if ((a[0] | a[1] << 8) != LX_AF_UNIX) return -LX_EINVAL;
    *abs = len > 2 && !a[2];
    kmemset(path, 0, 109);
    if (!*abs && len > 2) kmemcpy(path, a + 2, len - 2);
    return 0;
}
static bool same_name(const lx_sock_t *s, const u8 *a, u32 len) {
    if (s->addrlen != len || !s->bound || s->node || s->dead) return false;
    for (u32 i = 2; i < len; i++) if (s->addr[i] != a[i]) return false;
    return true;
}
static lx_sock_t *find_abstract(const u8 *a, u32 len) {        /* locked */
    for (lx_sock_t *s = lx_sock_first(); s; s = s->next)
        if (s->family == LX_AF_UNIX && s->addrlen > 2 && same_name(s, a, len)) return s;
    return 0;
}
/* The live socket that has this name, held. */
static int un_resolve(lx_sock_t *me, const u8 *a, u32 len, lx_sock_t **out) {
    char path[109]; bool abs; lx_node_t *n = 0;
    int rc = parse(a, len, path, &abs);
    if (rc) return rc;
    if (len == 2) return -LX_EINVAL;
    if (!abs && (rc = lx_sock_node(path, false, &n))) return rc;
    lx_sock_t *t = 0;
    u64 f = lx_irq_save();
    if (abs) t = find_abstract(a, len);
    else for (t = lx_sock_first(); t; t = t->next) if (t->node == n && !t->dead) break;
    if (t) t->refs++;
    lx_irq_restore(f);
    if (n) lx_node_put(n);
    if (!t) return -LX_ECONNREFUSED;
    if (t->type != me->type) { lx_sock_put(t); return -LX_EPROTOTYPE; }
    *out = t;
    return 0;
}
static int un_bind(lx_sock_t *s, const u8 *a, u32 len) {
    char path[109]; bool abs; lx_node_t *n = 0;
    int rc = parse(a, len, path, &abs);
    if (rc) return rc;
    if (s->addrlen) return -LX_EINVAL;
    if (len > 2 && !abs) {
        if ((rc = lx_sock_node(path, true, &n))) return rc;
        u64 f = lx_irq_save();
        if (s->addrlen) { rc = -LX_EINVAL; }
        else {
            u32 l = (u32)kstrlen(path) + 1;
            s->node = n; n = 0;
            s->addr[0] = LX_AF_UNIX; s->addr[1] = 0;
            if (l > 108) l = 108;
            kmemcpy(s->addr + 2, path, l); s->addrlen = 2 + l; s->bound = true;
        }
        lx_irq_restore(f);
        if (n) lx_node_put(n);
        return rc;
    }
    static u32 s_auto;
    u64 f = lx_irq_save();
    if (s->addrlen) rc = -LX_EINVAL;
    else if (len == 2) {                                   /* the system picks: five hex digits */
        u8 t[8] = { LX_AF_UNIX, 0, 0 };
        for (u32 tries = 0; ; tries++) {
            u32 v = s_auto++ & 0xFFFFF;
            for (int i = 0; i < 5; i++) t[3 + i] = (u8)"0123456789abcdef"[v >> (16 - 4 * i) & 15];
            if (!find_abstract(t, 8)) break;
            if (tries > 0xFFFFF) { rc = -LX_ENOSPC; break; }
        }
        if (!rc) { kmemcpy(s->addr, t, 8); s->addrlen = 8; s->bound = true; }
    } else if (find_abstract(a, len)) rc = -LX_EADDRINUSE;
    else { kmemcpy(s->addr, a, len); s->addrlen = len; s->bound = true; }
    lx_irq_restore(f);
    return rc;
}
static int un_name(lx_sock_t *s, bool peer, u8 *out) {
    if (peer) { if (!s->peer) return -LX_ENOTCONN; s = s->peer; }
    out[0] = LX_AF_UNIX; out[1] = 0;
    if (!s->addrlen) return 2;
    kmemcpy(out, s->addr, s->addrlen);
    return (int)s->addrlen;
}

/* ── connections ──────────────────────────────────────────────────────────── */
static bool dgram(const lx_sock_t *s) { return s->type == LX_SOCK_DGRAM; }
static void join(lx_sock_t *a, lx_sock_t *b) {              /* locked */
    a->peer = b; b->refs++; b->peer = a; a->refs++;
}
int lx_unix_pair(lx_sock_t *a, lx_sock_t *b) {
    u64 f = lx_irq_save();
    join(a, b);
    a->peercred = b->peercred = lx_sock_mycred();
    lx_irq_restore(f);
    return 0;
}
static int un_listen(lx_sock_t *s, u32 backlog) {
    if (dgram(s)) return -LX_EOPNOTSUPP;
    if (!s->addrlen || s->peer) return -LX_EINVAL;
    s->listening = true; s->backlog = backlog > 4096 ? 4096 : backlog;
    s->cred = lx_sock_mycred();
    lx_waitq_wake(&s->wq);
    return 0;
}
static int un_connect(lx_sock_t *s, const u8 *a, u32 len, bool nonblock) {
    lx_sock_t *t = 0, *old = 0;
    if (dgram(s) && len >= 2 && !(a[0] | a[1])) {          /* AF_UNSPEC: no peer any more */
        u64 f = lx_irq_save(); old = s->peer; s->peer = 0; lx_irq_restore(f);
        if (old) lx_sock_put(old);
        return 0;
    }
    int rc = un_resolve(s, a, len, &t);
    if (rc) return rc;
    if (dgram(s)) {
        u64 f = lx_irq_save();
        if (t->peer && t->peer != s) rc = -LX_EPERM;
        else { old = s->peer; s->peer = t; t = 0; }
        lx_irq_restore(f);
        if (old) lx_sock_put(old);
        if (t) lx_sock_put(t);
        return rc;
    }
    lx_sock_t *n = lx_sock_new(LX_AF_UNIX, s->type, 0, &lx_unix_ops);     /* the server's end */
    if (!n) { lx_sock_put(t); return -LX_ENOMEM; }
    u32 deadline = lx_sock_deadline(s->sndtimeo);
    u64 f = lx_irq_save();
    for (;;) {
        if (s->peer) rc = -LX_EISCONN;
        else if (s->listening) rc = -LX_EINVAL;
        else if (t->dead || !t->listening || t->rd_shut) rc = -LX_ECONNREFUSED;
        else if (t->nacc > t->backlog) rc = nonblock ? -LX_EAGAIN : lx_sock_block(t, deadline);
        else {
            join(s, n);
            n->peercred = lx_sock_mycred(); s->peercred = t->cred;
            kmemcpy(n->addr, t->addr, t->addrlen); n->addrlen = t->addrlen;
            n->users = 1; n->refs++;                       /* the queue stands in for a descriptor */
            if (t->at) t->at->anext = n; else t->ah = n;
            t->at = n; t->nacc++;
            lx_waitq_wake(&t->wq);
            rc = 0;
            break;
        }
        if (rc) break;
    }
    lx_irq_restore(f);
    lx_sock_drop(n);
    lx_sock_put(t);
    return rc;
}
static int un_accept(lx_sock_t *s, lx_sock_t **out) {
    if (dgram(s)) return -LX_EOPNOTSUPP;
    if (!s->listening) return -LX_EINVAL;
    lx_sock_t *n = s->ah;
    if (!n) return s->rd_shut ? -LX_EINVAL : -LX_EAGAIN;
    s->ah = n->anext; if (!s->ah) s->at = 0;
    n->anext = 0; s->nacc--;
    n->users--;                                            /* its reference is the caller's now */
    lx_waitq_wake(&s->wq);                                 /* room for whoever waits to connect */
    *out = n;
    return 0;
}

/* ── data ─────────────────────────────────────────────────────────────────── */
static bool same_cred(lx_ucred_t a, lx_ucred_t b) { return a.pid == b.pid && a.uid == b.uid && a.gid == b.gid; }
static i64 un_send(lx_sock_t *s, lx_skout_t *o) {
    lx_sock_t *d = o->dst ? o->dst : s->peer;
    if (!dgram(s) && o->to) return s->peer ? -LX_EISCONN : -LX_EOPNOTSUPP;
    if (!d) return -LX_ENOTCONN;
    if (s->wr_shut) return -LX_EPIPE;
    if (d->dead) return dgram(s) ? -LX_ECONNREFUSED : -LX_EPIPE;
    if (d->rd_shut) return -LX_EPIPE;
    if (dgram(s) && d->peer && d->peer != s) return -LX_EPERM;
    u32 k = o->n, cap;
    if (s->type == LX_SOCK_STREAM) {
        if (!k) return 0;
        if (d->rused >= LX_SOCK_BUF) return -LX_EAGAIN;
        if (k > LX_SOCK_BUF - d->rused) k = LX_SOCK_BUF - d->rused;
        lx_skmsg_t *t = d->mt;
        if (t && !o->nfds && !t->nfds && t->len < t->cap && same_cred(t->cred, o->cred)) {   /* on to the last one */
            if (k > t->cap - t->len) k = t->cap - t->len;
            kmemcpy(t->data + t->len, o->buf, k);
            t->len += k; d->rbytes += k;
            lx_waitq_wake(&d->wq);
            return k;
        }
        cap = k < 2000 ? 2000 : k;
    } else {
        if (k > LX_SOCK_BUF - 32) return -LX_EMSGSIZE;
        cap = k;
        if (d->rused && d->rused + sizeof(lx_skmsg_t) + cap > LX_SOCK_BUF) return -LX_EAGAIN;
    }
    if (!lx_can_commit(cap)) return -LX_ENOBUFS;
    lx_skmsg_t *m = (lx_skmsg_t *)kmalloc(sizeof *m + cap);
    if (!m) return -LX_ENOBUFS;
    kmemset(m, 0, sizeof *m);
    m->cap = cap; m->len = k; m->charge = (u32)sizeof *m + cap; m->cred = o->cred;
    if (k) kmemcpy(m->data, o->buf, k);
    if (s->type != LX_SOCK_STREAM && s->addrlen) { kmemcpy(m->from, s->addr, s->addrlen); m->fromlen = s->addrlen; }
    m->fds = o->fds; m->nfds = o->nfds; o->fds = 0; o->nfds = 0;
    if (d->mt) d->mt->next = m; else d->mh = m;
    d->mt = m; d->rused += m->charge; d->rbytes += k;
    lx_waitq_wake(&d->wq);
    return k;
}
/* The descriptors of m go to the reader: the array itself, or a copy when it only peeks. */
static int give_fds(lx_skmsg_t *m, lx_skin_t *in) {
    if (!in->peek) { in->fds = m->fds; in->nfds = m->nfds; m->fds = 0; m->nfds = 0; return 0; }
    lx_fd_t *c = (lx_fd_t *)kmalloc(m->nfds * sizeof *c);
    if (!c) return -LX_ENOMEM;
    kmemcpy(c, m->fds, m->nfds * sizeof *c);
    for (u32 i = 0; i < m->nfds; i++) lx_obj_hold(&c[i]);
    in->fds = c; in->nfds = m->nfds;
    return 0;
}
static void pop(lx_sock_t *s) {
    lx_skmsg_t *m = s->mh;
    s->mh = m->next; if (!s->mh) s->mt = 0;
    s->rused -= m->charge;
    if (m->fds) lx_fds_release(m->fds, m->nfds);           /* taken by the reader before this: normally none */
    kfree(m);
}
static bool at_end(const lx_sock_t *s) { return s->rd_shut || s->dead || (s->peer && (s->peer->dead || s->peer->wr_shut)); }
static i64 un_recv(lx_sock_t *s, lx_skin_t *in) {
    lx_skmsg_t *m = s->mh;
    if (!m) {
        if (s->err) { int e = s->err; s->err = 0; return -e; }
        if (dgram(s)) return s->rd_shut ? 0 : -LX_EAGAIN;
        if (!s->peer) return s->type == LX_SOCK_STREAM ? -LX_EINVAL : -LX_ENOTCONN;
        return at_end(s) ? 0 : -LX_EAGAIN;
    }
    in->cred = m->cred;
    u32 got = 0;
    if (s->type != LX_SOCK_STREAM) {
        u32 len = m->len;
        got = in->n < len ? in->n : len;
        if (got) kmemcpy(in->buf, m->data, got);
        in->trunc = got < len;
        kmemcpy(in->from, m->from, m->fromlen); in->fromlen = m->fromlen;
        if (m->nfds) { int rc = give_fds(m, in); if (rc) return rc; }
        if (!in->peek) { s->rbytes -= len; pop(s); }
        got = len;                                         /* the whole length: the caller cuts it */
    } else {
        bool creds = s->opt[16] != 0;                      /* SO_PASSCRED: one sender per call */
        while (m && got < in->n) {
            if (creds && !same_cred(m->cred, in->cred)) { in->stop = true; break; }
            u32 k = m->len - m->off;
            if (k > in->n - got) k = in->n - got;
            kmemcpy(in->buf + got, m->data + m->off, k);
            bool had = m->nfds != 0;
            if (had) { int rc = give_fds(m, in); if (rc) return got ? (i64)got : rc; }
            got += k;
            lx_skmsg_t *nx = m->next;
            if (!in->peek) { m->off += k; s->rbytes -= k; if (m->off == m->len) pop(s); }
            if (had) { in->stop = true; break; }
            m = nx;
        }
    }
    if (!in->peek) { lx_waitq_wake(&s->wq); if (s->peer) lx_waitq_wake(&s->peer->wq); }
    return got;
}
static int un_shutdown(lx_sock_t *s, bool rd, bool wr) {
    if (rd) s->rd_shut = true;
    if (wr) s->wr_shut = true;
    lx_waitq_wake(&s->wq);
    if (s->peer) lx_waitq_wake(&s->peer->wq);
    return 0;
}
static u32 un_poll(lx_sock_t *s) {
    if (s->listening) return s->ah ? LX_POLLIN : 0;
    u32 ev = 0;
    lx_sock_t *p = s->peer;
    if (s->err) ev |= LX_POLLERR | LX_POLLIN;
    if (s->mh) ev |= LX_POLLIN;
    if (dgram(s)) {
        if (s->rd_shut) ev |= LX_POLLIN | LX_POLLRDHUP;
        if (!p || p->dead || p->rused * 4 <= LX_SOCK_BUF) ev |= LX_POLLOUT;
        return ev;
    }
    if (!p) return ev | LX_POLLOUT | LX_POLLHUP;
    bool end = at_end(s), wend = s->wr_shut || p->dead || p->rd_shut;
    if (end) ev |= LX_POLLIN | LX_POLLRDHUP;
    if ((end && wend) || p->dead) ev |= LX_POLLHUP;
    if (wend || p->rused * 4 <= LX_SOCK_BUF) ev |= LX_POLLOUT;
    return ev;
}
static u32 un_unread(lx_sock_t *s) { return s->type == LX_SOCK_STREAM ? s->rbytes : s->mh ? s->mh->len : 0; }
static int un_error(lx_sock_t *s) { int e = s->err; s->err = 0; return e; }

static void un_end(lx_sock_t *s) {
    u64 f = lx_irq_save();
    lx_skmsg_t *m = s->mh; s->mh = s->mt = 0; s->rused = 0; s->rbytes = 0;
    lx_sock_t *acc = s->ah, *p = s->peer; s->ah = s->at = 0; s->nacc = 0; s->peer = 0;
    lx_node_t *n = s->node; s->node = 0;
    if (p) {
        if (m && !dgram(s)) p->err = LX_ECONNRESET;        /* it was sent things nobody read */
        lx_waitq_wake(&p->wq);
    }
    lx_irq_restore(f);
    while (acc) {                                          /* connected, never accepted */
        lx_sock_t *x = acc; acc = x->anext;
        f = lx_irq_save(); if (x->peer) x->peer->err = LX_ECONNRESET; lx_irq_restore(f);
        lx_sock_release(x);
    }
    if (p) lx_sock_put(p);
    if (n) lx_node_put(n);
    drop_all(m);
}

const lx_sock_ops_t lx_unix_ops = {
    .bind = un_bind, .connect = un_connect, .listen = un_listen, .accept = un_accept, .resolve = un_resolve,
    .send = un_send, .recv = un_recv, .shutdown = un_shutdown, .poll = un_poll, .name = un_name,
    .unread = un_unread, .error = un_error, .end = un_end,
};
