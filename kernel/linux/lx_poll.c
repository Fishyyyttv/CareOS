/* CareOS kernel/linux/lx_poll.c -- readiness: poll, ppoll, select, pselect6
 * and epoll over one interface (lx_fd_poll).
 *
 * A waiting task adds itself to the wait queue of every object it watches,
 * checks, and sleeps; any change to an object wakes its queue, and the waiter
 * checks everything again. Check-and-sleep runs with interrupts off (one CPU
 * runs user tasks), so no wake-up is lost. Sleeps are cut into 20 ms slices
 * because a signal does not wake a sleeping task. */
#include "lx.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)

/* ── wait queues ──────────────────────────────────────────────────────────── */
void lx_waitq_add(lx_waitq_t *q) { int me = task_current_idx(); if (me > 0 && me < MAX_TASKS) ts_add(&q->tasks, (u32)me); }
void lx_waitq_del(lx_waitq_t *q) { int me = task_current_idx(); if (me > 0 && me < MAX_TASKS) ts_del(&q->tasks, (u32)me); }
void lx_waitq_init(lx_waitq_t *q) { static u64 s_id; u64 f; IRQ_OFF(f); q->id = ++s_id; IRQ_ON(f); }
void lx_waitq_wake(lx_waitq_t *q) { q->out++; lx_waitq_wake_in(q); }
void lx_waitq_wake_out(lx_waitq_t *q) { q->out++; q->in--; lx_waitq_wake_in(q); }
void lx_waitq_wake_in(lx_waitq_t *q) {
    q->in++;
    for (u32 w = 0; w < MAX_TASKS / 64; w++) {
        u64 m = q->tasks.m[w];
        q->tasks.m[w] = 0;
        while (m) {
            u32 i = w * 64 + (u32)__builtin_ctzll(m);
            m &= m - 1;
            if (!task_slot_dead((int)i)) task_wake((int)i);
        }
    }
}

/* Sleep until woken, the deadline (timer_ms value, 0 = none) or 20 ms pass.
 * Interrupts must be off; they are off again when this returns. */
void lx_block_slice(u32 deadline) {
    u32 look = timer_ms_fine() + 20, until = look;
    if (deadline && (i32)(deadline - until) < 0) until = deadline;
    until = lx_timer_soonest(until);
    task_glance(until == look);
    if (!until) until = 1;
    if (until == look) task_block_timed(until); else task_block_fine(until);
    task_yield();
}
static bool past(u32 deadline) { return deadline && (i32)(timer_ms_fine() - deadline) >= 0; }

/* ── readiness of one fd ──────────────────────────────────────────────────── */
enum { POLL_LOOK, POLL_JOIN, POLL_LEAVE };
static bool epoll_ready(lx_fd_t *x, u32 how, u32 deep);
#define LOOKS 20000                                       /* so many things within sets one round looks at: interrupts are off */
static u32 s_looks;
u32 lx_fd_poll(lx_fd_t *x, bool subscribe) {
    switch (x->kind) {
    case LX_FD_STDIO: { const lx_console_t *c = lx_proc_current()->con; return x->std ? LX_POLLOUT : !c || !c->live || c->eof || c->nline ? LX_POLLIN : 0; }
    case LX_FD_FILE: case LX_FD_DIR: return LX_POLLIN | LX_POLLOUT;
    case LX_FD_EPOLL: return epoll_ready(x, subscribe ? POLL_JOIN : POLL_LOOK, 0) ? LX_POLLIN : 0;
    default: return lx_obj_poll(x, subscribe);
    }
}
static void fd_leave(lx_fd_t *x) { if (x->kind == LX_FD_EPOLL) epoll_ready(x, POLL_LEAVE, 0); else lx_obj_unsubscribe(x); }

/* ── poll core: n entries, timeout_ms < 0 = forever ───────────────────────── */
typedef struct { i32 fd; i16 events, revents; } kpollfd_t;

