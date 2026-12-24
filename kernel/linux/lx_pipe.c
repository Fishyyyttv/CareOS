/* CareOS kernel/linux/lx_pipe.c -- pipes and eventfds.
 *
 * Both are objects an fd entry points at (lx_fd_t.obj). refs counts memory
 * (fd entries plus calls in progress); a pipe also counts the fd entries on
 * each end, which is what EOF and EPIPE look at. State changes happen with
 * interrupts off: user tasks run on one CPU, so that is the whole lock. */
#include "lx.h"
#include "lx_sock.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)

#define PIPE_CAP  65536u
#define PIPE_BUF  4096u                 /* writes up to this size are atomic */
#define O_NONBLOCK 0x800

typedef struct lx_pipe { u32 refs, readers, writers, head, len; lx_waitq_t wq; u8 *buf; } lx_pipe_t;

/* ── pipes ────────────────────────────────────────────────────────────────── */
lx_pipe_t *lx_pipe_new(void) {
    lx_pipe_t *p = (lx_pipe_t *)kmalloc(sizeof *p);
    u8 *b = (u8 *)kmalloc(PIPE_CAP);
    if (!p || !b) { if (p) kfree(p); if (b) kfree(b); return 0; }
    kmemset(p, 0, sizeof *p);
    p->buf = b;
    lx_waitq_init(&p->wq);
    return p;
}
static void pipe_unref(lx_pipe_t *p) {
    u64 f; IRQ_OFF(f);
    u32 left = --p->refs;
    IRQ_ON(f);
    if (!left) { kfree(p->buf); kfree(p); }
}
void lx_pipe_hold(lx_pipe_t *p, bool write_end) {
    u64 f; IRQ_OFF(f);
    p->refs++;
    if (write_end) p->writers++; else p->readers++;
    IRQ_ON(f);
}
void lx_pipe_release(lx_pipe_t *p, bool write_end) {
    u64 f; IRQ_OFF(f);
    if (write_end) p->writers--; else p->readers--;
    lx_waitq_wake(&p->wq);                          /* EOF / EPIPE for whoever waits */
    IRQ_ON(f);
    pipe_unref(p);
}

/* Interrupts off, k bytes that are there / fit. Programs' memory is never
 * touched here: that can wait for the disk, and then others have the pipe. */
static void ring_get(lx_pipe_t *p, u8 *b, u32 k) {
    u32 first = PIPE_CAP - p->head < k ? PIPE_CAP - p->head : k;
    kmemcpy(b, p->buf + p->head, first); kmemcpy(b + first, p->buf, k - first);
    p->head = (p->head + k) % PIPE_CAP; p->len -= k;
}
static void ring_put(lx_pipe_t *p, const u8 *b, u32 k) {
    u32 tail = (p->head + p->len) % PIPE_CAP, first = PIPE_CAP - tail < k ? PIPE_CAP - tail : k;
    kmemcpy(p->buf + tail, b, first); kmemcpy(p->buf, b + first, k - first);
    p->len += k;
}
#define STEP 4096u                                  /* at a time, by way of the stack */
_Static_assert(STEP >= PIPE_BUF, "an atomic write is one step");

static i64 lxp_read(lx_pipe_t *p, u32 flags, u64 ubuf, u64 n) {
    u8 b[STEP]; u64 done = 0;
    while (done < n) {
        u32 want = n - done < STEP ? (u32)(n - done) : STEP, k = p->len < want ? p->len : want;
        if (k && lx_fault_in(ubuf + done, k, true)) return done ? (i64)done : -LX_EFAULT;      /* before anything is taken */
        u64 f; IRQ_OFF(f);
        if (k > p->len) k = p->len;
        if (k) {
            bool tight = PIPE_CAP - p->len < PIPE_BUF;      /* only then can a writer be waiting */
            ring_get(p, b, k);
            if (tight) lx_waitq_wake_out(&p->wq);
            IRQ_ON(f);
            if (copy_to_user((void *)(uintptr_t)(ubuf + done), b, k)) return done ? (i64)done : -LX_EFAULT;
            done += k;
            continue;
        }
        if (p->len) { IRQ_ON(f); continue; }                /* just came */
        if (done || !p->writers) { IRQ_ON(f); break; }
        if (flags & O_NONBLOCK) { IRQ_ON(f); return -LX_EAGAIN; }
        if (lx_signal_pending_interrupts()) { IRQ_ON(f); return -LX_ERESTARTSYS; }
        lx_waitq_add(&p->wq);
        lx_block_slice(0);
        lx_waitq_del(&p->wq);
        IRQ_ON(f);
    }
    return (i64)done;
}

