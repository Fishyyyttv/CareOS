/* CareOS kernel/linux/lx_pgtree.c -- see lx_pgtree.h. */
#include "lx_pgtree.h"
#include "pageref.h"

#define RB 9u
#define RN 512u
static void *zalloc(u32 bytes) { void *p = kmalloc(bytes); if (p) kmemset(p, 0, bytes); return p; }

u32 *lx_pg_slot(lx_pgtree_t *t, u64 i, bool make) {
    if (!t->top) {
        if (!make) return 0;
        if (!(t->top = zalloc(RN * sizeof(u32)))) return 0;
        t->depth = 0;
    }
    while (i >> (RB * (t->depth + 1u))) {               /* past what the tree covers: a level on top */
        if (!make || t->depth >= 3) return 0;
        void **top = (void **)zalloc(RN * sizeof(void *));
        if (!top) return 0;
        top[0] = t->top; t->top = top; t->depth++;
    }
    void *node = t->top;
    for (u32 d = t->depth; d > 0; d--) {
        void **in = (void **)node;
        u32 k = (u32)(i >> (RB * d)) & (RN - 1);
        if (!in[k]) {
            if (!make) return 0;
            if (!(in[k] = zalloc(d == 1 ? RN * sizeof(u32) : RN * sizeof(void *)))) return 0;
        }
        node = in[k];
    }
    return &((u32 *)node)[i & (RN - 1)];
}

static void let_go(lx_pgtree_t *t, u32 *s) {
    if (*s & LX_PG_DIRTY) t->dirty--;
    t->pages--;
    page_ref_put(LX_PG_FRAME(*s));
    *s = 0;
}
/* Frames of pages >= keep under node (covering pages from base) go, and nodes wholly past keep. */
static void drop(lx_pgtree_t *t, void *node, u32 d, u64 base, u64 keep) {
    if (d == 0) {
        u32 *l = (u32 *)node;
        for (u32 k = 0; k < RN; k++) if (base + k >= keep && l[k]) let_go(t, &l[k]);
        return;
    }
    void **in = (void **)node;
    u64 span = 1ULL << (RB * d);
    for (u32 k = 0; k < RN; k++) {
        if (!in[k]) continue;
        u64 b = base + (u64)k * span;
        if (b + span <= keep) continue;
        drop(t, in[k], d - 1, b, keep);
        if (b >= keep) { kfree(in[k]); in[k] = 0; }
    }
}
void lx_pg_drop(lx_pgtree_t *t, u64 keep) {
    if (!t->top) return;
    drop(t, t->top, t->depth, 0, keep);
    if (keep == 0) { kfree(t->top); t->top = 0; t->depth = 0; }
}

static u32 next(void *node, u32 d, u64 base, u64 *i, u32 want) {
    u64 span = 1ULL << (RB * d);
    for (u32 k = *i > base ? (u32)((*i - base) >> (RB * d)) : 0; k < RN; k++) {
        u64 b = base + (u64)k * span; u32 v;
        if (d == 0) { v = ((u32 *)node)[k]; if (v && (v & want) == want) { *i = b; return v; } }
        else if (((void **)node)[k] && (v = next(((void **)node)[k], d - 1, b, i, want))) return v;
    }
    return 0;
}
u32 lx_pg_next(lx_pgtree_t *t, u64 *i, u32 want) {
    if (!t->top || *i >> (RB * (t->depth + 1u))) return 0;
    return next(t->top, t->depth, 0, i, want);
}

static u32 shrink(lx_pgtree_t *t, void *node, u32 d) {
    u32 n = 0;
    for (u32 k = 0; k < RN; k++) {
        if (d) { if (((void **)node)[k]) n += shrink(t, ((void **)node)[k], d - 1); continue; }
        u32 *s = &((u32 *)node)[k];
        if (*s && !(*s & LX_PG_DIRTY) && page_ref_count(*s) == 1) { let_go(t, s); n++; }
    }
    return n;
}
u32 lx_pg_shrink(lx_pgtree_t *t) { return t->top && t->pages > t->dirty ? shrink(t, t->top, t->depth) : 0; }