static i64 poll_core(kpollfd_t *pf, u32 n, i64 timeout_ms) {
    u32 deadline = timeout_ms > 0 ? timer_ms_up() + (u32)timeout_ms : 0;
    if (timeout_ms > 0 && !deadline) deadline = 1;
    for (;;) {
        u64 f; IRQ_OFF(f);
        i64 ready = 0; s_looks = LOOKS;
        bool sub = timeout_ms != 0;
        for (u32 i = 0; i < n; i++) {
            pf[i].revents = 0;
            if (pf[i].fd < 0) continue;
            lx_fd_t *x = lx_fd_get((u64)(i64)pf[i].fd);
            u32 ev = x ? lx_fd_poll(x, sub) : LX_POLLNVAL;
            ev &= (u32)(u16)pf[i].events | LX_POLLERR | LX_POLLHUP | LX_POLLNVAL;
            pf[i].revents = (i16)ev;
            if (ev) ready++;
        }
        bool stop = ready || timeout_ms == 0 || past(deadline);
        i64 rc = ready;
        if (!stop && lx_signal_pending_interrupts()) { stop = true; rc = -LX_EINTR; }
        if (!stop) lx_block_slice(deadline);
        s_looks = LOOKS;
        if (sub)                                         /* leave every queue joined above */
            for (u32 i = 0; i < n; i++) {
                lx_fd_t *x = pf[i].fd >= 0 ? lx_fd_get((u64)(i64)pf[i].fd) : 0;
                if (x) fd_leave(x);
            }
        IRQ_ON(f);
        if (stop) return rc;
    }
}

static i64 ts_to_ms(u64 uts, i64 *ms) {                 /* NULL = forever (-1) */
    if (!uts) { *ms = -1; return 0; }
    i64 ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)uts, sizeof ts)) return -LX_EFAULT;
    if (ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000) return -LX_EINVAL;
    *ms = ts[0] * 1000 + (ts[1] + 999999) / 1000000;
    return 0;
}

static i64 do_poll(u64 ufds, u64 nfds, i64 timeout_ms) {
    if (nfds > LX_FD_LIMIT) return -LX_EINVAL;
    kpollfd_t *pf = nfds ? (kpollfd_t *)kmalloc(nfds * sizeof *pf) : 0;
    if (nfds && !pf) return -LX_ENOMEM;
    i64 rc = 0;
    if (nfds && copy_from_user(pf, (const void *)(uintptr_t)ufds, (u32)(nfds * sizeof *pf))) rc = -LX_EFAULT;
    if (!rc) rc = poll_core(pf, (u32)nfds, timeout_ms);
    if (rc >= 0 && nfds && copy_to_user((void *)(uintptr_t)ufds, pf, (u32)(nfds * sizeof *pf))) rc = -LX_EFAULT;
    if (pf) kfree(pf);
    return rc;
}
i64 lx_sys_poll(u64 fds, u64 nfds, u64 timeout, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    return do_poll(fds, nfds, (i64)(i32)timeout < 0 ? -1 : (i64)(i32)timeout);
}
/* The signal mask argument of ppoll / pselect6 is not applied. */
i64 lx_sys_ppoll(u64 fds, u64 nfds, u64 uts, u64 sigmask, u64 sigsz, u64 f) {
    (void)sigmask; (void)sigsz; (void)f;
    i64 ms; i64 rc = ts_to_ms(uts, &ms);
    return rc ? rc : do_poll(fds, nfds, ms);
}

