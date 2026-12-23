/* CareOS kernel/linux/lx_mm.c -- a Linux process's memory regions: a sorted
 * table of [start,end) ranges with protection bits. Pure bookkeeping (no page
 * tables): callers pass an unmap callback when pages must go. Host-tested
 * in tests/host/test_lx_mm.c. */
#include "lx.h"

#define PG 0x1000ULL

void *kmalloc(size_t n); void kfree(void *p);

/* Room for need regions. */
static bool room(lx_mm_t *mm, u32 need) {
    if (need <= mm->cap) return true;
    if (need > LX_MM_MAX) return false;
    u32 cap = mm->cap ? mm->cap * 2 : 128; if (cap < need) cap = need; if (cap > LX_MM_MAX) cap = LX_MM_MAX;
    lx_region_t *r = (lx_region_t *)kmalloc(sizeof *r * cap), *was = mm->r;
    if (!r) return false;
    if (mm->n) lx_memcpy(r, was, sizeof *r * mm->n);
    mm->r = r; mm->cap = cap;
    if (was) kfree(was);
    return true;
}

void lx_mm_reset(lx_mm_t *mm) {
    mm->n = 0;
    mm->mmap_top = LX_STACK_TOP - LX_STACK_SIZE - 0x10000000ULL;
    mm->brk_start = mm->brk_cur = 0;
}

/* The first region that ends behind va (n: none). They are in order and apart;
 * a browser has thousands, and every page fault asks. */
#define first lx_mm_first
u32 lx_mm_first(const lx_mm_t *mm, u64 va) {
    u32 lo = 0, hi = mm->n;
    while (lo < hi) { u32 m = (lo + hi) / 2; if (mm->r[m].end > va) hi = m; else lo = m + 1; }
    return lo;
}
static bool overlaps(const lx_mm_t *mm, u64 s, u64 e, u64 *lowest) {
    u32 i = first(mm, s);
    if (i >= mm->n || mm->r[i].start >= e) return false;
    *lowest = mm->r[i].start;
    return true;
}

const lx_region_t *lx_mm_at(const lx_mm_t *mm, u64 va) {
    u32 i = first(mm, va);
    return i < mm->n && mm->r[i].start <= va ? &mm->r[i] : 0;
}

u64 lx_mm_pick(lx_mm_t *mm, u64 hint, u64 len, bool fixed) {
    if (len == 0 || len > LX_USER_MAX - LX_USER_MIN) return LX_MAP_FAIL;
    len = (len + PG - 1) & ~(PG - 1);
    u64 low;
    if (fixed) {
        if (hint & (PG - 1)) return LX_MAP_FAIL;
        if (hint < LX_USER_MIN || hint > LX_USER_MAX - len) return LX_MAP_FAIL;
        return hint;
    }
    if (hint) {
        u64 h = hint & ~(PG - 1);
        if (h >= LX_USER_MIN && h <= LX_USER_MAX - len && !overlaps(mm, h, h + len, &low)) return h;
    }
    if (mm->mmap_top < LX_USER_MIN + len) return LX_MAP_FAIL;
    u64 cand = mm->mmap_top - len;
    while (overlaps(mm, cand, cand + len, &low)) {
        if (low < LX_USER_MIN + len) return LX_MAP_FAIL;
        cand = low - len;
    }
    return cand;
}

static void ref(const lx_mm_t *mm, void *file, int delta) { if (file && mm->file_ref) mm->file_ref(file, delta); }

int lx_mm_copy(lx_mm_t *dst, const lx_mm_t *src) {
    if (!room(dst, src->n)) return -LX_ENOMEM;
    lx_memcpy(dst->r, src->r, sizeof(lx_region_t) * src->n);
    dst->n = src->n; dst->mmap_top = src->mmap_top; dst->brk_start = src->brk_start; dst->brk_cur = src->brk_cur;
    dst->file_ref = src->file_ref;
    for (u32 i = 0; i < dst->n; i++) ref(dst, dst->r[i].file, 1);
    return 0;
}
void lx_mm_release(lx_mm_t *mm) {
    u32 n = mm->n; lx_region_t *r = mm->r;
    mm->n = mm->cap = 0; mm->r = 0;
    for (u32 i = 0; i < n; i++) ref(mm, r[i].file, -1);
    if (r) kfree(r);
}

static void unmap_range(u64 s, u64 e, void (*unmap)(void *, u64, u64), void *ctx) {
    if (unmap) unmap(ctx, s & ~(PG - 1), e);
}

static void del_at(lx_mm_t *mm, u32 i) {          /* the region's file reference goes with it */
    ref(mm, mm->r[i].file, -1);
    for (u32 j = i; j + 1 < mm->n; j++) mm->r[j] = mm->r[j + 1];
    mm->n--;
}
static void ins_at(lx_mm_t *mm, u32 i, lx_region_t r) {   /* a new region pointing at a file holds it */
    ref(mm, r.file, 1);
    for (u32 j = mm->n; j > i; j--) mm->r[j] = mm->r[j - 1];
    mm->r[i] = r; mm->n++;
}

/* Would cutting [s,e) split a region in two? */
static bool cut_splits(const lx_mm_t *mm, u64 s, u64 e) {
    u32 i = first(mm, s);
    return i < mm->n && mm->r[i].start < s && mm->r[i].end > e;
}

