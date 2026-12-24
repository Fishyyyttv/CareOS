/* CareOS kernel/linux/lx_notify.c -- telling programs that files changed (inotify).
 *
 * A watch is for a path: the canonical one (no links in it) of a folder or a
 * file. lx_sys_file.c says what happened to which path; whoever watches that
 * path, or the folder it is in, gets an event. When something is renamed, the
 * watches on it and below it go along.
 * Not told: what CareOS itself changes in its own files, changes through a
 * mapping, and IN_ACCESS.
 *
 * An instance is an lx_event_t whose count is the events that wait. Interrupts
 * off is the lock. */
#include "lx.h"
#include "lx_vfs.h"

int copy_to_user(void *user_dst, const void *src, u32 len);

#define KEEP    16384u                                    /* events nobody read; then one that says so */
#define MOST    400000u                                   /* watches */
#define BUCKETS 1024u
#define TELL    0x00000FFEu                               /* what can be asked for (and more, IN_ACCESS, that never comes) */
#define ONLYDIR 0x01000000u
#define NOFOLLOW 0x02000000u
#define MASK_CREATE 0x10000000u
#define MASK_ADD 0x20000000u
#define ONESHOT 0x80000000u

typedef struct note { struct note *next; i32 wd; u32 mask, cookie, len; char name[]; } note_t;   /* len: of the name, padded */
typedef struct watch { struct watch *next, *mine; struct lx_inotify *in; i32 wd; u32 mask, hash; char *path; } watch_t;
struct lx_inotify { lx_event_t *e; watch_t *watches; note_t *first, *last; u64 bytes; i32 wd; };
static watch_t *s_tab[BUCKETS]; static u32 s_watches, s_cookie;

static u32 hash(const char *p, u32 n) { u32 h = 2166136261u; for (u32 i = 0; i < n; i++) h = (h ^ (u8)p[i]) * 16777619u; return h; }