/* select: the three fd_sets become poll entries and back. */
#define POLL_R (LX_POLLIN | LX_POLLHUP | LX_POLLERR)
#define POLL_W (LX_POLLOUT | LX_POLLERR)
static i64 do_select(u64 nfds, u64 ur, u64 uw, u64 ux, i64 timeout_ms) {
    if ((i64)(i32)nfds < 0) return -LX_EINVAL;
    if (nfds > LX_FD_LIMIT) nfds = LX_FD_LIMIT;
    u32 words = (u32)((nfds + 63) / 64);
    u64 r[LX_FD_LIMIT / 64] = {0}, w[LX_FD_LIMIT / 64] = {0}, x[LX_FD_LIMIT / 64] = {0};
    if ((ur && copy_from_user(r, (const void *)(uintptr_t)ur, words * 8)) ||
        (uw && copy_from_user(w, (const void *)(uintptr_t)uw, words * 8)) ||
        (ux && copy_from_user(x, (const void *)(uintptr_t)ux, words * 8))) return -LX_EFAULT;
    u32 n = 0;
    for (u32 i = 0; i < nfds; i++) if ((r[i / 64] | w[i / 64] | x[i / 64]) >> (i % 64) & 1) n++;
    kpollfd_t *pf = n ? (kpollfd_t *)kmalloc(n * sizeof *pf) : 0;
    if (n && !pf) return -LX_ENOMEM;
    u32 k = 0;
    for (u32 i = 0; i < nfds; i++) {
        u64 bit = 1ULL << (i % 64);
        u32 ev = ((r[i / 64] & bit) ? LX_POLLIN : 0) | ((w[i / 64] & bit) ? LX_POLLOUT : 0) | ((x[i / 64] & bit) ? LX_POLLPRI : 0);
        if (!ev) continue;
        if (!lx_fd_get(i)) { kfree(pf); return -LX_EBADF; }
        pf[k].fd = (i32)i; pf[k].events = (i16)ev; pf[k].revents = 0; k++;
    }
    i64 rc = poll_core(pf, n, timeout_ms);
    if (rc >= 0) {
        u64 ro[LX_FD_LIMIT / 64] = {0}, wo[LX_FD_LIMIT / 64] = {0}, xo[LX_FD_LIMIT / 64] = {0};
        rc = 0;
        for (u32 j = 0; j < n; j++) {
            u32 i = (u32)pf[j].fd, re = (u32)(u16)pf[j].revents;
            u64 bit = 1ULL << (i % 64);
            if ((pf[j].events & LX_POLLIN) && (re & POLL_R)) { ro[i / 64] |= bit; rc++; }
            if ((pf[j].events & LX_POLLOUT) && (re & POLL_W)) { wo[i / 64] |= bit; rc++; }
            if ((pf[j].events & LX_POLLPRI) && (re & LX_POLLPRI)) { xo[i / 64] |= bit; rc++; }
        }
        if ((ur && copy_to_user((void *)(uintptr_t)ur, ro, words * 8)) ||
            (uw && copy_to_user((void *)(uintptr_t)uw, wo, words * 8)) ||
            (ux && copy_to_user((void *)(uintptr_t)ux, xo, words * 8))) rc = -LX_EFAULT;
    }
    if (pf) kfree(pf);
    return rc;
}
i64 lx_sys_select(u64 nfds, u64 r, u64 w, u64 x, u64 utv, u64 f) {
    (void)f;
    i64 ms = -1;
    if (utv) {
        i64 tv[2];
        if (copy_from_user(tv, (const void *)(uintptr_t)utv, sizeof tv)) return -LX_EFAULT;
        if (tv[0] < 0 || tv[1] < 0 || tv[1] >= 1000000) return -LX_EINVAL;
        ms = tv[0] * 1000 + (tv[1] + 999) / 1000;
    }
    return do_select(nfds, r, w, x, ms);
}
i64 lx_sys_pselect6(u64 nfds, u64 r, u64 w, u64 x, u64 uts, u64 sig) {
    (void)sig;
    i64 ms; i64 rc = ts_to_ms(uts, &ms);
    return rc ? rc : do_select(nfds, r, w, x, ms);
}

/* ── epoll ────────────────────────────────────────────────────────────────── */
/* An interest list of fd numbers, looked up at each wait: an fd that was closed
 * since, or is another object now, leaves the list then. An edge-triggered
 * entry is reported when its object changed after its last report;
 * EPOLLONESHOT entries go quiet after one. An epoll fd inside another is
 * readable while something in it is ready; edges of it are not told apart. */
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3
#define EPOLLONESHOT (1u << 30)
#define EPOLLET      (1u << 31)
typedef struct __attribute__((packed)) { u32 events; u64 data; } lx_epoll_event_t;
typedef struct { i32 fd; u32 events; u64 data; u64 id; u32 in, out; bool fresh; } epitem_t;   /* fresh: not reported since it was set */
typedef struct lx_epoll { u32 refs, n, cap, turn; epitem_t *it; u64 id; } lx_epoll_t;                 /* turn: where a wait starts looking */

static u64 fd_id(lx_fd_t *x) { if (x->kind == LX_FD_EPOLL) return ((lx_epoll_t *)x->obj)->id; lx_waitq_t *q = lx_obj_waitq(x); return q ? q->id : 0; }
static bool edge_passed(const epitem_t *it, const lx_waitq_t *q) {
    if (it->fresh || !q) return it->fresh;
    return ((it->events & (LX_POLLIN | 0x2000)) && q->in != it->in) || ((it->events & LX_POLLOUT) && q->out != it->out) || (q->in != it->in && q->out != it->out);
}

