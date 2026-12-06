/* kernel/heap.c -- segregated-fit heap with O(1) accounting.
 *
 * Every block (used or free) sits on one address-ordered list (next/prev in
 * the header), which is what coalescing walks. Free blocks are also on one of
 * NBINS size-class lists, linked through fnext/fprev in the header:
 *   bins 0..63   exact sizes 16, 32, ... 1024 bytes
 *   bins 64..    one per power of two above that
 * and a bitmap says which bins are non-empty. kmalloc takes the head of the
 * exact bin, or the first fit in its power-of-two bin, or the head of the next
 * non-empty bin, so it never walks the used blocks.
 *
 * It used to be one first-fit list over every block: with a page's scripts
 * holding millions of small objects (YouTube, ChatGPT) each kmalloc scanned
 * them all with interrupts off, and scripts ran 5-10x slower than on a PC.
 *
 * Every operation runs with interrupts masked: the scheduler preempts on the
 * timer IRQ, and background tasks (the Doom thread, the browser fetch worker)
 * allocate too, so an unguarded list update could be torn mid-way. */
#include "pure.h"
#include "heap_types.h"
#ifdef HOST_TEST
#undef kmalloc   /* pure.h aliases these to libc; this file DEFINES them */
#undef kfree
#endif

#define HDR_SIZE  sizeof(block_hdr_t)
#define MIN_SPLIT (HDR_SIZE + 16)
#define NSMALL    64                     /* exact bins: 16 .. 1024 bytes */
#define NBINS     (NSMALL + 40)          /* + one per power of two from 2 KB */

#define LINKS(b) (b)
_Static_assert(sizeof(block_hdr_t) == 48, "payloads must stay 16-byte aligned");

static block_hdr_t *heap_head;
static block_hdr_t *s_bin[NBINS];
static u64 s_binmap[(NBINS + 63) / 64];
static u8 *s_heap_lo, *s_heap_hi;       /* [lo, hi) */
static size_t s_heap_size;
static u32 s_used, s_free, s_peak;

#define QUAR_N        2048                       /* the quarantine: see kfree() */
#define QUAR_MAX_SIZE (256u * 1024)                /* big blocks go straight back */
static block_hdr_t *s_quar[QUAR_N];
static u32 s_quar_head, s_quar_n;
static void release(block_hdr_t *b);
void kheap_drain(void);

