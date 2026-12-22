/* CareOS kernel/linux/lx_lock.c -- file locks: byte ranges held by a process
 * (F_SETLK: what SQLite uses) or by an open file (F_OFD_SETLK), which see each
 * other; and flock, whole files, which only sees itself. Advisory: nothing is
 * kept from reading or writing. One short list, interrupts off to touch it. */
#include "lx.h"
#include "lx_vfs.h"

#define IRQ_OFF(f) __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory")
#define IRQ_ON(f)  do { if ((f) & 0x200) __asm__ volatile ("sti" ::: "memory"); } while (0)
#define LAST 0x7FFFFFFFFFFFFFFFULL      /* a lock to the end of the file, however far it grows */
#define LOCKS_MAX 8192u
#define LX_ENOLCK 37
#define LX_EOVERFLOW 75
enum { RD = 0, WR = 1, UN = 2 };        /* F_RDLCK, F_WRLCK, F_UNLCK */

typedef struct lk { struct lk *next; u64 dev, ino, s, e; const void *owner; i32 pid; u8 type; bool whole; } lk_t;    /* s..e, e included */
static lk_t *s_locks; static u32 s_n; static lx_waitq_t s_wq;

static bool about(const lk_t *l, const lx_node_t *n, bool whole) { return l->ino == n->ino && l->dev == n->dev && l->whole == whole; }

static lk_t *in_the_way(const lx_node_t *n, bool whole, const void *owner, u8 type, u64 s, u64 e) {
    lk_t *best = 0;
    for (lk_t *l = s_locks; l; l = l->next)
        if (about(l, n, whole) && l->owner != owner && l->s <= e && s <= l->e && (type == WR || l->type == WR) && (!best || l->s < best->s)) best = l;
    return best;
}
static void drop(lk_t **at) { lk_t *l = *at; *at = l->next; kfree(l); s_n--; }

/* owner's lock on s..e becomes type (UN: none). spare: two unused entries. Interrupts off. */
static void set(const lx_node_t *n, bool whole, const void *owner, i32 pid, u8 type, u64 s, u64 e, lk_t *spare[2]) {
    for (lk_t **at = &s_locks; *at;) {
        lk_t *l = *at;
        if (!about(l, n, whole) || l->owner != owner) { at = &l->next; continue; }
        if (l->type == type && l->s <= (e == LAST ? e : e + 1) && s <= (l->e == LAST ? LAST : l->e + 1)) {      /* overlaps or touches: one lock */
            if (l->s < s) s = l->s;
            if (l->e > e) e = l->e;
            drop(at); continue;
        }
        if (l->s > e || s > l->e) { at = &l->next; continue; }
        if (l->s < s && l->e > e) {                         /* a hole in the middle: two are left */
            lk_t *r = spare[1]; spare[1] = 0;
            *r = *l; r->s = e + 1; l->e = s - 1; l->next = r; s_n++;
            at = &r->next; continue;
        }
        if (l->s < s) { l->e = s - 1; at = &l->next; }
        else if (l->e > e) { l->s = e + 1; at = &l->next; }
        else drop(at);
    }
    if (type != UN) {
        lk_t *l = spare[0]; spare[0] = 0;
        *l = (lk_t){ s_locks, n->dev, n->ino, s, e, owner, pid, type, whole };
        s_locks = l; s_n++;
    }
    lx_waitq_wake(&s_wq);
}