/* Is anything in the set x ready? Nothing is taken. Sets in sets: five deep, as on Linux. */
static bool epoll_ready(lx_fd_t *x, u32 how, u32 deep) {
    lx_epoll_t *ep = (lx_epoll_t *)x->obj;
    bool any = false;
    for (u32 i = 0; i < ep->n && deep < 5 && s_looks; i++) {
        s_looks--;
        epitem_t *it = &ep->it[i];
        lx_fd_t *y = lx_fd_get((u64)(i64)it->fd);
        if (!y || fd_id(y) != it->id) continue;
        if (y->kind == LX_FD_EPOLL) { any = (epoll_ready(y, how, deep + 1) && (it->events & LX_POLLIN)) || any; continue; }
        if (how == POLL_LEAVE) { lx_obj_unsubscribe(y); continue; }
        if (any && how == POLL_LOOK) return true;
        u32 ev = lx_fd_poll(y, how == POLL_JOIN) & ((it->events & 0xFFFF) | LX_POLLERR | LX_POLLHUP);
        if (ev && (it->events & 0xFFFF) && (!(it->events & EPOLLET) || edge_passed(it, lx_obj_waitq(y)))) any = true;
    }
    return any;
}
void lx_epoll_ref(void *o, int d) {
    lx_epoll_t *ep = (lx_epoll_t *)o;
    u64 f; IRQ_OFF(f);
    u32 left = ep->refs += (u32)d;
    IRQ_ON(f);
    if (!left) { if (ep->it) kfree(ep->it); kfree(ep); }
}

