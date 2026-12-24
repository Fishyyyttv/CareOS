/* CareOS kernel/linux/lx_futex.c -- futex(2) for Linux threads.
 *
 * Waiters are keyed by (address space, user address), or, in memory processes
 * share, by (file, offset): each may have it at another address. Each task has at most
 * one wait in progress, so the waiter records live in a table indexed by task
 * slot, never on a kernel stack a killed thread would leave behind.
 * The "is *uaddr still val?" check and going to sleep happen with interrupts
 * off, on the one processor the kernel runs on, so no wake can slip in
 * between. The programs' own threads may be running meanwhile (kernel/smp.c):
 * what is changed in their memory is changed in one step (swap_user). */
#include "lx.h"

int copy_to_user(void *user_dst, const void *src, u32 len);
int copy_from_user(void *dst, const void *user_src, u32 len);

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_REQUEUE 3
#define FUTEX_CMP_REQUEUE 4
#define FUTEX_WAKE_OP 5
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_CLOCK_REALTIME 256
#define LX_ETIMEDOUT 110

typedef struct { const void *of; u64 at; } fkey_t;
typedef struct { fkey_t key; u32 bitset; bool active, woken; } waiter_t;
static waiter_t s_w[MAX_TASKS];
/* How many sleep on a word, by its place in the page (the same at every address it is seen at).
 * Read by the other processors (lx_quick.c): counted before the word is looked at. */
volatile u32 lx_futex_waiting[1024];
static volatile u32 *many(const waiter_t *w) { return &lx_futex_waiting[(w->key.at & 4095) >> 2]; }
static void gone(waiter_t *w) { if (w->active && !w->woken) (*many(w))--; w->active = false; }

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)

void lx_futex_forget(int idx) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); if (idx >= 0 && idx < MAX_TASKS) gone(&s_w[idx]); if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

/* Interrupts off. */
static fkey_t key_of(lx_vm_t *vm, u64 uaddr) {
    uaddr = lx_addr(vm, uaddr);
    const lx_region_t *r = lx_vm_region(vm, uaddr);
    if (r && r->file && (r->flags & 1u)) return (fkey_t){ r->file, r->foff + (uaddr - r->start) };       /* MAP_SHARED */
    return (fkey_t){ vm, uaddr };
}
/* *uaddr from old to nv, if it is still old. 1: done, 0: it was not (*old is what it is), < 0: no such memory. Interrupts off. */
static int swap_user(u64 uaddr, u32 *old, u32 nv) {
    u32 was = *old; u8 ok;
    if (lx_fault_in(uaddr, 4, true)) return -LX_EFAULT;
    uaddr = lx_addr(lx_vm_current(), uaddr);
    __asm__ volatile ("lock cmpxchgl %3, %1; sete %2" : "+a"(was), "+m"(*(volatile u32 *)(uintptr_t)uaddr), "=q"(ok) : "r"(nv) : "cc", "memory");
    *old = was;
    return ok;
}
static bool same(fkey_t a, fkey_t b) { return a.of == b.of && a.at == b.at; }

static int wake(fkey_t k, u32 n, u32 bitset) {
    int woke = 0;
    for (int i = 0; i < MAX_TASKS && (u32)woke < n; i++) {
        waiter_t *w = &s_w[i];
        if (!w->active || w->woken || !same(w->key, k) || !(w->bitset & bitset)) continue;
        if (task_slot_dead(i)) { gone(w); continue; }
        w->woken = true; (*many(w))--;
        task_wake(i);
        woke++;
    }
    return woke;
}

int lx_futex_wake(lx_vm_t *vm, u64 uaddr, u32 n) {
    u64 f; IRQ_OFF(f);
    int r = wake(key_of(vm, uaddr), n, ~0u);
    IRQ_ON(f);
    return r;
}

