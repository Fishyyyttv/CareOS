/* CareOS kernel/linux/lx_timer.c -- timers a program can wait on: timerfd (an
 * lx_event_t whose count time fills), alarm and setitimer(ITIMER_REAL).
 *
 * Nothing runs when a timerfd expires: whoever looks at it (poll, epoll, read)
 * brings its count up to date, and sleepers never sleep past the next expiry
 * (lx_timer_soonest, asked by lx_block_slice). The process timers send their
 * signal from linuxd (lx_run.c). Times are timer_ms values; interrupts off is
 * the lock. */
#include "lx.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

static lx_event_t *s_timers;                   /* the armed ones */

static void unlist(lx_event_t *e) {
    for (lx_event_t **p = &s_timers; *p; p = &(*p)->tnext) if (*p == e) { *p = e->tnext; break; }
    e->tnext = 0; e->armed = false;
}
void lx_timer_forget(lx_event_t *e) { u64 f = lx_irq_save(); if (e->armed) unlist(e); lx_irq_restore(f); }

/* Interrupts off, e not armed. */
void lx_timer_arm(lx_event_t *e, u32 due) { e->due = due; e->armed = true; e->tnext = s_timers; s_timers = e; }
/* Interrupts off. */
void lx_timer_tick(lx_event_t *e) {
    u32 now = timer_ms_fine();
    if (!e->armed || (i32)(now - e->due) < 0) return;
    u64 n = 1;
    if (e->every) { n += (now - e->due) / e->every; e->due += (u32)n * e->every; }
    else unlist(e);
    e->count += n;
    e->wq.in++;                                /* an edge for epoll */
}
/* The first expiry to come, or `until` when that is earlier; now, once, when
 * one has just passed: whoever waits for it looks again. Interrupts off. */
u32 lx_timer_soonest(u32 until) {
    u32 now = timer_ms_fine(); bool passed = false;
    for (lx_event_t *e = s_timers, *next; e; e = next) {
        next = e->tnext;
        if ((i32)(now - e->due) >= 0) { lx_timer_tick(e); passed = true; }
        if (e->armed && (i32)(e->due - until) < 0) until = e->due;
    }
    return passed ? now : until;
}

typedef struct { i64 every_s, every_ns, first_s, first_ns; } spec_t;
static bool bad(i64 s, i64 frac, i64 unit) { return s < 0 || frac < 0 || frac >= unit; }
/* Milliseconds, rounded up so that nothing set becomes "never"; a fortnight at most. */
static u32 to_ms(i64 s, i64 frac, i64 per_ms) { u64 v = s > 1209600 ? 1209600000ULL : (u64)s * 1000 + (u64)((frac + per_ms - 1) / per_ms); return (u32)v; }

i64 lx_sys_timerfd_create(u64 clock, u64 flags, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if ((clock != 0 && clock != 1 && clock != 7) || (flags & ~(u64)0x80800)) return -LX_EINVAL;
    lx_event_t *t = lx_event_new(0, false);
    if (!t) return -LX_ENOMEM;
    t->timer = true; t->wall = clock == 0;
    i64 r = lx_fd_install(LX_FD_EVENT, t, (u32)flags | 2u);
    if (r < 0) kfree(t);
    return r;
}
static lx_event_t *timer_of(u64 fd, i64 *err) {        /* interrupts off */
    lx_fd_t *x = lx_fd_get(fd);
    *err = !x ? -LX_EBADF : -LX_EINVAL;
    lx_event_t *e = x && x->kind == LX_FD_EVENT ? (lx_event_t *)x->obj : 0;
    return e && e->timer ? e : 0;
}
static void spec_of(lx_event_t *e, spec_t *o) {
    lx_timer_tick(e);
    u32 left = e->armed ? e->due - timer_ms_fine() : 0;
    if (e->armed && !left) left = 1;
    *o = (spec_t){ e->every / 1000, (i64)(e->every % 1000) * 1000000, left / 1000, (i64)(left % 1000) * 1000000 };
}
i64 lx_sys_timerfd_settime(u64 fd, u64 flags, u64 unew, u64 uold, u64 e, u64 f) {
    (void)e; (void)f;
    spec_t s, old; i64 rc;
    if (copy_from_user(&s, (const void *)(uintptr_t)unew, sizeof s)) return -LX_EFAULT;
    if ((flags & ~3ULL) || bad(s.every_s, s.every_ns, 1000000000) || bad(s.first_s, s.first_ns, 1000000000)) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    lx_event_t *t = timer_of(fd, &rc);
    if (t) {
        spec_of(t, &old);
        if (t->armed) unlist(t);
        t->count = 0; t->every = to_ms(s.every_s, s.every_ns, 1000000);
        if (s.first_s || s.first_ns) {
            u32 wait = to_ms(s.first_s, s.first_ns, 1000000);
            if (flags & 1) {                           /* TFD_TIMER_ABSTIME */
                i64 left = s.first_s * 1000 + (s.first_ns + 999999) / 1000000 - (i64)(t->wall ? lx_realtime_ms() : timer_ms());
                if (s.first_s > 9000000000LL || left > 1209600000) left = 1209600000;
                wait = left > 0 ? (u32)left : 0;
            }
            lx_timer_arm(t, (flags & 1 ? timer_ms() : timer_ms_up()) + wait);
        }
        lx_waitq_wake_in(&t->wq);                      /* sleepers reckon again */
        rc = 0;
    }
    lx_irq_restore(irq);
    if (!rc && uold && copy_to_user((void *)(uintptr_t)uold, &old, sizeof old)) rc = -LX_EFAULT;
    return rc;
}
i64 lx_sys_timerfd_gettime(u64 fd, u64 ucur, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    spec_t s; i64 rc;
    u64 irq = lx_irq_save();
    lx_event_t *t = timer_of(fd, &rc);
    if (t) { spec_of(t, &s); rc = 0; }
    lx_irq_restore(irq);
    return rc ? rc : copy_to_user((void *)(uintptr_t)ucur, &s, sizeof s) ? -LX_EFAULT : 0;
}