static i64 lxp_write(lx_pipe_t *p, u32 flags, u64 ubuf, u64 n) {
    u8 b[STEP]; u64 done = 0; u32 have = 0, at = 0;         /* b: the next bytes, at of them written */
    bool atomic = n <= PIPE_BUF;
    while (done < n) {
        if (at == have && p->readers) {
            have = n - done < STEP ? (u32)(n - done) : STEP; at = 0;
            if (copy_from_user(b, (const void *)(uintptr_t)(ubuf + done), have)) return done ? (i64)done : -LX_EFAULT;
        }
        u64 f; IRQ_OFF(f);
        if (!p->readers) {
            IRQ_ON(f);
            lx_kinfo_t k = { 0, task_current()->id, 0, 0 };
            lx_signal_send_thread(lx_thread_current(), 13 /* SIGPIPE */, &k);
            return done ? (i64)done : -LX_EPIPE;
        }
        u32 space = PIPE_CAP - p->len, want = have - at;
        if (space && (!atomic || space >= want)) {
            u32 k = want < space ? want : space;
            ring_put(p, b + at, k);
            at += k; done += k;
            lx_waitq_wake_in(&p->wq);
            IRQ_ON(f);
            continue;
        }
        if (flags & O_NONBLOCK) { IRQ_ON(f); return done ? (i64)done : -LX_EAGAIN; }
        if (lx_signal_pending_interrupts()) { IRQ_ON(f); return done ? (i64)done : -LX_ERESTARTSYS; }
        lx_waitq_add(&p->wq);
        lx_block_slice(0);
        lx_waitq_del(&p->wq);
        IRQ_ON(f);
    }
    return (i64)done;
}

/* The kernel's own end: one try with a kernel buffer. */
i64 lx_pipe_kio(lx_pipe_t *p, u8 *b, u32 n, bool write) {
    u64 f; IRQ_OFF(f);
    u32 room = write ? PIPE_CAP - p->len : p->len, k = n < room ? n : room;
    i64 r = k;
    if (write ? !p->readers : !k && !p->writers) r = write ? -LX_EPIPE : 0;
    else if (!k) r = -LX_EAGAIN;
    else if (write) {
        ring_put(p, b, k);
        lx_waitq_wake_in(&p->wq);
    } else {
        ring_get(p, b, k);
        lx_waitq_wake_out(&p->wq);
    }
    IRQ_ON(f);
    return r;
}
static u32 lxp_poll(lx_pipe_t *p, bool write_end, bool sub) {
    u32 ev = 0;
    if (write_end) {
        if (!p->readers) ev |= LX_POLLERR;
        else if (PIPE_CAP - p->len >= PIPE_BUF) ev |= LX_POLLOUT;
    } else {
        if (p->len) ev |= LX_POLLIN;
        if (!p->writers) ev |= LX_POLLHUP;
    }
    if (sub) lx_waitq_add(&p->wq);
    return ev;
}

/* ── eventfd ──────────────────────────────────────────────────────────────── */
#define EV_MAX 0xFFFFFFFFFFFFFFFEULL
lx_event_t *lx_event_new(u64 init, bool semaphore) {
    lx_event_t *e = (lx_event_t *)kmalloc(sizeof *e);
    if (!e) return 0;
    kmemset(e, 0, sizeof *e);
    e->count = init; e->semaphore = semaphore;
    lx_waitq_init(&e->wq);
    return e;
}
static void event_unref(lx_event_t *e) {
    u64 f; IRQ_OFF(f);
    u32 left = --e->refs;
    IRQ_ON(f);
    if (!left) { lx_timer_forget(e); if (e->inotify) lx_inotify_free(e->inotify); kfree(e); }
}