i64 lx_sys_epoll_create1(u64 flags, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    if (flags & ~(u64)0x80000) return -LX_EINVAL;
    lx_epoll_t *ep = (lx_epoll_t *)kmalloc(sizeof *ep);
    if (!ep) return -LX_ENOMEM;
    kmemset(ep, 0, sizeof *ep);
    static u64 s_id; u64 fl; IRQ_OFF(fl); ep->id = ++s_id | 1ULL << 63; IRQ_ON(fl);
    i64 r = lx_fd_install(LX_FD_EPOLL, ep, (u32)flags);
    if (r < 0) kfree(ep);
    return r;
}
i64 lx_sys_epoll_create(u64 size, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    if ((i64)(i32)size <= 0) return -LX_EINVAL;
    return lx_sys_epoll_create1(0, 0, 0, 0, 0, 0);
}
/* The epoll set behind epfd, held (lx_epoll_ref) so a sibling's close cannot free it; 0 and *err if none. */
static lx_epoll_t *epoll_hold(u64 epfd, i64 *err) {
    u64 f; IRQ_OFF(f);
    lx_fd_t *x = lx_fd_get(epfd);
    lx_epoll_t *ep = x && x->kind == LX_FD_EPOLL ? (lx_epoll_t *)x->obj : 0;
    if (ep) lx_epoll_ref(ep, 1);
    IRQ_ON(f);
    *err = x ? -LX_EINVAL : -LX_EBADF;
    return ep;
}
/* How deep the sets within x go, 9 for too deep, too many, or back to ep. */
static u32 epoll_depth(lx_fd_t *x, const lx_epoll_t *ep, u32 deep) {
    const lx_epoll_t *in = (const lx_epoll_t *)x->obj; u32 most = deep;
    if (in == ep || deep > 4) return 9;
    for (u32 i = 0; i < in->n && most < 9; i++) {
        lx_fd_t *y = lx_fd_get((u64)(i64)in->it[i].fd);
        if (!s_looks) return 9;
        s_looks--;
        if (!y || y->kind != LX_FD_EPOLL || fd_id(y) != in->it[i].id) continue;
        u32 d = epoll_depth(y, ep, deep + 1);
        if (d > most) most = d;
    }
    return most;
}
/* Changes to the interest list run with interrupts off (epoll_wait walks and compacts it the same way). */
static i64 epoll_ctl_locked(lx_epoll_t *ep, u64 op, u64 fd, const lx_epoll_event_t *ev, epitem_t **spare, u32 *spare_cap) {
    i32 at = -1;
    lx_fd_t *x = lx_fd_get(fd);
    if (!x) return -LX_EBADF;
    for (u32 i = 0; i < ep->n; i++) if (ep->it[i].fd == (i32)fd) { at = (i32)i; break; }
    if (at >= 0 && ep->it[at].id != fd_id(x)) { ep->it[at] = ep->it[--ep->n]; at = -1; }   /* left over from an earlier use of the number */
    switch (op) {
    case EPOLL_CTL_ADD:
        if (at >= 0) return -LX_EEXIST;
        s_looks = LOOKS;
        if (x->kind == LX_FD_EPOLL && epoll_depth(x, ep, 1) == 9) return x->obj == (void *)ep ? -LX_EINVAL : -LX_ELOOP;
        if (ep->n == ep->cap) {
            if (!*spare || *spare_cap <= ep->cap) return 1;          /* caller allocates, retries */
            if (ep->n) kmemcpy(*spare, ep->it, ep->n * sizeof **spare);
            epitem_t *old = ep->it; ep->it = *spare; ep->cap = *spare_cap;
            *spare = old; *spare_cap = 0;                             /* the caller frees the old array */
        }
        ep->it[ep->n++] = (epitem_t){ .fd = (i32)fd, .events = ev->events, .data = ev->data, .id = fd_id(x), .fresh = true };
        return 0;
    case EPOLL_CTL_MOD:
        if (at < 0) return -LX_ENOENT;
        ep->it[at].events = ev->events; ep->it[at].data = ev->data; ep->it[at].fresh = true;
        return 0;
    case EPOLL_CTL_DEL:
        if (at < 0) return -LX_ENOENT;
        ep->it[at] = ep->it[--ep->n];
        return 0;
    }
    return -LX_EINVAL;
}
i64 lx_sys_epoll_ctl(u64 epfd, u64 op, u64 fd, u64 uev, u64 e, u64 f) {
    (void)e; (void)f;
    i64 rc;
    lx_epoll_t *ep = epoll_hold(epfd, &rc);
    if (!ep) return rc;
    lx_fd_t *t = lx_fd_get(fd);
    lx_epoll_event_t ev = {0, 0};
    if (!t) rc = -LX_EBADF;
    else if ((i32)fd == (i32)epfd) rc = -LX_EINVAL;
    else if (t->kind == LX_FD_FILE || t->kind == LX_FD_DIR) rc = -LX_EPERM;   /* regular files: as Linux */
    else if (op != EPOLL_CTL_DEL && copy_from_user(&ev, (const void *)(uintptr_t)uev, sizeof ev)) rc = -LX_EFAULT;
    else {
        epitem_t *spare = 0; u32 spare_cap = 0;
        for (;;) {
            u64 fl; IRQ_OFF(fl);
            rc = epoll_ctl_locked(ep, op, fd, &ev, &spare, &spare_cap);
            u32 want = ep->cap ? ep->cap * 2 : 16;
            IRQ_ON(fl);
            if (rc != 1) break;
            if (spare) kfree(spare);
            spare = (epitem_t *)kmalloc(want * sizeof *spare); spare_cap = want;
            if (!spare) { rc = -LX_ENOMEM; break; }
        }
        if (spare) kfree(spare);
    }
    lx_epoll_ref(ep, -1);
    return rc;
}

