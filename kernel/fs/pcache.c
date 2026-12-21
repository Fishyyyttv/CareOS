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

u32 pc_get(u64 key, u64 index, pc_fill_fn fill, void *obj) {
    u32 b = hash(key, index);
    u64 f = irq_save();
    u32 fr = find_locked(b, key, index);
    if (fr != PC_FAIL) s_hits++;
    irq_restore(f);
    if (fr != PC_FAIL) return fr;

    pc_ent_t *e = (pc_ent_t *)kmalloc(sizeof *e);
    u32 mine = pmm_alloc_frame();
    if (!e || mine == PC_FAIL) { if (e) kfree(e); if (mine != PC_FAIL) pmm_free_frame(mine); return PC_FAIL; }
    page_ref_get(mine);                                    /* the cache's reference */
    u8 *page = (u8 *)(uintptr_t)((u64)mine * PAGE_SIZE);
    if (fill(obj, index, page) != 0) { page_ref_put(mine); kfree(e); return PC_FAIL; }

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

void pc_stats(u64 *pages, u64 *hits, u64 *misses) {
    if (pages) *pages = s_pages;
    if (hits) *hits = s_hits;
    if (misses) *misses = s_misses;
}