static i64 event_read(lx_event_t *e, u32 flags, u64 ubuf, u64 n) {
    if (n < 8) return -LX_EINVAL;
    for (;;) {
        if (e->inotify) { i64 r = lx_inotify_take(e->inotify, ubuf, n); if (r) return r; }
        u64 f; IRQ_OFF(f);
        lx_timer_tick(e);
        if (e->count && e->inotify) { IRQ_ON(f); continue; }
        if (e->count) {
            u64 v = e->semaphore ? 1 : e->count;
            e->count -= v;
            lx_waitq_wake_out(&e->wq);
            IRQ_ON(f);
            return copy_to_user((void *)(uintptr_t)ubuf, &v, 8) ? -LX_EFAULT : 8;     /* the count is gone then, as on Linux */
        }
        if (flags & O_NONBLOCK) { IRQ_ON(f); return -LX_EAGAIN; }
        if (lx_signal_pending_interrupts()) { IRQ_ON(f); return -LX_ERESTARTSYS; }
        lx_waitq_add(&e->wq);
        lx_block_slice(0);
        lx_waitq_del(&e->wq);
        IRQ_ON(f);
    }
}
static i64 event_write(lx_event_t *e, u32 flags, u64 ubuf, u64 n) {
    if (n < 8 || e->timer || e->inotify) return -LX_EINVAL;
    u64 v;
    if (copy_from_user(&v, (const void *)(uintptr_t)ubuf, 8)) return -LX_EFAULT;
    if (v == ~0ULL) return -LX_EINVAL;
    for (;;) {
        u64 f; IRQ_OFF(f);
        if (EV_MAX - e->count >= v) {
            e->count += v;
            lx_waitq_wake_in(&e->wq);
            IRQ_ON(f);
            return 8;
        }
        if (flags & O_NONBLOCK) { IRQ_ON(f); return -LX_EAGAIN; }
        if (lx_signal_pending_interrupts()) { IRQ_ON(f); return -LX_ERESTARTSYS; }
        lx_waitq_add(&e->wq);
        lx_block_slice(0);
        lx_waitq_del(&e->wq);
        IRQ_ON(f);
    }
}
static u32 event_poll(lx_event_t *e, bool sub) {
    u32 ev = 0;
    lx_timer_tick(e);
    if (e->count) ev |= LX_POLLIN;
    if (e->count < EV_MAX && !e->timer && !e->inotify) ev |= LX_POLLOUT;
    if (sub) lx_waitq_add(&e->wq);
    return ev;
}

/* ── what an fd entry's object does ───────────────────────────────────────── */
void lx_obj_hold(lx_fd_t *x) {
    if (!x->obj) return;
    switch (x->kind) {
    case LX_FD_PIPE_R: lx_pipe_hold((lx_pipe_t *)x->obj, false); break;
    case LX_FD_PIPE_W: lx_pipe_hold((lx_pipe_t *)x->obj, true); break;
    case LX_FD_EVENT:  { u64 f; IRQ_OFF(f); ((lx_event_t *)x->obj)->refs++; IRQ_ON(f); break; }
    case LX_FD_EPOLL:  lx_epoll_ref(x->obj, 1); break;
    case LX_FD_SOCK:   lx_sock_hold((lx_sock_t *)x->obj); break;
    case LX_FD_PTM: case LX_FD_PTS: lx_pty_hold((lx_pty_t *)x->obj, x->kind == LX_FD_PTM); break;
    case LX_FD_FILE: case LX_FD_DIR: lx_file_hold((lx_file_t *)x->obj); break;
    }
}
void lx_obj_release(lx_fd_t *x) {
    void *o = x->obj;
    if (!o) return;
    x->obj = 0;
    switch (x->kind) {
    case LX_FD_PIPE_R: lx_pipe_release((lx_pipe_t *)o, false); break;
    case LX_FD_PIPE_W: lx_pipe_release((lx_pipe_t *)o, true); break;
    case LX_FD_EVENT:  event_unref((lx_event_t *)o); break;
    case LX_FD_EPOLL:  lx_epoll_ref(o, -1); break;
    case LX_FD_SOCK:   lx_sock_release((lx_sock_t *)o); break;
    case LX_FD_PTM: case LX_FD_PTS: lx_pty_release((lx_pty_t *)o, x->kind == LX_FD_PTM); break;
    case LX_FD_FILE: case LX_FD_DIR: lx_file_put((lx_file_t *)o); break;
    }
}

/* Calls that may block keep the object alive themselves: another thread may
 * close the fd meanwhile. */
