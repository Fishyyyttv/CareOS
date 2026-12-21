/* Review fixes: fds are ints, brk ignores absurd addresses, and the kernel
 * refuses an mmap it cannot back instead of draining all memory. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); return 1; } } while (0)
int main(void) {
    struct stat st;
    /* Linux reads fd arguments as int: 0x100000001 is fd 1. */
    CHECK(syscall(SYS_newfstatat, 0x100000001L, "", &st, AT_EMPTY_PATH) == 0);
    CHECK(syscall(SYS_fstat, 0x100000001L, &st) == 0);
    /* brk with an address that would wrap: the break stays where it was. */
    long cur = syscall(SYS_brk, 0);
    CHECK(syscall(SYS_brk, 0xFFFFFFFFFFFFF001UL) == cur);
    CHECK(syscall(SYS_brk, 0) == cur);
    char *m = malloc(1 << 20); CHECK(m); memset(m, 1, 1 << 20); free(m);     /* still running */
    /* More memory than the machine can spare: ENOMEM, and the process is fine after. */
    void *huge = mmap(0, 64UL << 30, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(huge == MAP_FAILED && errno == ENOMEM);
    void *ok = mmap(0, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(ok != MAP_FAILED); memset(ok, 2, 1 << 20);
    puts("PASS");
    return 0;
}
