/* tests/host/test_pageref.c -- frame reference counts (kernel/pageref.c). */
#include <stdio.h>
#include <stdlib.h>
#include "pageref.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* Stubs for what pageref.c uses from the kernel. */
int stub_freed, stub_logged;
void pmm_free_frame(uint32_t f) { (void)f; stub_freed++; }
void *kmalloc(uint64_t n) { return calloc(1, n); }
void serial_write(const char *s) { (void)s; stub_logged++; }

int main(void) {
    CHECK(page_ref_init());
    uint32_t f = 1234;
    CHECK(page_ref_count(f) == 0);
    page_ref_get(f); page_ref_get(f);     CHECK(page_ref_count(f) == 2);
    CHECK(page_ref_put(f) == 1);          CHECK(stub_freed == 0);
    CHECK(page_ref_put(f) == 0);          CHECK(stub_freed == 1);
    CHECK(page_ref_put(f) == 0);          CHECK(stub_freed == 1 && stub_logged == 1);   /* underflow: ignored, logged */
    CHECK(page_ref_count(PAGEREF_FRAMES + 5) == 0);                                     /* out of range */
    page_ref_get(PAGEREF_FRAMES + 5);     CHECK(page_ref_put(PAGEREF_FRAMES + 5) == 0); /* untracked: freed */
    CHECK(stub_freed == 2);
    printf("test_pageref: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