/* deadline: timer_ms() value, 0 = none. */
static i64 wait(lx_vm_t *vm, u64 uaddr, u32 val, u32 deadline, u32 bitset) {
    int me = task_current_idx();
    if (me < 0 || me >= MAX_TASKS) return -LX_EAGAIN;
    u64 f; IRQ_OFF(f);
    u32 cur;
    waiter_t *w = &s_w[me];
    gone(w);
    w->key = key_of(vm, uaddr); w->bitset = bitset; w->woken = false; w->active = true; (*many(w))++;
    __sync_synchronize();
    if (copy_from_user(&cur, (const void *)(uintptr_t)uaddr, 4)) { gone(w); IRQ_ON(f); return -LX_EFAULT; }
    if (cur != val) { gone(w); IRQ_ON(f); return -LX_EAGAIN; }
    i64 rc = 0;
    while (!w->woken) {
        u32 now = timer_ms_fine();
        if (deadline && (i32)(now - deadline) >= 0) { rc = -LX_ETIMEDOUT; break; }
        if (lx_signal_pending_interrupts()) { rc = -LX_EINTR; break; }
        u32 until = now + 20;                       /* recheck signals now and then */
        if (deadline && (i32)(deadline - until) < 0) until = deadline;
        if (until == deadline) task_block_fine(until); else task_block_timed(until);
        task_yield();                               /* interrupts stay off until we run again */
    }
    gone(w);
    IRQ_ON(f);
    return rc;
}

static u64 deadline_from(u64 uts, bool absolute, bool realtime) {
    if (!uts) return 0;
    i64 ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)uts, sizeof ts)) return ~0ULL;
    if (ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000) return ~0ULL;
    u64 ms = (u64)ts[0] * 1000 + ((u64)ts[1] + 999999) / 1000000;
    if (!absolute) return (u64)timer_ms_up() + ms;
    u64 now = realtime ? lx_realtime_ms() : timer_ms();
    return ms <= now ? (u64)timer_ms() : (u64)timer_ms() + (ms - now);
}

static bool op_cmp(u32 cmp, i32 a, i32 b) {
    switch (cmp) { case 0: return a == b; case 1: return a != b; case 2: return a < b;
                   case 3: return a <= b; case 4: return a > b; case 5: return a >= b; }
    return false;
}