/* Remove [s,e) from every region; the caller checked there is room for a split. */
static void cut(lx_mm_t *mm, u64 s, u64 e, void (*unmap)(void *, u64, u64), void *ctx) {
    for (u32 i = first(mm, s); i < mm->n; i++) {
        lx_region_t *r = &mm->r[i];
        if (r->start >= e) return;
        if (r->start < s && r->end > e) {
            lx_region_t tail = *r; tail.start = e;
            if (tail.file) tail.foff += e - r->start;
            r->end = s;
            unmap_range(s, e, unmap, ctx);
            ins_at(mm, i + 1, tail);
            return;
        }
        if (r->start >= s && r->end <= e) { unmap_range(r->start, r->end, unmap, ctx); del_at(mm, i); i--; continue; }
        if (r->start < s) { unmap_range(s, r->end, unmap, ctx); r->end = s; }
        else { unmap_range(r->start, e, unmap, ctx); if (r->file) r->foff += e - r->start; r->start = e; }
    }
}

/* b continues a: same protection, flags and file, and (for a file) the next bytes of it. */
static bool joins(const lx_region_t *a, const lx_region_t *b) {
    if (a->end != b->start || a->prot != b->prot || a->flags != b->flags || a->file != b->file) return false;
    return !a->file || b->foff == a->foff + (a->end - a->start);
}

int lx_mm_insert(lx_mm_t *mm, u64 start, u64 end, u32 prot, u32 flags) {
    return lx_mm_insert_file(mm, start, end, prot, flags, 0, 0);
}
int lx_mm_insert_file(lx_mm_t *mm, u64 start, u64 end, u32 prot, u32 flags, void *file, u64 foff) {
    if (start >= end) return -LX_EINVAL;
    u32 removed = 0;
    for (u32 i = first(mm, start); i < mm->n && mm->r[i].end <= end; i++) if (mm->r[i].start >= start) removed++;
    u32 need = mm->n - removed + (cut_splits(mm, start, end) ? 1 : 0) + 1;
    if (!room(mm, need)) return -LX_ENOMEM;
    cut(mm, start, end, 0, 0);
    u32 i = first(mm, start);
    lx_region_t nr = {start, end, prot, flags, file, file ? foff : 0};
    ins_at(mm, i, nr);
    /* Merge with matching neighbours so brk growth and adjacent mmaps do not fill the table. */
    if (i + 1 < mm->n && joins(&mm->r[i], &mm->r[i + 1])) {
        mm->r[i].end = mm->r[i + 1].end; del_at(mm, i + 1);
    }
    if (i > 0 && joins(&mm->r[i - 1], &mm->r[i])) {
        mm->r[i - 1].end = mm->r[i].end; del_at(mm, i);
    }
    return 0;
}

int lx_mm_remove(lx_mm_t *mm, u64 start, u64 end, void (*unmap)(void *ctx, u64 start, u64 end), void *ctx) {
    if (start >= end) return -LX_EINVAL;
    if (cut_splits(mm, start, end) && !room(mm, mm->n + 1)) return -LX_ENOMEM;
    cut(mm, start, end, unmap, ctx);
    return 0;
}

int lx_mm_protect(lx_mm_t *mm, u64 start, u64 end, u32 prot) {
    if (start >= end) return -LX_EINVAL;
    u64 at = start; u32 splits = 0;
    for (u32 i = first(mm, start); i < mm->n && at < end; i++) {          /* [start,end) must be fully mapped */
        if (mm->r[i].end <= at) continue;
        if (mm->r[i].start > at) return -LX_ENOMEM;
        if ((prot & LX_PROT_W) && mm->r[i].file && (mm->r[i].flags & 1u) && !(mm->r[i].flags & LX_REGION_MAYWRITE))
            return -LX_EACCES;                               /* a shared file mapping its fd could not write */
        if (mm->r[i].start < start) splits++;
        if (mm->r[i].end > end) splits++;
        at = mm->r[i].end;
    }
    if (at < end) return -LX_ENOMEM;
    if (!room(mm, mm->n + splits)) return -LX_ENOMEM;
    for (u32 i = first(mm, start); i < mm->n; i++) {
        lx_region_t *r = &mm->r[i];
        if (r->start >= end) break;
        if (r->end <= start) continue;
        if (r->start < start) {                              /* split off the head */
            lx_region_t head = *r; head.end = start;
            if (r->file) r->foff += start - r->start;
            r->start = start;
            ins_at(mm, i, head); continue;                   /* revisit the tail at i+1 */
        }
        if (r->end > end) {                                  /* split off the tail */
            lx_region_t tail = *r; tail.start = end; r->end = end;
            if (tail.file) tail.foff += end - r->start;
            ins_at(mm, i + 1, tail);
        }
        r->prot = prot;
    }
    /* What is alike again is one region again: a browser opens and closes single pages for writing all day. */
    u32 i = first(mm, start); if (i) i--;
    while (i + 1 < mm->n && mm->r[i + 1].start <= end) {
        if (joins(&mm->r[i], &mm->r[i + 1])) { mm->r[i].end = mm->r[i + 1].end; del_at(mm, i + 1); } else i++;
    }
    return 0;
}