/* ── the process's own timer ──────────────────────────────────────────────── */
static u32 alarm_set(u32 first, u32 every, u32 *was_every) {        /* ms; what was left */
    lx_proc_t *p = lx_proc_current();
    u64 f = lx_irq_save();
    u32 left = 0;
    if (p->alarm_on) { left = p->alarm_due - timer_ms(); if ((i32)left <= 0) left = 1; }
    if (was_every) *was_every = p->alarm_every;
    p->alarm_on = first != 0; p->alarm_due = timer_ms_up() + first; p->alarm_every = every;
    lx_irq_restore(f);
    return left;
}
i64 lx_sys_alarm(u64 s, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    u32 left = alarm_set(to_ms((i64)(u32)s, 0, 1), 0, 0);
    return left && left < 500 ? 1 : (left + 500) / 1000;            /* seconds, never 0 while one is set */
}
typedef struct { i64 every_s, every_us, first_s, first_us; } ival_t;
static ival_t ival(u32 left, u32 every) { return (ival_t){ every / 1000, (i64)(every % 1000) * 1000, left / 1000, (i64)(left % 1000) * 1000 }; }
i64 lx_sys_setitimer(u64 which, u64 unew, u64 uold, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    ival_t v = { 0, 0, 0, 0 }; u32 was = 0;
    if (which) return -LX_EINVAL;                                    /* no CPU-time timers */
    if (unew && copy_from_user(&v, (const void *)(uintptr_t)unew, sizeof v)) return -LX_EFAULT;
    if (bad(v.every_s, v.every_us, 1000000) || bad(v.first_s, v.first_us, 1000000)) return -LX_EINVAL;
    u32 left = alarm_set(to_ms(v.first_s, v.first_us, 1000), to_ms(v.every_s, v.every_us, 1000), &was);
    v = ival(left, was);
    return uold && copy_to_user((void *)(uintptr_t)uold, &v, sizeof v) ? -LX_EFAULT : 0;
}
i64 lx_sys_getitimer(u64 which, u64 ucur, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    if (which) return -LX_EINVAL;
    lx_proc_t *p = lx_proc_current();
    u64 irq = lx_irq_save();
    u32 left = p->alarm_on ? p->alarm_due - timer_ms() : 0;
    if (p->alarm_on && (i32)left <= 0) left = 1;
    ival_t v = ival(left, p->alarm_every);
    lx_irq_restore(irq);
    return copy_to_user((void *)(uintptr_t)ucur, &v, sizeof v) ? -LX_EFAULT : 0;
}
/* p's alarm, if it is due; the next expiry or `until`. Interrupts off. */
u32 lx_alarm_tick(lx_proc_t *p, u32 until) {
    if (!p->alarm_on || p->state != LX_PS_ALIVE) return until;
    u32 now = timer_ms();
    if ((i32)(now - p->alarm_due) >= 0) {
        lx_kinfo_t k = { 0x80, 0, 0, 0 };                            /* SI_KERNEL */
        if (p->alarm_every) p->alarm_due += ((now - p->alarm_due) / p->alarm_every + 1) * p->alarm_every;
        else p->alarm_on = false;
        lx_signal_send_proc(p, 14, &k);
    }
    return p->alarm_on && (i32)(p->alarm_due - until) < 0 ? p->alarm_due : until;
}
