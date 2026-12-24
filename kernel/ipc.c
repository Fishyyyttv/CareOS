/* =============================================================================
 * CareOS - kernel/ipc.c
 * Pipes, message queues, local stream sockets, shared memory, event bus,
 * signals, spawn/wait. See include/ipc.h for the model.
 * ============================================================================= */
#include "ipc.h"
#include "elf_image.h"
#include "native.h"

/* -- interrupt-off critical sections ---------------------------------------- */
static inline u64 irq_save(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f;
}
static inline void irq_restore(u64 f) {
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}

/* -- wait queues ------------------------------------------------------------- */
static wq_t *g_wait_on[MAX_TASKS];      /* queue each task is currently parked on */
static wq_t  g_exitwq, g_sigwq;

void wq_wake_all(wq_t *q) {
    for (u32 w = 0; w < MAX_TASKS / 64; w++) {
        u64 m = q->waiting.m[w];
        q->waiting.m[w] = 0;
        while (m) {
            u32 i = w * 64 + (u32)__builtin_ctzll(m);
            m &= m - 1;
            g_wait_on[i] = NULL;
            task_wake((int)i);
        }
    }
}

/* Park the caller on q (interrupts MUST already be off; the caller re-checks
 * its condition in a loop). Returns 0 when woken, -ETIMEDOUT when the timeout
 * lapsed, -EINTR when a (non-fatal) signal is pending. */
static int wq_wait(wq_t *q, u32 timeout) {
    int me = task_self_index();
    if (me <= 0 || me >= MAX_TASKS) return -IPC_EINVAL;
    if (task_sig_pending(me) & ~(1u << SIGINT)) return -IPC_EINTR;
    ts_add(&q->waiting, (u32)me);
    g_wait_on[me] = q;
    u32 dl = 0;
    if (timeout != IPC_FOREVER) { dl = timer_ms() + timeout; if (!dl) dl = 1; }
    task_block_timed(dl);
    task_yield();
    g_wait_on[me] = NULL;
    if (ts_has(&q->waiting, (u32)me)) { ts_del(&q->waiting, (u32)me); return -IPC_ETIMEDOUT; }
    return 0;
}

/* Wait for the remainder of a timeout that began at t0. */
static int wq_wait_rem(wq_t *q, u32 timeout, u32 t0) {
    if (timeout == 0) return -IPC_EAGAIN;
    u32 rem = IPC_FOREVER;
    if (timeout != IPC_FOREVER) {
        u32 el = timer_ms() - t0;
        if (el >= timeout) return -IPC_ETIMEDOUT;
        rem = timeout - el;
    }
    return wq_wait(q, rem);
}

void ipc_signal_notify(int idx, u32 sig) {
    (void)sig;
    if (idx <= 0 || idx >= MAX_TASKS) return;
    wq_t *q = g_wait_on[idx];
    if (q) { ts_del(&q->waiting, (u32)idx); g_wait_on[idx] = NULL; task_wake(idx); }
    if (ts_has(&g_sigwq.waiting, (u32)idx)) { ts_del(&g_sigwq.waiting, (u32)idx); task_wake(idx); }
}

static int g_parent[MAX_TASKS];          /* spawner slot index + 1 (0 = none) */
static int cur_idx(void) { return task_self_index(); }
static bool cur_is_kernel(void) { return !task_is_user_idx(cur_idx()); }

static bool name_ok(const char *s) {
    u32 n = 0;
    if (!s || !s[0]) return false;
    for (; s[n]; n++) if (n >= IPC_NAME_MAX - 1 || (u8)s[n] < 0x21 || (u8)s[n] > 0x7e) return false;
    return true;
}

/* ============================== pipes ======================================= */
#define PIPES 16
#define PIPE_CAP 4096
typedef struct {
    bool used;
    u16  readers, writers;
    u32  head, len;
    wq_t rq, wq;
    u8   buf[PIPE_CAP];
} ipc_pipe_t;
static ipc_pipe_t g_pipes[PIPES];

int ipc_pipe_new(void) {
    u64 f = irq_save(); int r = -IPC_EMFILE;
    for (int i = 0; i < PIPES; i++) if (!g_pipes[i].used) {
        kmemset(&g_pipes[i], 0, sizeof g_pipes[i]);
        g_pipes[i].used = true; g_pipes[i].readers = g_pipes[i].writers = 1;
        r = i; break;
    }
    irq_restore(f); return r;
}

