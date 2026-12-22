/* Memory runs out: the biggest helper process ends, not the program that asked
 * next, nor a small one (lx_oom in kernel/linux/lx_proc.c). Run by qa/linux/desk/oom.txt. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)
static long mem(const char *key) {
    char l[128]; long v = -1; FILE *f = fopen("/proc/meminfo", "r");
    while (f && fgets(l, sizeof l, f)) if (!strncmp(l, key, strlen(key))) v = atol(l + strlen(key));
    if (f) fclose(f);
    return v * 1024;
}
static void take(long n) {
    char *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) _exit(3);
    for (long i = 0; i < n; i += 4096) p[i] = 1;
}
#define MB (1024L * 1024)
int main(void) {
    int up[2], st; char c;
    CHECK(mem("MemAvailable:") <= mem("MemFree:") + mem("Cached:") - 256 * MB);    /* CareOS's reserve is not ours */
    long room = mem("MemFree:") + mem("Cached:") - 256 * MB;
    CHECK(!pipe(up));
    pid_t small = fork(); if (!small) { take(4 * MB); for (;;) pause(); }
    pid_t hog = fork(); if (!hog) { take(room - 100 * MB); if (write(up[1], "x", 1) != 1) _exit(4); for (;;) pause(); }
    CHECK(read(up[0], &c, 1) == 1);
    printf("[oom] full\n"); fflush(stdout);
    take(300 * MB);                                                                /* more than is left */
    CHECK(waitpid(hog, &st, 0) == hog && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
    CHECK(waitpid(small, &st, WNOHANG) == 0);
    /* One that never stops asking is ended itself. */
    hog = fork(); if (!hog) { take(8192 * MB); _exit(5); }
    CHECK(waitpid(hog, &st, 0) == hog && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL);
    CHECK(waitpid(small, &st, WNOHANG) == 0);
    kill(small, SIGKILL); waitpid(small, &st, 0);
    puts(fails ? "[oom] bad" : "[oom] good");
    return fails != 0;
}