static i64 take(const lx_node_t *n, bool whole, const void *owner, i32 pid, u8 type, u64 s, u64 e, bool wait) {
    lk_t *spare[2] = { (lk_t *)kmalloc(sizeof(lk_t)), (lk_t *)kmalloc(sizeof(lk_t)) };
    i64 rc = -LX_ENOLCK;
    while (spare[0] && spare[1]) {
        u64 f; IRQ_OFF(f);
        if (type != UN && in_the_way(n, whole, owner, type, s, e)) {
            rc = !wait ? -LX_EAGAIN : lx_signal_pending_interrupts() ? -LX_ERESTARTSYS : 0;
            if (!rc) { lx_waitq_add(&s_wq); lx_block_slice(0); lx_waitq_del(&s_wq); }
            IRQ_ON(f);
            if (rc) break;
            continue;
        }
        rc = type != UN && s_n >= LOCKS_MAX ? -LX_ENOLCK : 0;
        if (!rc) set(n, whole, owner, pid, type, s, e, spare);
        IRQ_ON(f);
        break;
    }
    if (spare[0]) kfree(spare[0]);
    if (spare[1]) kfree(spare[1]);
    return rc;
}

/* Everything owner holds on n (NULL: on any file) goes. */
void lx_lock_drop(const void *owner, const lx_node_t *n) {
    u64 f; IRQ_OFF(f);
    bool any = false;
    for (lk_t **at = &s_locks; *at;) {
        lk_t *l = *at;
        if (l->owner == owner && (!n || (l->ino == n->ino && l->dev == n->dev))) { drop(at); any = true; } else at = &l->next;
    }
    if (any) lx_waitq_wake(&s_wq);
    IRQ_ON(f);
}

typedef struct { i16 type, whence; i32 pad; i64 start, len; i32 pid, pad2; } uflock_t;

/* F_GETLK/SETLK/SETLKW (5..7) and their F_OFD_ twins (36..38). fl is held by the caller. */
i64 lx_lock_fcntl(lx_file_t *fl, u32 oflags, u64 cmd, u64 up) {
    bool ofd = cmd >= 36; u32 what = (u32)(ofd ? cmd - 36 : cmd - 5);
    lx_proc_t *p = lx_proc_current();
    const void *owner = ofd ? (const void *)fl : p;
    uflock_t u;
    if (copy_from_user(&u, (const void *)(uintptr_t)up, sizeof u)) return -LX_EFAULT;
    if ((ofd && u.pid) || u.type < RD || u.type > UN || u.whence < 0 || u.whence > 2 || (!what && u.type == UN)) return -LX_EINVAL;
    lx_node_t *n = fl->node;
    i64 base = u.whence == 1 ? (i64)fl->off : u.whence == 2 ? (i64)n->size : 0, s, e;
    if (__builtin_add_overflow(base, u.start, &s)) return -LX_EOVERFLOW;
    if (u.len > 0) { if (__builtin_add_overflow(s, u.len - 1, &e)) return -LX_EOVERFLOW; }
    else if (u.len < 0) { e = s - 1; if (__builtin_add_overflow(s, u.len, &s)) return -LX_EINVAL; }
    else e = (i64)LAST;
    if (s < 0 || e < 0) return -LX_EINVAL;
    if (!what) {
        u64 f; IRQ_OFF(f);
        lk_t *l = in_the_way(n, false, owner, (u8)u.type, (u64)s, (u64)e);
        if (l) { u.type = l->type; u.whence = 0; u.start = (i64)l->s; u.len = l->e == LAST ? 0 : (i64)(l->e - l->s + 1); u.pid = l->pid; }
        else u.type = UN;
        IRQ_ON(f);
        return copy_to_user((void *)(uintptr_t)up, &u, sizeof u) ? -LX_EFAULT : 0;
    }
    u32 acc = oflags & 3u;
    if ((u.type == RD && acc == 1) || (u.type == WR && acc == 0)) return -LX_EBADF;
    return take(n, false, owner, ofd ? -1 : (i32)p->pid, (u8)u.type, (u64)s, (u64)e, what == 2);
}

i64 lx_lock_flock(lx_file_t *fl, u64 op) {
    u64 how = op & ~4ULL;                                   /* LOCK_NB */
    if (how != 1 && how != 2 && how != 8) return -LX_EINVAL;
    return take(fl->node, true, fl, 0, how == 1 ? RD : how == 2 ? WR : UN, 0, LAST, !(op & 4));
}