static i64 epoll_wait_core(u64 epfd, u64 uev, u64 maxev, i64 timeout_ms) {
    i64 err;
    lx_epoll_t *ep = epoll_hold(epfd, &err);
    if (!ep) return err;
    if ((i64)(i32)maxev <= 0 || maxev > 4096) { lx_epoll_ref(ep, -1); return -LX_EINVAL; }
    lx_epoll_event_t *out = (lx_epoll_event_t *)kmalloc(maxev * sizeof *out);
    if (!out) { lx_epoll_ref(ep, -1); return -LX_ENOMEM; }
    u32 deadline = timeout_ms > 0 ? timer_ms_up() + (u32)timeout_ms : 0;
    if (timeout_ms > 0 && !deadline) deadline = 1;
    i64 rc;
    for (;;) {
        u64 f; IRQ_OFF(f);
        u32 got = 0; s_looks = LOOKS;
        bool sub = timeout_ms != 0;
        for (u32 i = 0; i < ep->n; ) {
            lx_fd_t *x = lx_fd_get((u64)(i64)ep->it[i].fd);
            if (!x || fd_id(x) != ep->it[i].id) ep->it[i] = ep->it[--ep->n]; else i++;     /* closed: drop it */
        }
        u32 n = ep->n, first = n ? ep->turn % n : 0;
        for (u32 k = 0; k < n && got < maxev; k++) {
            epitem_t *it = &ep->it[(first + k) % n];
            lx_fd_t *x = lx_fd_get((u64)(i64)it->fd);
            lx_waitq_t *q = lx_obj_waitq(x);
            u32 ev = lx_fd_poll(x, sub) & ((it->events & 0xFFFF) | LX_POLLERR | LX_POLLHUP);
            if (!ev || !(it->events & 0xFFFF) || ((it->events & EPOLLET) && x->kind != LX_FD_EPOLL && !edge_passed(it, q))) continue;
            out[got].events = ev; out[got].data = it->data; got++;
            it->fresh = false;
            if (q) { it->in = q->in; it->out = q->out; }
            if (it->events & EPOLLONESHOT) it->events = 0;
            ep->turn = (first + k + 1) % n;                         /* more than fits: the others come first next time */
        }
        bool stop = got || timeout_ms == 0 || past(deadline);
        rc = got;
        if (!stop && lx_signal_pending_interrupts()) { stop = true; rc = -LX_EINTR; }
        if (!stop) lx_block_slice(deadline);
        s_looks = LOOKS;
        if (sub)
            for (u32 i = 0; i < ep->n; i++) {
                lx_fd_t *x = lx_fd_get((u64)(i64)ep->it[i].fd);
                if (x) fd_leave(x);
            }
        IRQ_ON(f);
        if (stop) break;
    }
    if (rc > 0 && copy_to_user((void *)(uintptr_t)uev, out, (u32)rc * sizeof *out)) rc = -LX_EFAULT;
    kfree(out);
    lx_epoll_ref(ep, -1);
    return rc;
}
i64 lx_sys_epoll_wait(u64 epfd, u64 uev, u64 maxev, u64 timeout, u64 e, u64 f) {
    (void)e; (void)f;
    return epoll_wait_core(epfd, uev, maxev, (i64)(i32)timeout < 0 ? -1 : (i64)(i32)timeout);
}
i64 lx_sys_epoll_pwait(u64 epfd, u64 uev, u64 maxev, u64 timeout, u64 sigmask, u64 f) {
    (void)sigmask; (void)f;
    return epoll_wait_core(epfd, uev, maxev, (i64)(i32)timeout < 0 ? -1 : (i64)(i32)timeout);
}

/* ── pipes and eventfds as fds ────────────────────────────────────────────── */
#define O_CLOEXEC  0x80000
#define O_NONBLOCK 0x800
i64 lx_sys_pipe2(u64 ufds, u64 flags, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if (flags & ~(u64)(O_CLOEXEC | O_NONBLOCK)) return -LX_EINVAL;
    lx_pipe_t *p = lx_pipe_new();
    if (!p) return -LX_ENOMEM;
    i64 r = lx_fd_install(LX_FD_PIPE_R, p, (u32)flags);             /* O_RDONLY */
    if (r < 0) { lx_pipe_hold(p, false); lx_pipe_release(p, false); return r; }
    i64 w = lx_fd_install(LX_FD_PIPE_W, p, (u32)flags | 1);         /* O_WRONLY */
    if (w < 0) { lx_sys_close((u64)r, 0, 0, 0, 0, 0); return w; }
    i32 fds[2] = { (i32)r, (i32)w };
    if (copy_to_user((void *)(uintptr_t)ufds, fds, sizeof fds)) {
        lx_sys_close((u64)r, 0, 0, 0, 0, 0); lx_sys_close((u64)w, 0, 0, 0, 0, 0);
        return -LX_EFAULT;
    }
    return 0;
}
i64 lx_sys_pipe(u64 ufds, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    return lx_sys_pipe2(ufds, 0, 0, 0, 0, 0);
}
i64 lx_sys_eventfd2(u64 init, u64 flags, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if (flags & ~(u64)(O_CLOEXEC | O_NONBLOCK | 1)) return -LX_EINVAL;
    lx_event_t *ev = lx_event_new((u32)init, (flags & 1) != 0);
    if (!ev) return -LX_ENOMEM;
    i64 r = lx_fd_install(LX_FD_EVENT, ev, (u32)flags & (O_CLOEXEC | O_NONBLOCK));
    if (r < 0) kfree(ev);
    return r;
}
i64 lx_sys_eventfd(u64 init, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    return lx_sys_eventfd2(init, 0, 0, 0, 0, 0);
}