i64 lx_sys_futex(u64 uaddr, u64 op, u64 val, u64 utime, u64 uaddr2, u64 val3) {
    lx_vm_t *vm = lx_vm_current();
    if (!vm) return -LX_EINVAL;
    if (uaddr & 3) return -LX_EINVAL;
    u32 cmd = (u32)op & 127;
    bool rt = (op & FUTEX_CLOCK_REALTIME) != 0;
    switch (cmd) {
    case FUTEX_WAIT: case FUTEX_WAIT_BITSET: {
        u32 bits = cmd == FUTEX_WAIT ? ~0u : (u32)val3;
        if (!bits) return -LX_EINVAL;
        u64 dl = deadline_from(utime, cmd == FUTEX_WAIT_BITSET, rt);
        if (dl == ~0ULL) return -LX_EINVAL;
        u32 d32 = dl ? ((u32)dl ? (u32)dl : 1u) : 0u;            /* 0 means "no deadline" */
        return wait(vm, uaddr, (u32)val, d32, bits);
    }
    case FUTEX_WAKE: case FUTEX_WAKE_BITSET: {
        u32 bits = cmd == FUTEX_WAKE ? ~0u : (u32)val3;
        if (!bits) return -LX_EINVAL;
        u64 f; IRQ_OFF(f);
        int r = wake(key_of(vm, uaddr), (u32)val, bits);
        IRQ_ON(f);
        return r;
    }
    case FUTEX_REQUEUE: case FUTEX_CMP_REQUEUE: {
        u64 f; IRQ_OFF(f);
        if (cmd == FUTEX_CMP_REQUEUE) {
            u32 cur;
            if (copy_from_user(&cur, (const void *)(uintptr_t)uaddr, 4)) { IRQ_ON(f); return -LX_EFAULT; }
            if (cur != (u32)val3) { IRQ_ON(f); return -LX_EAGAIN; }
        }
        fkey_t from = key_of(vm, uaddr), to = key_of(vm, uaddr2);
        int r = wake(from, (u32)val, ~0u);
        u32 moved = 0, limit = (u32)utime;                      /* val2 rides in the timeout slot */
        for (int i = 0; i < MAX_TASKS && moved < limit; i++) {
            waiter_t *w = &s_w[i];
            if (w->active && !w->woken && same(w->key, from)) { volatile u32 *was = many(w); w->key = to; (*many(w))++; __sync_synchronize(); (*was)--; moved++; }
        }
        IRQ_ON(f);
        return r + (i64)moved;
    }
    case FUTEX_WAKE_OP: {
        u32 o = (u32)val3, kind = (o >> 28) & 7, cmp = (o >> 24) & 15;
        i32 oparg = (i32)((o >> 12) & 0xfff), cmparg = (i32)(o & 0xfff);
        if ((o >> 28) & 8) oparg = 1 << (oparg & 31);
        if (oparg & 0x800 && !((o >> 28) & 8)) oparg |= ~0xfff;      /* sign-extend 12 bits */
        if (cmparg & 0x800) cmparg |= ~0xfff;
        u64 f; IRQ_OFF(f);
        i32 old, nv;
        if (copy_from_user(&old, (const void *)(uintptr_t)uaddr2, 4)) { IRQ_ON(f); return -LX_EFAULT; }
      again:
        switch (kind) { case 0: nv = oparg; break; case 1: nv = old + oparg; break; case 2: nv = old | oparg; break;
                        case 3: nv = old & ~oparg; break; case 4: nv = old ^ oparg; break;
                        default: IRQ_ON(f); return -LX_ENOSYS; }
        { int s = swap_user(uaddr2, (u32 *)&old, (u32)nv); if (s < 0) { IRQ_ON(f); return -LX_EFAULT; } if (!s) goto again; }
        int r = wake(key_of(vm, uaddr), (u32)val, ~0u);
        if (op_cmp(cmp, old, cmparg)) r += wake(key_of(vm, uaddr2), (u32)utime, ~0u);
        IRQ_ON(f);
        return r;
    }
    default:
        return -LX_ENOSYS;                                      /* PI futexes: not used by glibc's defaults */
    }
}

/* A thread is leaving: robust mutexes it held are marked OWNER_DIED and one
 * waiter on each is woken (at most 2048 list entries, as Linux). */
#define FUTEX_WAITERS    0x80000000u
#define FUTEX_OWNER_DIED 0x40000000u
#define FUTEX_TID_MASK   0x3fffffffu
static void robust_one(lx_vm_t *vm, u64 uaddr, u32 tid) {
    u32 v;
    if (uaddr & 3 || copy_from_user(&v, (const void *)(uintptr_t)uaddr, 4)) return;
    for (;;) {
        if ((v & FUTEX_TID_MASK) != tid) return;
        u64 f; IRQ_OFF(f);
        int s = swap_user(uaddr, &v, (v & FUTEX_WAITERS) | FUTEX_OWNER_DIED);
        IRQ_ON(f);
        if (s < 0) return;
        if (s) break;
    }
    if (v & FUTEX_WAITERS) lx_futex_wake(vm, uaddr, 1);
}
void lx_robust_exit(lx_thread_t *t, u32 tid) {
    if (!t->robust_head) return;
    lx_vm_t *vm = t->proc->vm;
    u64 head[3];                                                /* list, futex_offset, list_op_pending */
    if (copy_from_user(head, (const void *)(uintptr_t)t->robust_head, sizeof head)) return;
    i64 off = (i64)head[1];
    u64 e = head[0];
    for (u32 n = 0; e && e != t->robust_head && n < 2048; n++) {
        u64 next;
        if (copy_from_user(&next, (const void *)(uintptr_t)e, 8)) break;
        if (e != head[2]) robust_one(vm, (u64)((i64)(e & ~1ULL) + off), tid);
        e = next;
    }
    if (head[2]) robust_one(vm, (u64)((i64)(head[2] & ~1ULL) + off), tid);
}
