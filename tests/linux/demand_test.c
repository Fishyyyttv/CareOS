/* Demand paging: big reservations cost nothing until touched, the stack
 * grows past the old 1 MiB eager part, and the kernel can copy into pages
 * the program never touched. */
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/sysinfo.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static long free_kb(void) { struct sysinfo si; if (sysinfo(&si) != 0) return -1; return (long)(si.freeram / 1024 * si.mem_unit); }

__attribute__((noinline)) static int recurse(int n) {
    volatile char pad[1024];
    pad[0] = (char)n; pad[1023] = (char)n;
    if (n == 0) return 0;
    int r = recurse(n - 1) + 1;
    return r + (pad[0] != (char)n) + (pad[1023] != (char)n);
}

static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
int main(void) {
    /* Address space alone, however much, costs no time (the machine stands still meanwhile). */
    char *wide = mmap(0, 1UL << 40, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    CHECK(wide != MAP_FAILED);
    if (wide != MAP_FAILED) {
        long t = ms(); CHECK(!mprotect(wide, 1UL << 40, PROT_READ)); t = ms() - t;
        if (t > 200) printf("mprotect took %ld ms\n", t);
        CHECK(t <= 200); CHECK(!munmap(wide, 1UL << 40));
    }
    long before = free_kb();
    CHECK(before > 0);
    char *p = mmap(0, 1UL << 30, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    if (p != MAP_FAILED) {
        for (long i = 0; i < (1L << 30); i += 64 << 20) p[i] = 1;
        long used = before - free_kb();
        printf("1 GiB mapping, 16 pages touched: %ld KiB used\n", used);
        CHECK(used < 4096);
        CHECK(p[64 << 20] == 1 && p[4096] == 0);
        munmap(p, 1UL << 30);
    }
    CHECK(recurse(4096) == 4096);
    char *q = malloc(1 << 20);
    CHECK(q && read(0, q + 512 * 1024, 4) == 4 && memcmp(q + 512 * 1024, "abc\n", 4) == 0);
    errno = 0;
    CHECK(write(1, (void *)0x10, 1) == -1 && errno == EFAULT);
    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
