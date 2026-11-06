#include "care.h"
care_size care_strlen(const char *s) { care_size n = 0; while (s[n]) n++; return n; }
long care_puts(const char *s) { return care_write(1, s, care_strlen(s)); }
void care_print_int(long n) {
    char b[24]; unsigned i = sizeof b;
    unsigned long v = n < 0 ? 0UL - (unsigned long)n : (unsigned long)n;
    do { b[--i] = '0' + v % 10; v /= 10; } while (v);
    if (n < 0) b[--i] = '-';
    care_write(1, b + i, sizeof b - i);
}
/* Small per-process arena in private BSS. Reset frees all allocations. */
static unsigned char arena[65536] __attribute__((aligned(16)));
static care_size used;
void *care_alloc(care_size n) {
    if (!n || n > sizeof arena - used) return (void *)0;
    care_size rounded = (n + 15) & ~15UL;
    if (rounded > sizeof arena - used) return (void *)0;
    void *p = arena + used; used += rounded; return p;
}
void care_alloc_reset(void) { used = 0; }