#define IS_PTY(k) ((k) == LX_FD_PTM || (k) == LX_FD_PTS)
static void obj_ref(u8 kind, void *o) {
    u64 f; IRQ_OFF(f);
    if (kind == LX_FD_PIPE_R || kind == LX_FD_PIPE_W) ((lx_pipe_t *)o)->refs++;
    else if (kind == LX_FD_EVENT) ((lx_event_t *)o)->refs++;
    else if (kind == LX_FD_SOCK) ((lx_sock_t *)o)->refs++;
    else if (IS_PTY(kind)) lx_pty_pin((lx_pty_t *)o, true);
    IRQ_ON(f);
}
static void obj_unref(u8 kind, void *o) {
    if (kind == LX_FD_PIPE_R || kind == LX_FD_PIPE_W) pipe_unref((lx_pipe_t *)o);
    else if (kind == LX_FD_EVENT) event_unref((lx_event_t *)o);
    else if (kind == LX_FD_SOCK) lx_sock_put((lx_sock_t *)o);
    else if (IS_PTY(kind)) lx_pty_pin((lx_pty_t *)o, false);
}

i64 lx_obj_read(lx_fd_t *x, u64 ubuf, u64 n) {
    u64 f; IRQ_OFF(f);                               /* read the entry and hold its object as one step */
    u8 kind = x->kind; void *o = x->obj; u32 fl = x->flags;
    bool ok = o && kind != LX_FD_PIPE_W && kind != LX_FD_EPOLL;
    if (ok) obj_ref(kind, o);
    IRQ_ON(f);
    if (!ok) return !o || kind != LX_FD_EPOLL ? -LX_EBADF : -LX_EINVAL;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    i64 r = IS_PTY(kind) ? lx_pty_read((lx_pty_t *)o, kind == LX_FD_PTM, fl, ubuf, n) : kind == LX_FD_SOCK ? lx_sock_rw((lx_sock_t *)o, ubuf, n, false) : kind == LX_FD_PIPE_R ? lxp_read((lx_pipe_t *)o, fl, ubuf, n) : event_read((lx_event_t *)o, fl, ubuf, n);
    obj_unref(kind, o);
    return r;
}
i64 lx_obj_write(lx_fd_t *x, u64 ubuf, u64 n) {
    u64 f; IRQ_OFF(f);                               /* read the entry and hold its object as one step */
    u8 kind = x->kind; void *o = x->obj; u32 fl = x->flags;
    bool ok = o && kind != LX_FD_PIPE_R && kind != LX_FD_EPOLL;
    if (ok) obj_ref(kind, o);
    IRQ_ON(f);
    if (!ok) return !o || kind != LX_FD_EPOLL ? -LX_EBADF : -LX_EINVAL;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    i64 r = IS_PTY(kind) ? lx_pty_write((lx_pty_t *)o, kind == LX_FD_PTM, fl, ubuf, n) : kind == LX_FD_SOCK ? lx_sock_rw((lx_sock_t *)o, ubuf, n, true) : kind == LX_FD_PIPE_W ? lxp_write((lx_pipe_t *)o, fl, ubuf, n) : event_write((lx_event_t *)o, fl, ubuf, n);
    obj_unref(kind, o);
    return r;
}
u32 lx_obj_poll(lx_fd_t *x, bool sub) {
    switch (x->kind) {
    case LX_FD_PIPE_R: return lxp_poll((lx_pipe_t *)x->obj, false, sub);
    case LX_FD_PIPE_W: return lxp_poll((lx_pipe_t *)x->obj, true, sub);
    case LX_FD_EVENT:  return event_poll((lx_event_t *)x->obj, sub);
    case LX_FD_SOCK:   return lx_sock_poll((lx_sock_t *)x->obj, sub);
    case LX_FD_PTM: case LX_FD_PTS: return lx_pty_poll((lx_pty_t *)x->obj, x->kind == LX_FD_PTM, sub);
    }
    return 0;
}
lx_waitq_t *lx_obj_waitq(lx_fd_t *x) {
    if (!x->obj) return 0;
    switch (x->kind) {
    case LX_FD_PIPE_R: case LX_FD_PIPE_W: return &((lx_pipe_t *)x->obj)->wq;
    case LX_FD_EVENT: return &((lx_event_t *)x->obj)->wq;
    case LX_FD_SOCK:  return &((lx_sock_t *)x->obj)->wq;
    case LX_FD_PTM: case LX_FD_PTS: return lx_pty_waitq((lx_pty_t *)x->obj, x->kind == LX_FD_PTM);
    }
    return 0;
}
void lx_obj_unsubscribe(lx_fd_t *x) { lx_waitq_t *q = lx_obj_waitq(x); if (q) lx_waitq_del(q); }
u32 lx_pipe_unread(lx_fd_t *x) { return x->kind == LX_FD_PIPE_R && x->obj ? ((lx_pipe_t *)x->obj)->len : 0; }
