/* CareOS kernel/linux/lx_fs_apps.c -- installed programs over the Linux disk.
 *
 * What `care install` unpacks goes into the disk's folder /apps, a tree like the
 * disk's own (/apps/usr/bin/...). Programs see both as one: a folder that is in
 * both shows the names of both, and /apps has the say where a name is in both.
 * The disk's own files are never changed: taking a program out is removing files,
 * and then everything is as it was. Changes are made in /apps itself.
 *
 * One node for each folder of the disk that was looked at, kept for good. */
#include "lx.h"
#include "lx_vfs.h"

typedef struct unode { lx_node_t n; lx_node_t *low, *up; struct unode *next; } unode_t;
#define U(n) ((unode_t *)(n))
#define TAB 512u
static unode_t *s_tab[TAB];
static const lx_node_ops_t apps_ops;

/* The folder in /apps, held; NULL when there is none, or no longer. */
static lx_node_t *upper(unode_t *u) {
    u64 f = lx_irq_save();
    lx_node_t *h = u->up, *gone = 0;
    if (h && !h->nlink) { gone = h; u->up = h = 0; }
    if (h) lx_node_hold(h);
    lx_irq_restore(f);
    if (gone) lx_node_put(gone);
    return h;
}
/* The node of the disk's folder low with up over it (both references are taken), held. */
static int both(lx_node_t *low, lx_node_t *up, lx_node_t **out) {
    unode_t **b = &s_tab[low->ino % TAB], *u, *made = 0;
    for (;;) {
        u64 f = lx_irq_save();
        for (u = *b; u && u->low != low; u = u->next) {}
        if (!u && made) { u = made; made = 0; u->next = *b; *b = u; lx_node_hold(low); }
        if (u) {
            lx_node_t *was = u->up; u->up = up;
            if (up && up->mtime > u->n.mtime) u->n.mtime = u->n.ctime = up->mtime;       /* caches of what is in it are too old then */
            lx_node_hold(&u->n);
            lx_irq_restore(f);
            if (was) lx_node_put(was);
            lx_node_put(low); kfree(made);
            *out = &u->n;
            return 0;
        }
        lx_irq_restore(f);
        if (!(made = (unode_t *)kmalloc(sizeof *made))) { lx_node_put(low); if (up) lx_node_put(up); return -LX_ENOMEM; }
        made->n = *low; made->n.refs = 1; made->n.cached = true; made->n.name = 0; made->n.priv = 0; made->n.ops = &apps_ops;
        made->low = low; made->up = 0;
    }
}
static int u_lookup(lx_node_t *dir, const char *name, u32 len, lx_node_t **out) {
    lx_node_t *top = upper(U(dir)), *h = 0, *l = 0;
    int e = top ? top->ops->lookup(top, name, len, &h) : -LX_ENOENT;
    if (top) lx_node_put(top);
    if (e && e != -LX_ENOENT) return e;
    if (h && h->type != LX_NT_DIR) { *out = h; return 0; }
    e = U(dir)->low->ops->lookup(U(dir)->low, name, len, &l);
    if (e && !(h && e == -LX_ENOENT)) { if (h) lx_node_put(h); return e; }
    if (l && l->type == LX_NT_DIR) return both(l, h, out);
    if (h && l) lx_node_put(l);
    *out = h ? h : l;
    return 0;
}
static int u_readdir(lx_node_t *dir, u64 *cookie, char name[LX_NAME_MAX + 1], u64 *ino, u8 *dtype) {
    const u64 UP = 1ULL << 61;                          /* past any cookie of the disk's */
    lx_node_t *low = U(dir)->low, *top, *l;
    if (*cookie < UP) {
        int r = low->ops->readdir(low, cookie, name, ino, dtype);
        if (r) return r;
        *cookie = UP;
    }
    if (!(top = upper(U(dir)))) return 0;
    u64 at = *cookie - UP; int r;
    while ((r = top->ops->readdir(top, &at, name, ino, dtype)) == 1) {
        if (!kstrcmp(name, ".") || !kstrcmp(name, "..")) continue;
        if (low->ops->lookup(low, name, (u32)kstrlen(name), &l)) break;
        lx_node_put(l);                                  /* told of already */
    }
    lx_node_put(top);
    *cookie = UP + at;
    return r;
}
static const lx_node_ops_t apps_ops = { .lookup = u_lookup, .readdir = u_readdir };

/* The disk's root with /apps over it: both references are taken. */
lx_node_t *lx_fs_apps_new(lx_node_t *root, lx_node_t *apps) { lx_node_t *n; return both(root, apps, &n) ? 0 : n; }
/* Folders that were removed are let go of (the disk is about to rest). */
void lx_apps_tidy(void) {
    for (u32 b = 0; b < TAB; b++) for (unode_t *u = s_tab[b]; u; u = u->next) { lx_node_t *h = upper(u); if (h) lx_node_put(h); }
}
