/* include/heap_types.h -- kernel heap block header (shared by kernel/heap.c,
 * kernel/libc_shim.c's realloc, and host tests). Needs u64/bool in scope.
 *
 * 48 bytes, so payloads stay 16-byte aligned. next/prev chain every block in
 * address order (coalescing); fnext/fprev chain a free block into its size
 * bin. The free-list links live here, not in the freed payload, so code that
 * writes to memory after freeing it cannot corrupt the allocator's lists. */
#ifndef CAREOS_HEAP_TYPES_H
#define CAREOS_HEAP_TYPES_H

typedef struct block_hdr {
    u32              magic;
    u32              free;
    u64              size;
    struct block_hdr *next;
    struct block_hdr *prev;
    struct block_hdr *fnext;
    struct block_hdr *fprev;
} block_hdr_t;

#define HEAP_MAGIC  0xC4E05AFEu

#endif