int ipc_pipe_read(int pi, void *buf, u32 n, u32 timeout) {
    if (pi < 0 || pi >= PIPES || !g_pipes[pi].used) return -IPC_EBADF;
    if (!n) return 0;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    ipc_pipe_t *p = &g_pipes[pi];
    for (;;) {
        if (p->len) {
            u32 k = n < p->len ? n : p->len;
            for (u32 i = 0; i < k; i++) ((u8 *)buf)[i] = p->buf[(p->head + i) % PIPE_CAP];
            p->head = (p->head + k) % PIPE_CAP; p->len -= k;
            wq_wake_all(&p->wq);
            r = (int)k; break;
        }
        if (!p->writers) { r = 0; break; }              /* EOF */
        r = wq_wait_rem(&p->rq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}

int ipc_pipe_write(int pi, const void *buf, u32 n, u32 timeout) {
    if (pi < 0 || pi >= PIPES || !g_pipes[pi].used) return -IPC_EBADF;
    if (!n) return 0;
    u64 f = irq_save(); u32 t0 = timer_ms(); u32 done = 0; int r = 0;
    ipc_pipe_t *p = &g_pipes[pi];
    while (done < n) {
        if (!p->readers) { r = -IPC_EPIPE; break; }
        u32 room = PIPE_CAP - p->len;
        if (room) {
            u32 k = n - done < room ? n - done : room;
            for (u32 i = 0; i < k; i++)
                p->buf[(p->head + p->len + i) % PIPE_CAP] = ((const u8 *)buf)[done + i];
            p->len += k; done += k;
            wq_wake_all(&p->rq);
            continue;
        }
        r = wq_wait_rem(&p->wq, timeout, t0);
        if (r < 0) break;
        r = 0;
    }
    irq_restore(f);
    return done ? (int)done : r;     /* partial writes report the bytes written */
}

void ipc_pipe_end_close(int pi, bool write_end) {
    if (pi < 0 || pi >= PIPES || !g_pipes[pi].used) return;
    u64 f = irq_save();
    ipc_pipe_t *p = &g_pipes[pi];
    if (write_end) { if (p->writers) p->writers--; } else { if (p->readers) p->readers--; }
    wq_wake_all(&p->rq); wq_wake_all(&p->wq);
    if (!p->readers && !p->writers) p->used = false;
    irq_restore(f);
}

/* ========================== message queues ================================== */
#define MQS 8
#define MQ_DEPTH 16
typedef struct {
    bool used, unlinked;
    char name[IPC_NAME_MAX];
    taskset_t open;                  /* tasks holding it open */
    u32  count;
    ipc_msg_t m[MQ_DEPTH];
    wq_t rq, wq;
} ipc_mq_t;
static ipc_mq_t g_mq[MQS];

static void mq_maybe_free(ipc_mq_t *q) {
    if (q->used && q->unlinked && ts_empty(&q->open)) q->used = false;
}

int ipc_mq_open(const char *name, bool create) {
    if (!name_ok(name)) return -IPC_EINVAL;
    u64 f = irq_save(); int r = -IPC_ENOENT; int me = cur_idx();
    for (int i = 0; i < MQS; i++)
        if (g_mq[i].used && !g_mq[i].unlinked && !kstrcmp(g_mq[i].name, name)) {
            ts_add(&g_mq[i].open, (u32)me); r = i; goto out;
        }
    if (create) {
        r = -IPC_ENOMEM;
        for (int i = 0; i < MQS; i++) if (!g_mq[i].used) {
            kmemset(&g_mq[i], 0, sizeof g_mq[i]);
            g_mq[i].used = true; kstrcpy(g_mq[i].name, name);
            kmemset(&g_mq[i].open, 0, sizeof g_mq[i].open); ts_add(&g_mq[i].open, (u32)me); r = i; break;
        }
    }
out:
    irq_restore(f); return r;
}

int ipc_mq_send(int qi, const ipc_msg_t *m, u32 timeout) {
    if (qi < 0 || qi >= MQS || !g_mq[qi].used) return -IPC_EBADF;
    if (m->len > IPC_MSG_DATA) return -IPC_EMSGSIZE;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    ipc_mq_t *q = &g_mq[qi];
    for (;;) {
        if (q->count < MQ_DEPTH) {
            q->m[q->count++] = *m;
            wq_wake_all(&q->rq); r = 0; break;
        }
        r = wq_wait_rem(&q->wq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}

/* wanted: 0 = first message, >0 = first with exactly that type. */
int ipc_mq_recv(int qi, ipc_msg_t *out, i64 wanted, u32 timeout) {
    if (qi < 0 || qi >= MQS || !g_mq[qi].used) return -IPC_EBADF;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    ipc_mq_t *q = &g_mq[qi];
    for (;;) {
        int hit = -1;
        for (u32 i = 0; i < q->count; i++)
            if (wanted <= 0 || (i64)q->m[i].type == wanted) { hit = (int)i; break; }
        if (hit >= 0) {
            *out = q->m[hit];
            for (u32 i = (u32)hit + 1; i < q->count; i++) q->m[i - 1] = q->m[i];
            q->count--;
            wq_wake_all(&q->wq); r = (int)out->len; break;
        }
        r = wq_wait_rem(&q->rq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}

int ipc_mq_close(int qi) {
    if (qi < 0 || qi >= MQS || !g_mq[qi].used) return -IPC_EBADF;
    u64 f = irq_save();
    ts_del(&g_mq[qi].open, (u32)cur_idx());
    mq_maybe_free(&g_mq[qi]);
    irq_restore(f); return 0;
}

int ipc_mq_unlink(const char *name) {
    if (!name_ok(name)) return -IPC_EINVAL;
    u64 f = irq_save(); int r = -IPC_ENOENT;
    for (int i = 0; i < MQS; i++)
        if (g_mq[i].used && !g_mq[i].unlinked && !kstrcmp(g_mq[i].name, name)) {
            g_mq[i].unlinked = true; mq_maybe_free(&g_mq[i]); r = 0; break;
        }
    irq_restore(f); return r;
}

/* ============================ local sockets ================================= */
#define SOCKS 24
#define SOCK_RING 2048
#define SOCK_BACKLOG 4
enum { S_FREE = 0, S_NEW, S_LISTEN, S_CONN };
typedef struct {
    u8   state;
    u8   refs;
    bool peer_closed;
    int  peer;
    char name[IPC_NAME_MAX];
    u16  head, len;
    u8   nback; int backlog[SOCK_BACKLOG];
    wq_t rq, wq;              /* rq: data/connection available; wq: space/backlog slot */
    u8   ring[SOCK_RING];
} ipc_sock_t;
static ipc_sock_t g_sock[SOCKS];

static int sock_alloc(void) {
    for (int i = 0; i < SOCKS; i++) if (g_sock[i].state == S_FREE) {
        kmemset(&g_sock[i], 0, sizeof g_sock[i]);
        g_sock[i].state = S_NEW; g_sock[i].refs = 1; g_sock[i].peer = -1;
        return i;
    }
    return -1;
}
static void sock_free(int i) {              /* interrupts off */
    ipc_sock_t *s = &g_sock[i];
    if (s->state == S_LISTEN)
        for (u8 k = 0; k < s->nback; k++) {   /* drop never-accepted connections */
            int c = s->backlog[k];
            if (c >= 0 && g_sock[c].state != S_FREE) { g_sock[c].refs = 0; sock_free(c); }
        }
    if (s->peer >= 0 && g_sock[s->peer].state != S_FREE) {
        g_sock[s->peer].peer = -1; g_sock[s->peer].peer_closed = true;
        wq_wake_all(&g_sock[s->peer].rq); wq_wake_all(&g_sock[s->peer].wq);
    }
    wq_wake_all(&s->rq); wq_wake_all(&s->wq);
    s->state = S_FREE; s->peer = -1;
}

int ipc_sock_new(void) {
    u64 f = irq_save(); int r = sock_alloc(); irq_restore(f);
    return r < 0 ? -IPC_EMFILE : r;
}
void ipc_sock_unref(int i) {
    if (i < 0 || i >= SOCKS) return;
    u64 f = irq_save();
    if (g_sock[i].state != S_FREE && (g_sock[i].refs <= 1 || --g_sock[i].refs == 0)) sock_free(i);
    irq_restore(f);
}
static void sock_ref(int i) { if (i >= 0 && i < SOCKS && g_sock[i].state != S_FREE) g_sock[i].refs++; }

int ipc_sock_bind(int i, const char *name) {
    if (i < 0 || i >= SOCKS || g_sock[i].state != S_NEW) return -IPC_EBADF;
    if (!name_ok(name)) return -IPC_EINVAL;
    u64 f = irq_save(); int r = 0;
    for (int k = 0; k < SOCKS; k++)
        if (k != i && g_sock[k].state != S_FREE && g_sock[k].name[0] && !kstrcmp(g_sock[k].name, name)) r = -IPC_EADDRINUSE;
    if (!r) kstrcpy(g_sock[i].name, name);
    irq_restore(f); return r;
}
int ipc_sock_listen(int i) {
    if (i < 0 || i >= SOCKS || g_sock[i].state != S_NEW || !g_sock[i].name[0]) return -IPC_EINVAL;
    g_sock[i].state = S_LISTEN; return 0;
}
int ipc_sock_accept(int i, u32 timeout) {
    if (i < 0 || i >= SOCKS || g_sock[i].state != S_LISTEN) return -IPC_EINVAL;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    ipc_sock_t *s = &g_sock[i];
    for (;;) {
        if (s->state != S_LISTEN) { r = -IPC_EBADF; break; }
        if (s->nback) {
            r = s->backlog[0];
            for (u8 k = 1; k < s->nback; k++) s->backlog[k - 1] = s->backlog[k];
            s->nback--; wq_wake_all(&s->wq); break;
        }
        r = wq_wait_rem(&s->rq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}
int ipc_sock_connect(const char *name, u32 timeout) {
    if (!name_ok(name)) return -IPC_EINVAL;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    for (;;) {
        int l = -1;
        for (int k = 0; k < SOCKS; k++)
            if (g_sock[k].state == S_LISTEN && !kstrcmp(g_sock[k].name, name)) { l = k; break; }
        if (l < 0) { r = -IPC_ECONNREFUSED; break; }
        ipc_sock_t *ls = &g_sock[l];
        if (ls->nback < SOCK_BACKLOG) {
            int c = sock_alloc(), sv = sock_alloc();
            if (c < 0 || sv < 0) {
                if (c >= 0) g_sock[c].state = S_FREE;
                if (sv >= 0) g_sock[sv].state = S_FREE;
                r = -IPC_EMFILE; break;
            }
            g_sock[c].state = g_sock[sv].state = S_CONN;
            g_sock[c].peer = sv; g_sock[sv].peer = c;
            ls->backlog[ls->nback++] = sv;
            wq_wake_all(&ls->rq);
            r = c; break;
        }
        r = wq_wait_rem(&ls->wq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}
int ipc_sock_pair(int *a, int *b) {
    u64 f = irq_save(); int x = sock_alloc(), y = sock_alloc(); int r = 0;
    if (x < 0 || y < 0) {
        if (x >= 0) g_sock[x].state = S_FREE;
        if (y >= 0) g_sock[y].state = S_FREE;
        r = -IPC_EMFILE;
    } else {
        g_sock[x].state = g_sock[y].state = S_CONN;
        g_sock[x].peer = y; g_sock[y].peer = x; *a = x; *b = y;
    }
    irq_restore(f); return r;
}
int ipc_sock_read(int i, void *buf, u32 n, u32 timeout) {
    if (i < 0 || i >= SOCKS || g_sock[i].state != S_CONN) return -IPC_ENOTCONN;
    if (!n) return 0;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    ipc_sock_t *s = &g_sock[i];
    for (;;) {
        if (s->len) {
            u32 k = n < s->len ? n : s->len;
            for (u32 j = 0; j < k; j++) ((u8 *)buf)[j] = s->ring[(s->head + j) % SOCK_RING];
            s->head = (u16)((s->head + k) % SOCK_RING); s->len -= (u16)k;
            wq_wake_all(&s->wq); r = (int)k; break;
        }
        if (s->peer_closed) { r = 0; break; }
        r = wq_wait_rem(&s->rq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}
int ipc_sock_write(int i, const void *buf, u32 n, u32 timeout) {
    if (i < 0 || i >= SOCKS || g_sock[i].state != S_CONN) return -IPC_ENOTCONN;
    if (!n) return 0;
    u64 f = irq_save(); u32 t0 = timer_ms(); u32 done = 0; int r = 0;
    while (done < n) {
        ipc_sock_t *s = &g_sock[i];
        if (s->state != S_CONN) { r = -IPC_EBADF; break; }
        if (s->peer < 0 || s->peer_closed) { r = -IPC_EPIPE; break; }
        ipc_sock_t *d = &g_sock[s->peer];
        u32 room = SOCK_RING - d->len;
        if (room) {
            u32 k = n - done < room ? n - done : room;
            for (u32 j = 0; j < k; j++)
                d->ring[(d->head + d->len + j) % SOCK_RING] = ((const u8 *)buf)[done + j];
            d->len += (u16)k; done += k;
            wq_wake_all(&d->rq); continue;
        }
        r = wq_wait_rem(&d->wq, timeout, t0);    /* peer frees space -> wakes d->wq */
        if (r < 0) break;
        r = 0;
    }
    irq_restore(f); return done ? (int)done : r;
}

/* =========================== shared memory ================================== */
#define SHMS 8
#define SHM_MAX_PAGES 16
#define SHM_BASE   (USER_CODE_BASE + 0x20000000ULL)
#define SHM_STRIDE 0x100000ULL
typedef struct {
    bool used, unlinked;
    char name[IPC_NAME_MAX];
    u32  pages;
    u32  frames[SHM_MAX_PAGES];
    taskset_t attached;
} ipc_shm_t;
static ipc_shm_t g_shm[SHMS];

static void shm_free_if_dead(ipc_shm_t *s) {
    if (s->used && s->unlinked && ts_empty(&s->attached)) {
        for (u32 i = 0; i < s->pages; i++) pmm_free_frame(s->frames[i]);
        s->used = false;
    }
}

int ipc_shm_open(const char *name, u32 pages) {
    if (!name_ok(name) || pages > SHM_MAX_PAGES) return -IPC_EINVAL;
    u64 f = irq_save(); int r = pages ? -IPC_ENOMEM : -IPC_ENOENT;
    for (int i = 0; i < SHMS; i++)
        if (g_shm[i].used && !g_shm[i].unlinked && !kstrcmp(g_shm[i].name, name)) {
            r = (pages > g_shm[i].pages) ? -IPC_EINVAL : i; goto out;
        }
    if (!pages) goto out;
    for (int i = 0; i < SHMS; i++) if (!g_shm[i].used) {
        ipc_shm_t *s = &g_shm[i];
        kmemset(s, 0, sizeof *s);
        u32 got = 0;
        for (; got < pages; got++) {
            u32 fr = pmm_alloc_frame();
            if (fr == (u32)~0u) break;
            kmemset((void *)((u64)fr * PAGE_SIZE), 0, PAGE_SIZE);
            s->frames[got] = fr;
        }
        if (got < pages) { for (u32 k = 0; k < got; k++) pmm_free_frame(s->frames[k]); break; }
        s->used = true; s->pages = pages; kstrcpy(s->name, name); r = i; break;
    }
out:
    irq_restore(f); return r;
}

void *ipc_shm_kptr(int id) {
    if (id < 0 || id >= SHMS || !g_shm[id].used) return NULL;
    return (void *)((u64)g_shm[id].frames[0] * PAGE_SIZE);   /* identity-mapped */
}

u64 ipc_shm_attach(int id) {
    if (id < 0 || id >= SHMS || !g_shm[id].used) return 0;
    int me = cur_idx();
    u64 cr3 = task_current_cr3();
    if (!cr3) return 0;                 /* kernel tasks use ipc_shm_kptr */
    u64 f = irq_save(); u64 base = SHM_BASE + (u64)id * SHM_STRIDE;
    ipc_shm_t *s = &g_shm[id];
    if (!ts_has(&s->attached, (u32)me)) {
        for (u32 i = 0; i < s->pages; i++)
            if (paging_map((pde_t *)cr3, base + (u64)i * PAGE_SIZE,
                           (u64)s->frames[i] * PAGE_SIZE, PTE_PRESENT | PTE_USER | PTE_RW) != 0) {
                for (u32 k = 0; k < i; k++) paging_unmap_user((pde_t *)cr3, base + (u64)k * PAGE_SIZE);
                irq_restore(f); return 0;
            }
        ts_add(&s->attached, (u32)me);
    }
    irq_restore(f); return base;
}

static void shm_detach_task(ipc_shm_t *s, int id, int idx) {
    if (!ts_has(&s->attached, (u32)idx)) return;
    u64 cr3 = task_get_cr3(idx);
    if (cr3) for (u32 i = 0; i < s->pages; i++)
        paging_unmap_user((pde_t *)cr3, SHM_BASE + (u64)id * SHM_STRIDE + (u64)i * PAGE_SIZE);
    ts_del(&s->attached, (u32)idx);
    shm_free_if_dead(s);
}
int ipc_shm_detach(int id) {
    if (id < 0 || id >= SHMS || !g_shm[id].used) return -IPC_EBADF;
    u64 f = irq_save();
    int r = ts_has(&g_shm[id].attached, (u32)cur_idx()) ? 0 : -IPC_EINVAL;
    if (!r) shm_detach_task(&g_shm[id], id, cur_idx());
    irq_restore(f); return r;
}
int ipc_shm_unlink(const char *name) {
    if (!name_ok(name)) return -IPC_EINVAL;
    u64 f = irq_save(); int r = -IPC_ENOENT;
    for (int i = 0; i < SHMS; i++)
        if (g_shm[i].used && !g_shm[i].unlinked && !kstrcmp(g_shm[i].name, name)) {
            g_shm[i].unlinked = true; shm_free_if_dead(&g_shm[i]); r = 0; break;
        }
    irq_restore(f); return r;
}

/* ============================= event bus ==================================== */
#define BUS_SUBS 32
#define BUS_DEPTH 8
typedef struct {
    bool used; int owner;
    char pattern[IPC_NAME_MAX];
    u32  head, count, dropped;
    ipc_event_t q[BUS_DEPTH];
    wq_t wq;
} bus_sub_t;
static bus_sub_t g_bus[BUS_SUBS];
static u32 g_bus_seq;
static ipc_bus_policy_t g_policy;

void ipc_bus_set_policy(ipc_bus_policy_t fn) { g_policy = fn; }

static int default_policy(int idx, bool kernel_caller, const char *topic, int op) {
    (void)idx;
    /* Only kernel code may publish on the sys.* namespace. */
    if (op == IPC_BUS_OP_PUBLISH && !kernel_caller && !kstrncmp(topic, "sys.", 4)) return IPC_EPERM;
    return 0;
}
static int bus_check(const char *topic, int op) {
    int idx = cur_idx(); bool k = cur_is_kernel();
    int rc = g_policy ? g_policy(idx, k, topic, op) : default_policy(idx, k, topic, op);
    return rc ? -(rc > 0 ? rc : -rc) : 0;
}
static bool bus_match(const char *pat, const char *topic) {
    u32 n = (u32)kstrlen(pat);
    if (n && pat[n - 1] == '*') return !kstrncmp(pat, topic, n - 1);
    return !kstrcmp(pat, topic);
}

int ipc_bus_subscribe(const char *pattern) {
    if (!name_ok(pattern)) return -IPC_EINVAL;
    int rc = bus_check(pattern, IPC_BUS_OP_SUBSCRIBE);
    if (rc) return rc;
    u64 f = irq_save(); int r = -IPC_EMFILE;
    for (int i = 0; i < BUS_SUBS; i++) if (!g_bus[i].used) {
        kmemset(&g_bus[i], 0, sizeof g_bus[i]);
        g_bus[i].used = true; g_bus[i].owner = cur_idx(); kstrcpy(g_bus[i].pattern, pattern);
        r = i; break;
    }
    irq_restore(f); return r;
}
int ipc_bus_unsubscribe(int sub) {
    if (sub < 0 || sub >= BUS_SUBS || !g_bus[sub].used) return -IPC_EBADF;
    u64 f = irq_save(); int r = 0;
    if (g_bus[sub].owner != cur_idx() && !cur_is_kernel()) r = -IPC_EPERM;
    else { g_bus[sub].used = false; wq_wake_all(&g_bus[sub].wq); }
    irq_restore(f); return r;
}
int ipc_bus_publish(const char *topic, const void *data, u32 len) {
    if (!name_ok(topic) || len > IPC_EVENT_DATA) return -IPC_EINVAL;
    for (const char *c = topic; *c; c++) if (*c == '*') return -IPC_EINVAL;
    int rc = bus_check(topic, IPC_BUS_OP_PUBLISH);
    if (rc) return rc;
    u64 f = irq_save(); int delivered = 0; u32 seq = ++g_bus_seq;
    for (int i = 0; i < BUS_SUBS; i++) {
        bus_sub_t *s = &g_bus[i];
        if (!s->used || !bus_match(s->pattern, topic)) continue;
        if (s->count == BUS_DEPTH) { s->dropped++; continue; }   /* slow subscriber: drop newest */
        ipc_event_t *e = &s->q[(s->head + s->count++) % BUS_DEPTH];
        kmemset(e, 0, sizeof *e);
        kstrcpy(e->topic, topic); e->len = len; e->sender = (u32)cur_idx() + 1; e->seq = seq;
        if (len) kmemcpy(e->data, data, len);
        wq_wake_all(&s->wq); delivered++;
    }
    irq_restore(f); return delivered;
}
int ipc_bus_recv(int sub, ipc_event_t *ev, u32 timeout) {
    if (sub < 0 || sub >= BUS_SUBS || !g_bus[sub].used) return -IPC_EBADF;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    bus_sub_t *s = &g_bus[sub];
    if (s->owner != cur_idx() && !cur_is_kernel()) { irq_restore(f); return -IPC_EPERM; }
    for (;;) {
        if (!s->used) { r = -IPC_EBADF; break; }
        if (s->count) {
            *ev = s->q[s->head]; s->head = (s->head + 1) % BUS_DEPTH; s->count--;
            r = (int)ev->len; break;
        }
        r = wq_wait_rem(&s->wq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}

/* ============================ signals / spawn =============================== */
int ipc_kill(int pid, int sig) {
    if (sig < 1 || sig > 31 || pid <= 1 || pid > MAX_TASKS) return -IPC_EINVAL;
    int idx = pid - 1;
    u64 f = irq_save(); int r;
    task_t *t = task_get((u32)pid);
    if (!t || t->state == TASK_DEAD) r = -IPC_ENOENT;
    else if (!cur_is_kernel() && idx != cur_idx() && g_parent[idx] != cur_idx() + 1) r = -IPC_EPERM;
    else { signal_send((u32)pid, (u32)sig); r = 0; }
    irq_restore(f); return r;
}
u32 ipc_sigpending(u32 clear_mask) {
    int me = cur_idx(); u64 f = irq_save();
    u32 p = task_sig_pending(me); task_sig_clear(me, clear_mask);
    irq_restore(f); return p;
}
int ipc_sigwait(u32 mask, u32 timeout) {
    mask &= ~((1u << SIGKILL) | (1u << SIGTERM));
    if (!mask) return -IPC_EINVAL;
    int me = cur_idx();
    if (me <= 0) return -IPC_EINVAL;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    for (;;) {
        u32 p = task_sig_pending(me) & mask;
        if (p) { int s = 0; while (!(p & (1u << s))) s++; task_sig_clear(me, 1u << s); r = s; break; }
        if (timeout == 0) { r = -IPC_EAGAIN; break; }
        u32 rem = IPC_FOREVER;
        if (timeout != IPC_FOREVER) {
            u32 el = timer_ms() - t0;
            if (el >= timeout) { r = -IPC_ETIMEDOUT; break; }
            rem = timeout - el;
        }
        ts_add(&g_sigwq.waiting, (u32)me);           /* woken by ipc_signal_notify */
        u32 dl = 0; if (rem != IPC_FOREVER) { dl = timer_ms() + rem; if (!dl) dl = 1; }
        task_block_timed(dl); task_yield();
        ts_del(&g_sigwq.waiting, (u32)me);
    }
    irq_restore(f); return r;
}

static bool spawn_path_ok(const char *canon) {
    if (!kstrncmp(canon, "/System/apps/", 13)) return true;
    char home[64];
    if (syscall_home_of(cur_idx(), home, sizeof home)) {
        u32 n = (u32)kstrlen(home);
        if (!kstrncmp(canon, home, n) && canon[n] == '/') return true;
    }
    return false;
}
int ipc_spawn(const char *path, int in_fd, int out_fd) {
    fs_node_t *node = path ? vfs_resolve_path(path) : NULL;
    if (!node || node->type != FS_FILE) return -IPC_ENOENT;
    char canon[FS_PATH_MAX];
    vfs_get_path(node, canon, sizeof canon);
    if (!cur_is_kernel() && !spawn_path_ok(canon)) return -IPC_EPERM;
    if (!vfs_load(node) || elf_image_validate(node->data, node->size, true) != 0) return -IPC_EINVAL;
    u64 f = irq_save(); int r;
    int tid = elf_load_user(node, node->name, (int)user_current_uid());
    if (tid < 0) { irq_restore(f); return -IPC_ENOMEM; }
    int rc = syscall_spawn_prepare(tid, cur_idx(), in_fd, out_fd);
    if (rc < 0) { task_kill(tid); task_reap(tid); irq_restore(f); return rc; }
    g_parent[tid] = cur_idx() + 1;
    r = tid + 1;
    irq_restore(f); return r;
}
int ipc_wait(int pid, u32 timeout) {
    int idx = pid - 1;
    if (idx <= 0 || idx >= MAX_TASKS || g_parent[idx] != cur_idx() + 1) return -IPC_ECHILD;
    u64 f = irq_save(); u32 t0 = timer_ms(); int r;
    for (;;) {
        if (task_has_exited(idx)) {
            r = task_exit_status(idx);
            task_reap(idx); g_parent[idx] = 0;
            break;
        }
        r = wq_wait_rem(&g_exitwq, timeout, t0);
        if (r < 0) break;
    }
    irq_restore(f); return r;
}

/* ============================ cleanup / stats =============================== */
void ipc_task_exit(int idx) {
    if (idx <= 0 || idx >= MAX_TASKS) return;
    u64 f = irq_save();
    syscall_task_exit_cleanup(idx);                      /* pipe/socket fds */
    for (int i = 0; i < MQS; i++) if (g_mq[i].used) {
        ts_del(&g_mq[i].open, (u32)idx); mq_maybe_free(&g_mq[i]);
    }
    for (int i = 0; i < SHMS; i++) if (g_shm[i].used) shm_detach_task(&g_shm[i], i, idx);
    for (int i = 0; i < BUS_SUBS; i++) if (g_bus[i].used && g_bus[i].owner == idx) g_bus[i].used = false;
    if (g_wait_on[idx]) { ts_del(&g_wait_on[idx]->waiting, (u32)idx); g_wait_on[idx] = NULL; }
    ts_del(&g_sigwq.waiting, (u32)idx);
    for (int i = 0; i < MAX_TASKS; i++) if (g_parent[i] == idx + 1) g_parent[i] = 0;
    wq_wake_all(&g_exitwq);
    irq_restore(f);
}

u32 ipc_stat(int which) {
    u32 n = 0;
    switch (which) {
    case 0: for (int i = 0; i < PIPES; i++) n += g_pipes[i].used; break;
    case 1: for (int i = 0; i < MQS; i++) n += g_mq[i].used; break;
    case 2: for (int i = 0; i < SOCKS; i++) n += g_sock[i].state != S_FREE; break;
    case 3: for (int i = 0; i < SHMS; i++) n += g_shm[i].used; break;
    case 4: for (int i = 0; i < BUS_SUBS; i++) n += g_bus[i].used; break;
    }
    return n;
}

/* ============================== fd glue ===================================== */
int ipc_fd_read(u8 kind, int obj, bool nb, void *buf, u32 n) {
    u32 to = nb ? 0 : IPC_FOREVER;
    if (kind == IPC_K_PIPE_R) return ipc_pipe_read(obj, buf, n, to);
    if (kind == IPC_K_SOCK) return ipc_sock_read(obj, buf, n, to);
    return -IPC_EBADF;                                   /* write end of a pipe */
}
int ipc_fd_write(u8 kind, int obj, bool nb, const void *buf, u32 n) {
    u32 to = nb ? 0 : IPC_FOREVER;
    if (kind == IPC_K_PIPE_W) return ipc_pipe_write(obj, buf, n, to);
    if (kind == IPC_K_SOCK) return ipc_sock_write(obj, buf, n, to);
    return -IPC_EBADF;
}
void ipc_fd_release(u8 kind, int obj) {
    if (kind == IPC_K_PIPE_R) ipc_pipe_end_close(obj, false);
    else if (kind == IPC_K_PIPE_W) ipc_pipe_end_close(obj, true);
    else if (kind == IPC_K_SOCK) ipc_sock_unref(obj);
}
void ipc_fd_ref(u8 kind, int obj) {
    u64 f = irq_save();
    if (obj >= 0) {
        if (kind == IPC_K_PIPE_R && obj < PIPES) g_pipes[obj].readers++;
        else if (kind == IPC_K_PIPE_W && obj < PIPES) g_pipes[obj].writers++;
        else if (kind == IPC_K_SOCK) sock_ref(obj);
    }
    irq_restore(f);
}

/* ============================ syscall front end ============================= */
i64 ipc_syscall(u64 op, u64 a, u64 b, u64 c, u64 d) {
    char name[IPC_NAME_MAX]; int rc;
    switch (op) {
    case IPC_PIPE: {
        int p = ipc_pipe_new(); if (p < 0) return p;
        int fa = syscall_fd_install(IPC_K_PIPE_R, p), fb = -1;
        if (fa >= 0) fb = syscall_fd_install(IPC_K_PIPE_W, p);
        if (fa < 0 || fb < 0) {
            if (fa >= 0) ipc_fd_release(IPC_K_PIPE_R, p); else ipc_pipe_end_close(p, false);
            ipc_pipe_end_close(p, true);
            return -IPC_EMFILE;
        }
        int fds[2] = { fa, fb };
        return copy_to_user((void *)a, fds, sizeof fds) < 0 ? -IPC_EFAULT : 0;
    }
    case IPC_FD_NONBLOCK: {
        u8 k; int o; bool nb;
        if (!syscall_fd_lookup((u32)a, &k, &o, &nb)) return -IPC_EBADF;
        syscall_fd_set_nonblock((u32)a, b != 0); return 0;
    }
    case IPC_MQ_OPEN:
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        return ipc_mq_open(name, b != 0);
    case IPC_MQ_SEND: {
        ipc_msg_t m;
        if (copy_from_user(&m, (const void *)b, sizeof m) < 0) return -IPC_EFAULT;
        return ipc_mq_send((int)a, &m, (u32)c);
    }
    case IPC_MQ_RECV: {
        ipc_msg_t m;
        rc = ipc_mq_recv((int)a, &m, (i64)(i32)c, (u32)d);
        if (rc < 0) return rc;
        return copy_to_user((void *)b, &m, sizeof m) < 0 ? -IPC_EFAULT : rc;
    }
    case IPC_MQ_CLOSE: return ipc_mq_close((int)a);
    case IPC_MQ_UNLINK:
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        return ipc_mq_unlink(name);
    case IPC_SOCKET: {
        int s = ipc_sock_new(); if (s < 0) return s;
        int fd = syscall_fd_install(IPC_K_SOCK, s);
        if (fd < 0) ipc_sock_unref(s);
        return fd;
    }
    case IPC_BIND: case IPC_LISTEN: case IPC_ACCEPT: {
        u8 k; int o; bool nb;
        if (!syscall_fd_lookup((u32)a, &k, &o, &nb) || k != IPC_K_SOCK) return -IPC_EBADF;
        if (op == IPC_BIND) {
            if ((rc = copy_str_from_user_k(name, (const char *)b, sizeof name)) < 0) return rc;
            return ipc_sock_bind(o, name);
        }
        if (op == IPC_LISTEN) return ipc_sock_listen(o);
        int s = ipc_sock_accept(o, (u32)b); if (s < 0) return s;
        int fd = syscall_fd_install(IPC_K_SOCK, s);
        if (fd < 0) ipc_sock_unref(s);
        return fd;
    }
    case IPC_CONNECT: {
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        int s = ipc_sock_connect(name, (u32)b); if (s < 0) return s;
        int fd = syscall_fd_install(IPC_K_SOCK, s);
        if (fd < 0) ipc_sock_unref(s);
        return fd;
    }
    case IPC_SOCKETPAIR: {
        int x, y; if ((rc = ipc_sock_pair(&x, &y)) < 0) return rc;
        int fa = syscall_fd_install(IPC_K_SOCK, x), fb = -1;
        if (fa >= 0) fb = syscall_fd_install(IPC_K_SOCK, y);
        if (fa < 0 || fb < 0) {
            if (fa >= 0) ipc_fd_release(IPC_K_SOCK, x); else ipc_sock_unref(x);
            ipc_sock_unref(y); return -IPC_EMFILE;
        }
        int fds[2] = { fa, fb };
        return copy_to_user((void *)a, fds, sizeof fds) < 0 ? -IPC_EFAULT : 0;
    }
    case IPC_SHM_OPEN:
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        return ipc_shm_open(name, (u32)b);
    case IPC_SHM_ATTACH: { u64 p = ipc_shm_attach((int)a); return p ? (i64)p : -IPC_ENOMEM; }
    case IPC_SHM_DETACH: return ipc_shm_detach((int)a);
    case IPC_SHM_UNLINK:
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        return ipc_shm_unlink(name);
    case IPC_BUS_SUB:
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        return ipc_bus_subscribe(name);
    case IPC_BUS_UNSUB: return ipc_bus_unsubscribe((int)a);
    case IPC_BUS_PUB: {
        u8 data[IPC_EVENT_DATA];
        if ((rc = copy_str_from_user_k(name, (const char *)a, sizeof name)) < 0) return rc;
        if (c > IPC_EVENT_DATA) return -IPC_EINVAL;
        if (c && copy_from_user(data, (const void *)b, (u32)c) < 0) return -IPC_EFAULT;
        return ipc_bus_publish(name, data, (u32)c);
    }
    case IPC_BUS_RECV: {
        ipc_event_t ev;
        rc = ipc_bus_recv((int)a, &ev, (u32)c);
        if (rc < 0) return rc;
        return copy_to_user((void *)b, &ev, sizeof ev) < 0 ? -IPC_EFAULT : rc;
    }
    case IPC_KILL: return ipc_kill((int)a, (int)b);
    case IPC_SIGPENDING: return (i64)ipc_sigpending((u32)a);
    case IPC_SIGWAIT: return ipc_sigwait((u32)a, (u32)b);
    case IPC_SPAWN: {
        char path[FS_PATH_MAX];
        if ((rc = copy_str_from_user_k(path, (const char *)a, sizeof path)) < 0) return rc;
        return ipc_spawn(path, (int)(i32)b, (int)(i32)c);
    }
    case IPC_WAIT: return ipc_wait((int)a, (u32)b);
    case IPC_STAT: return (i64)ipc_stat((int)a);
    }
    return -IPC_EINVAL;
}