#ifdef HOST_TEST
static inline u64 irq_save(void) { return 0; }
static inline void irq_restore(u64 f) { (void)f; }
#else
static inline u64 irq_save(void) {
    u64 f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void irq_restore(u64 f) {
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}
#endif

/* The bin a free block of this (16-byte-rounded) size lives in. */
static int bin_of(u64 sz) {
    if (sz <= 16u * NSMALL) return (int)(sz >> 4) - 1;
    int lg = 63 - __builtin_clzll(sz);              /* 1024 < sz: lg >= 10 */
    int b = NSMALL + (lg - 10);
    return b < NBINS ? b : NBINS - 1;
}

static void bin_insert(block_hdr_t *b) {
    int i = bin_of(b->size);
    block_hdr_t *l = b;
    l->fprev = NULL; l->fnext = s_bin[i];
    if (s_bin[i]) LINKS(s_bin[i])->fprev = b;
    s_bin[i] = b;
    s_binmap[i >> 6] |= 1ull << (i & 63);
}

static void bin_remove(block_hdr_t *b) {
    int i = bin_of(b->size);
    block_hdr_t *l = b;
    if (l->fprev) LINKS(l->fprev)->fnext = l->fnext; else s_bin[i] = l->fnext;
    if (l->fnext) LINKS(l->fnext)->fprev = l->fprev;
    if (!s_bin[i]) s_binmap[i >> 6] &= ~(1ull << (i & 63));
}

/* The first non-empty bin at or above i, or -1. */
static int bin_next(int i) {
    for (int w = i >> 6; w < (int)(sizeof s_binmap / sizeof s_binmap[0]); w++) {
        u64 m = s_binmap[w];
        if (w == i >> 6) m &= ~0ull << (i & 63);
        if (m) return w * 64 + __builtin_ctzll(m);
    }
    return -1;
}

void kheap_init(void *base, size_t size) {
    for (int i = 0; i < NBINS; i++) s_bin[i] = NULL;
    s_quar_head = s_quar_n = 0;
    for (unsigned i = 0; i < sizeof s_binmap / sizeof s_binmap[0]; i++) s_binmap[i] = 0;
    heap_head = (block_hdr_t *)base;
    heap_head->magic = HEAP_MAGIC;
    heap_head->size  = size - HDR_SIZE;
    heap_head->free  = 1;
    heap_head->next  = heap_head->prev = NULL;
    s_heap_lo = (u8 *)base; s_heap_hi = (u8 *)base + size;
    s_heap_size = size;
    s_used = 0; s_peak = 0; s_free = (u32)heap_head->size;
    bin_insert(heap_head);
}

size_t kheap_size(void) { return s_heap_size; }

void *kmalloc(size_t sz) {
    if (!sz || sz > s_heap_size) return NULL;          /* also stops rounding wrap */
    sz = (sz + 15) & ~(size_t)15;
    u64 fl = irq_save();
    block_hdr_t *b = NULL;
    int i = bin_of(sz);
    if (i >= NSMALL) {                                  /* sizes vary inside the bin: first fit */
        for (block_hdr_t *c = s_bin[i]; c; c = LINKS(c)->fnext)
            if (c->size >= sz) { b = c; break; }
        i++;
    }
    if (!b) {                                           /* exact bin, or any block of a bigger class */
        int j = i < NBINS ? bin_next(i) : -1;
        if (j >= 0) b = s_bin[j];
    }
    if (!b && s_quar_n) {                              /* held back by the quarantine: let it go */
        irq_restore(fl);
        kheap_drain();
        return kmalloc(sz);
    }
    if (!b) { irq_restore(fl); return NULL; }
    bin_remove(b);
    if (b->size >= sz + MIN_SPLIT) {
        block_hdr_t *nb = (block_hdr_t *)((u8 *)b + HDR_SIZE + sz);
        nb->magic = HEAP_MAGIC; nb->size = b->size - sz - HDR_SIZE; nb->free = 1;
        nb->next = b->next; nb->prev = b;
        if (b->next) b->next->prev = nb;
        b->next = nb; b->size = sz;
        s_free -= (u32)HDR_SIZE;                        /* new header came out of free space */
        bin_insert(nb);
    }
    b->free = 0;
    s_used += (u32)b->size; s_free -= (u32)b->size;
    if (s_used > s_peak) s_peak = s_used;
    irq_restore(fl);
    return (u8 *)b + HDR_SIZE;
}

/* ── Quarantine ─────────────────────────────────────────────────────────
 * A freed block waits behind the last QUAR_N others before it can be handed out
 * again (free == 2 meanwhile: counted as free, not in a bin, never merged). Code
 * that writes through a pointer after freeing it then lands in memory nobody
 * owns, instead of in the next owner's object: the bins reuse a freed block at
 * once, and such writes corrupted TLS state, page image lists and script objects.
 * With CAREOS_HEAPCHECK the freed payload is filled with a pattern, checked on
 * release, and a write is reported with the code that freed the block. */

#ifdef CAREOS_HEAPCHECK
static void poison(block_hdr_t *b, void *freer) {
    u8 *p = (u8 *)b + HDR_SIZE;
    *(void **)p = freer;
    for (u64 i = 8; i < b->size; i++) p[i] = 0xDB;
}
static void check_poison(block_hdr_t *b) {
    u8 *p = (u8 *)b + HDR_SIZE;
    for (u64 i = 8; i < b->size; i++) {
        if (p[i] == 0xDB) continue;
        char m[256];
        u64 last = i, cnt = 0;
        for (u64 k = i; k < b->size; k++) if (p[k] != 0xDB) { last = k; cnt++; }
        ksprintf(m, "[heap] USE AFTER FREE: block %p size %u written at +%u..+%u (%u bytes) (freed by %p):",
                 (void *)p, (u32)b->size, (u32)i, (u32)last, (u32)cnt, *(void **)p);
        serial_write(m);
        static const char hx[] = "0123456789abcdef";
        char d[3 * 48 + 2]; u32 o = 0;
        for (u64 k = i; k < b->size && k < i + 48; k++) { d[o++] = ' '; d[o++] = hx[p[k] >> 4]; d[o++] = hx[p[k] & 15]; }
        d[o++] = '\n'; d[o] = 0;
        serial_write(d);
        return;
    }
}
#endif

/* Give every quarantined block back (also when an allocation would fail). */
void kheap_drain(void) {
    u64 fl = irq_save();
    while (s_quar_n) {
        block_hdr_t *o = s_quar[s_quar_head];
        s_quar_head = (s_quar_head + 1) % QUAR_N; s_quar_n--;
        release(o);
    }
    irq_restore(fl);
}

void kfree(void *ptr) {
    if (!ptr) return;
    u8 *p = (u8 *)ptr;
    if (p < s_heap_lo + HDR_SIZE || p >= s_heap_hi) {
        serial_write("[heap] WARN: kfree of pointer outside the heap ignored\n");
        return;
    }
    u64 fl = irq_save();
    block_hdr_t *b = (block_hdr_t *)(p - HDR_SIZE);
    if (b->magic != HEAP_MAGIC || b->free) {
        irq_restore(fl);
        serial_write("[heap] WARN: bad or double kfree ignored\n");
        return;
    }
    s_used -= (u32)b->size; s_free += (u32)b->size;
    if (b->size > QUAR_MAX_SIZE) { release(b); irq_restore(fl); return; }
    b->free = 2;
#ifdef CAREOS_HEAPCHECK
    poison(b, __builtin_return_address(0));
#endif
    if (s_quar_n == QUAR_N) {                          /* the oldest goes back to the bins */
        block_hdr_t *o = s_quar[s_quar_head];
        s_quar_head = (s_quar_head + 1) % QUAR_N; s_quar_n--;
        release(o);
    }
    s_quar[(s_quar_head + s_quar_n) % QUAR_N] = b; s_quar_n++;
    irq_restore(fl);
}

/* Into the bins, merged with free neighbours (interrupts already off). */
static void release(block_hdr_t *b) {
#ifdef CAREOS_HEAPCHECK
    if (b->free == 2) check_poison(b);
#endif
    b->free = 1;
    if (b->next && b->next->free == 1) {               /* absorb the next block */
        block_hdr_t *n = b->next;
        bin_remove(n);
        b->size += HDR_SIZE + n->size;
        b->next = n->next;
        if (b->next) b->next->prev = b;
        n->magic = 0;                                   /* stale pointers to n now fail */
        s_free += (u32)HDR_SIZE;
    }
    if (b->prev && b->prev->free == 1) {               /* merge into the previous block */
        block_hdr_t *pv = b->prev;
        bin_remove(pv);
        pv->size += HDR_SIZE + b->size;
        pv->next = b->next;
        if (b->next) b->next->prev = pv;
        b->magic = 0;
        s_free += (u32)HDR_SIZE;
        b = pv;
    }
    bin_insert(b);
}

u32 kmem_used(void)       { return s_used; }
u32 kmem_free_bytes(void) { return s_free; }
u32 kmem_peak(void)       { return s_peak; }

/* The biggest free block: it is in the highest non-empty bin. */
u32 kmem_largest_free(void) {
    u32 m = 0;
    u64 fl = irq_save();
    for (int i = NBINS - 1; i >= 0; i--) {
        if (!s_bin[i]) continue;
        for (block_hdr_t *c = s_bin[i]; c; c = LINKS(c)->fnext)
            if (c->size > m) m = (u32)c->size;
        break;
    }
    irq_restore(fl);
    return m;
}