/* Interrupts off from here to the calls. */
static void queue(struct lx_inotify *in, i32 wd, u32 mask, u32 cookie, const char *name) {
    note_t *l = in->last;
    u32 n = name ? (u32)kstrlen(name) : 0, len = name ? (n + 16) & ~15u : 0;
    if (l && l->wd == wd && l->mask == mask && l->cookie == cookie && (name ? l->len && !kstrcmp(l->name, name) : !l->len)) return;
    if (in->e->count >= KEEP) {
        if (l->mask == LX_IN_Q_OVERFLOW) return;
        wd = -1; mask = LX_IN_Q_OVERFLOW; cookie = 0; name = 0; len = 0;
    }
    note_t *t = (note_t *)kmalloc(sizeof *t + len);
    if (!t) return;
    kmemset(t, 0, sizeof *t + len);
    t->wd = wd; t->mask = mask; t->cookie = cookie; t->len = len;
    if (name) kmemcpy(t->name, name, n);
    if (l) l->next = t; else in->first = t;
    in->last = t; in->e->count++; in->bytes += 16 + len;
    lx_waitq_wake_in(&in->e->wq);
}
static void out_of_table(watch_t *w) {
    for (watch_t **p = &s_tab[w->hash % BUCKETS]; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
}
static void drop(watch_t *w, bool tell) {
    out_of_table(w); s_watches--;
    for (watch_t **p = &w->in->watches; *p; p = &(*p)->mine) if (*p == w) { *p = w->mine; break; }
    if (tell) queue(w->in, w->wd, LX_IN_IGNORED, 0, 0);
    kfree(w->path); kfree(w);
}
static void tell(const char *path, u32 n, u32 mask, u32 cookie, const char *name) {
    u32 h = hash(path, n);
    for (watch_t *w = s_tab[h % BUCKETS], *next; w; w = next) {
        next = w->next;
        if (w->hash != h || !(w->mask & mask & TELL) || kstrncmp(w->path, path, n) || w->path[n]) continue;
        queue(w->in, w->wd, mask, cookie, name);
        if (w->mask & ONESHOT) drop(w, true);
    }
}
/* The folder path[0..n) and what is called name in it. */
static u32 split(const char *path, const char **name) {
    u32 n = (u32)kstrlen(path), k = n;
    while (k && path[k - 1] != '/') k--;
    *name = path + k;
    return k > 1 ? k - 1 : k;
}

/* What is at the canonical path changed in the way `mask` says (LX_IN_*, with LX_IN_ISDIR for a folder). */
void lx_notify(const char *path, u32 mask) {
    if (!s_watches) return;
    const char *name; u32 n = split(path, &name);
    u64 f = lx_irq_save();
    if (n && *name) tell(path, n, mask, 0, name);
    if (!(mask & (LX_IN_CREATE | LX_IN_DELETE))) tell(path, (u32)kstrlen(path), mask, 0, 0);
    lx_irq_restore(f);
}
void lx_notify_in(const char *dir, const char *name, u32 mask) {
    if (!s_watches) return;
    u64 f = lx_irq_save(); tell(dir, (u32)kstrlen(dir), mask, 0, name); lx_irq_restore(f);
}
static bool below(const char *path, const char *dir, u32 n) { return !kstrncmp(path, dir, n) && (!path[n] || path[n] == '/'); }
/* dir/name is gone for good: whoever watched it, or what was in it. */
void lx_notify_gone(const char *dir, const char *name) {
    if (!s_watches) return;
    u32 d = (u32)kstrlen(dir), n;
    char *p = (char *)kmalloc(d + LX_NAME_MAX + 3);
    if (!p) return;
    ksprintf(p, d > 1 ? "%s/%s" : "%s%s", dir, name); n = (u32)kstrlen(p);
    u32 h = hash(p, n);
    u64 f = lx_irq_save();
    for (watch_t *w = s_tab[h % BUCKETS], *next; w; w = next) {
        next = w->next;
        if (w->hash != h || kstrcmp(w->path, p)) continue;
        if (w->mask & LX_IN_DELETE_SELF) queue(w->in, w->wd, LX_IN_DELETE_SELF, 0, 0);
        drop(w, true);
        next = s_tab[h % BUCKETS];                        /* from the start: the chain changed */
    }
    lx_irq_restore(f);
    kfree(p);
}
/* od/on is nd/nn now; over: something was there before. */
void lx_notify_moved(const char *od, const char *on, const char *nd, const char *nn, bool folder, bool over) {
    if (!s_watches) return;
    u32 isdir = folder ? LX_IN_ISDIR : 0;
    char *a = (char *)kmalloc(2 * (LX_PATH_MAX + LX_NAME_MAX + 3)), *b = a + LX_PATH_MAX + LX_NAME_MAX + 3;
    if (!a) return;
    ksprintf(a, od[1] ? "%s/%s" : "%s%s", od, on); ksprintf(b, nd[1] ? "%s/%s" : "%s%s", nd, nn);
    u32 la = (u32)kstrlen(a), lb = (u32)kstrlen(b);
    u64 f = lx_irq_save();
    u32 cookie = ++s_cookie ? s_cookie : ++s_cookie;
    tell(od, (u32)kstrlen(od), LX_IN_MOVED_FROM | isdir, cookie, on);
    tell(nd, (u32)kstrlen(nd), LX_IN_MOVED_TO | isdir, cookie, nn);
    lx_irq_restore(f);
    if (over) lx_notify_gone(nd, nn);
    f = lx_irq_save();
    tell(a, la, LX_IN_MOVE_SELF, 0, 0);
    watch_t *moved = 0;
    for (u32 i = 0; i < BUCKETS; i++) for (watch_t *w = s_tab[i], *next; w; w = next) {
        next = w->next;
        if (!below(w->path, a, la)) continue;
        u32 rest = (u32)kstrlen(w->path + la) + 1;
        char *p = (char *)kmalloc(lb + rest);
        if (!p) continue;
        kmemcpy(p, b, lb); kmemcpy(p + lb, w->path + la, rest);
        out_of_table(w); kfree(w->path); w->path = p; w->hash = hash(p, (u32)kstrlen(p));
        w->next = moved; moved = w;                       /* back in when all were looked at */
    }
    while (moved) { watch_t *w = moved; moved = w->next; w->next = s_tab[w->hash % BUCKETS]; s_tab[w->hash % BUCKETS] = w; }
    lx_irq_restore(f);
    kfree(a);
}

/* ── the calls ────────────────────────────────────────────────────────────── */
i64 lx_sys_inotify_init1(u64 flags, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    if (flags & ~(u64)0x80800) return -LX_EINVAL;
    lx_event_t *ev = lx_event_new(0, false);
    struct lx_inotify *in = (struct lx_inotify *)kmalloc(sizeof *in);
    if (!ev || !in) { kfree(ev); kfree(in); return -LX_ENOMEM; }
    kmemset(in, 0, sizeof *in);
    in->e = ev; ev->inotify = in;
    i64 r = lx_fd_install(LX_FD_EVENT, ev, (u32)flags);
    if (r < 0) { kfree(ev); kfree(in); }
    return r;
}
i64 lx_sys_inotify_init(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { (void)a; return lx_sys_inotify_init1(0, b, c, d, e, f); }
/* Nobody has the instance any more. */
void lx_inotify_free(struct lx_inotify *in) {
    u64 f = lx_irq_save();
    while (in->watches) drop(in->watches, false);
    note_t *t = in->first;
    lx_irq_restore(f);
    while (t) { note_t *n = t->next; kfree(t); t = n; }
    kfree(in);
}
/* The instance of fd: interrupts off. */
static struct lx_inotify *instance(u64 fd, i64 *err) {
    lx_fd_t *x = lx_fd_get(fd);
    *err = !x ? -LX_EBADF : -LX_EINVAL;
    return x && x->kind == LX_FD_EVENT && x->obj ? ((lx_event_t *)x->obj)->inotify : 0;
}
i64 lx_sys_inotify_add_watch(u64 fd, u64 upath, u64 m, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    u32 mask = (u32)m; i64 rc;
    if (!(mask & 0xFFF) || (mask & (MASK_ADD | MASK_CREATE)) == (MASK_ADD | MASK_CREATE)) return -LX_EINVAL;
    u64 irq = lx_irq_save();
    struct lx_inotify *in = instance(fd, &rc);
    lx_irq_restore(irq);
    if (!in) return rc;
    char *canon = (char *)kmalloc(LX_PATH_MAX); lx_node_t *n = 0;
    watch_t *w = (watch_t *)kmalloc(sizeof *w); char *path = 0;
    rc = canon && w ? lx_path_node(upath, mask & NOFOLLOW ? LX_WALK_NOFOLLOW : 0, &n, canon) : -LX_ENOMEM;
    if (!rc && (mask & ONLYDIR) && n->type != LX_NT_DIR) rc = -LX_ENOTDIR;
    if (!rc) rc = lx_node_access(n, 0, ACC_R);
    if (!rc) { u32 l = (u32)kstrlen(canon) + 1; if ((path = (char *)kmalloc(l))) kmemcpy(path, canon, l); else rc = -LX_ENOMEM; }
    if (n) lx_node_put(n);
    if (!rc) {
        u32 h = hash(path, (u32)kstrlen(path));
        irq = lx_irq_save();
        if ((in = instance(fd, &rc))) {
            watch_t *o = s_tab[h % BUCKETS];
            while (o && !(o->in == in && o->hash == h && !kstrcmp(o->path, path))) o = o->next;
            if (o && (mask & MASK_CREATE)) rc = -LX_EEXIST;
            else if (o) { o->mask = (mask & MASK_ADD ? o->mask : 0) | (mask & (0xFFF | ONESHOT)); rc = o->wd; }
            else if (s_watches >= MOST) rc = -LX_ENOSPC;
            else {
                kmemset(w, 0, sizeof *w);
                w->in = in; w->mask = mask & (0xFFF | ONESHOT); w->hash = h; w->path = path; w->wd = ++in->wd;
                w->next = s_tab[h % BUCKETS]; s_tab[h % BUCKETS] = w; w->mine = in->watches; in->watches = w; s_watches++;
                rc = w->wd; w = 0; path = 0;
            }
        }
        lx_irq_restore(irq);
    }
    kfree(canon); kfree(w); kfree(path);
    return rc;
}
i64 lx_sys_inotify_rm_watch(u64 fd, u64 wd, u64 c, u64 d, u64 e, u64 f) {
    (void)c; (void)d; (void)e; (void)f;
    i64 rc; u64 irq = lx_irq_save();
    struct lx_inotify *in = instance(fd, &rc);
    if (in) { watch_t *w = in->watches; while (w && w->wd != (i32)wd) w = w->mine; if (w) { drop(w, true); rc = 0; } else rc = -LX_EINVAL; }
    lx_irq_restore(irq);
    return rc;
}
u32 lx_inotify_unread(struct lx_inotify *in) { return in->bytes > 0x7FFFFFFF ? 0x7FFFFFFF : (u32)in->bytes; }
/* As many events as fit; 0: there are none. */
i64 lx_inotify_take(struct lx_inotify *in, u64 ubuf, u64 n) {
    i64 done = 0;
    for (;;) {
        u64 f = lx_irq_save();
        note_t *t = in->first;
        if (t && 16 + (u64)t->len > n - (u64)done) { lx_irq_restore(f); return done ? done : -LX_EINVAL; }
        if (t) { in->first = t->next; if (!t->next) in->last = 0; in->e->count--; in->bytes -= 16 + t->len; }
        lx_irq_restore(f);
        if (!t) return done;
        u32 k = 16 + t->len;
        int bad = copy_to_user((void *)(uintptr_t)(ubuf + (u64)done), &t->wd, k);
        kfree(t);
        if (bad) return done ? done : -LX_EFAULT;
        done += k;
    }
}
