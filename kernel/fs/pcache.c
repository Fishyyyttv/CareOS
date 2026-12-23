/* CareOS kernel/fs/pcache.c -- the page cache (see include/pcache.h). */
#include "pcache.h"
#include "pageref.h"

#define PC_BUCKETS 4096u

typedef struct pc_ent { struct pc_ent *next; u64 key, index; u32 frame; } pc_ent_t;
static pc_ent_t *s_bucket[PC_BUCKETS];
static u64 s_pages, s_hits, s_misses;

static u32 hash(u64 key, u64 index) {
    u64 h = key * 0x9E3779B97F4A7C15ULL ^ (index + 0x632BE59BD9B4E019ULL) * 0xC2B2AE3D27D4EB4FULL;
    return (u32)(h >> 40) % PC_BUCKETS;
}

static inline u64 irq_save(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

/* With interrupts off: the cached frame, with a reference for the caller. */
static u32 find_locked(u32 b, u64 key, u64 index) {
    for (pc_ent_t *e = s_bucket[b]; e; e = e->next)
        if (e->key == key && e->index == index) { page_ref_get(e->frame); return e->frame; }
    return PC_FAIL;
}

/* One frame of zeroes for every hole and every all-zero page: never written
 * (it is only ever mapped read-only / copy-on-write), never freed. */
static u32 s_zero = PC_FAIL;
u32 pc_zero_frame(void) {
    if (s_zero == PC_FAIL) {
        u32 z = pmm_alloc_frame();
        if (z == PC_FAIL) return PC_FAIL;
        kmemset((void *)(uintptr_t)((u64)z * PAGE_SIZE), 0, PAGE_SIZE);
        page_ref_get(z);                                   /* the zero page's own, never put */
        u64 f = irq_save();
        if (s_zero == PC_FAIL) { s_zero = z; z = PC_FAIL; }
        irq_restore(f);
        if (z != PC_FAIL) page_ref_put(z);
    }
    page_ref_get(s_zero);
    return s_zero;
}
static bool all_zero(const u8 *page) {
    const u64 *q = (const u64 *)page;
    for (u32 i = 0; i < PAGE_SIZE / 8; i++) if (q[i]) return false;
    return true;
}

bool pc_has(u64 key, u64 index) {
    u64 f = irq_save();
    u32 fr = find_locked(hash(key, index), key, index);
    if (fr != PC_FAIL) page_ref_put(fr);
    irq_restore(f);
    return fr != PC_FAIL;
}
u32 pc_get(u64 key, u64 index, pc_fill_fn fill, void *obj) {
    u32 b = hash(key, index);
    u64 f = irq_save();
    u32 fr = find_locked(b, key, index);
    if (fr != PC_FAIL) s_hits++;
    irq_restore(f);
    if (fr != PC_FAIL) return fr;

    /* Below the reserve the page is read into a frame the caller alone owns
     * (nothing is cached), so guest reads cannot eat the memory CareOS keeps. */
    u64 freef = pmm_free_count();
    if (freef <= PC_FLOOR_FRAMES) return PC_FAIL;
    bool cache = freef > PC_RESERVE_FRAMES;
    pc_ent_t *e = cache ? (pc_ent_t *)kmalloc(sizeof *e) : 0;
    u32 mine = pmm_alloc_frame_high();
    if ((cache && !e) || mine == PC_FAIL) { if (e) kfree(e); if (mine != PC_FAIL) pmm_free_frame(mine); return PC_FAIL; }
    page_ref_get(mine);                                    /* the cache's reference (or the caller's, uncached) */
    u8 *page = (u8 *)(uintptr_t)((u64)mine * PAGE_SIZE);
    if (fill(obj, index, page) != 0) { page_ref_put(mine); if (e) kfree(e); return PC_FAIL; }
    if (all_zero(page)) {                                  /* holes and zero pages share one frame */
        page_ref_put(mine);
        if (e) kfree(e);
        return pc_zero_frame();
    }
    if (!cache) return mine;

    f = irq_save();
    fr = find_locked(b, key, index);                       /* someone filled it meanwhile? */
    if (fr == PC_FAIL) {
        e->key = key; e->index = index; e->frame = mine;
        e->next = s_bucket[b]; s_bucket[b] = e;
        page_ref_get(mine);                                /* the caller's reference */
        fr = mine; mine = PC_FAIL; e = 0;
        s_pages++; s_misses++;
    } else s_hits++;
    irq_restore(f);
    if (mine != PC_FAIL) page_ref_put(mine);
    if (e) kfree(e);
    return fr;
}

u32 pc_shrink(u32 want) {
    static u32 hand;
    u32 n = 0;
    for (u32 k = 0; k < PC_BUCKETS && n < want; k++) {
        u64 f = irq_save();
        for (pc_ent_t **p = &s_bucket[hand++ % PC_BUCKETS], *e; (e = *p);) {
            if (page_ref_count(e->frame) != 1) { p = &e->next; continue; }
            *p = e->next; page_ref_put(e->frame); kfree(e); s_pages--; n++;
        }
        irq_restore(f);
    }
    return n;
}

void pc_stats(u64 *pages, u64 *hits, u64 *misses) {
    if (pages) *pages = s_pages;
    if (hits) *hits = s_hits;
    if (misses) *misses = s_misses;
}

#ifndef HOST_TEST
u32 mem_total_mib(void) { u32 t = pmm_ram_mib(); return t ? t : (u32)(kheap_size() >> 20); }
u32 mem_used_mib(void) {
    u32 t = pmm_ram_mib();
    if (!t) return kmem_used() >> 20;
    u64 cached = 0; pc_stats(&cached, 0, 0);
    u64 spare = (pmm_free_count() + cached) >> 8; spare += (kheap_size() - kmem_used()) >> 20;
    return spare < t ? t - (u32)spare : 0;
}
u32 mem_used_pct(void) { return (u32)((u64)mem_used_mib() * 100u / mem_total_mib()); }
#endif
