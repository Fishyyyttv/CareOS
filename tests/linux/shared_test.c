/* Memory two processes share: wake-ups (futexes) reach the other process,
 * wherever each has it mapped; shared memory without a file stays shared after
 * fork; and the small calls Firefox makes at start. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
/* Each thread has its own GS base (Firefox's sandboxed libraries address their memory by it). */
static long gs0(void) { long v; __asm__ volatile ("mov %%gs:0, %0" : "=r"(v)); return v; }
static void *gs_thread(void *p) {
    long mine[1] = { 1000 + (long)p }, bad = syscall(SYS_arch_prctl, 0x1001, mine);
    for (int i = 0; i < 300 && !bad; i++) { sched_yield(); if (gs0() != mine[0]) bad = 1; }
    return (void *)bad;
}
static int sem_soon(sem_t *s) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += 3; return sem_timedwait(s, &t); }

int main(void) {
    int fd = memfd_create("shared", 0); CHECK(ftruncate(fd, 8192) == 0);
    char *a = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    sem_t *ping = (sem_t *)(a + 4096), *pong = ping + 1;
    CHECK(sem_init(ping, 1, 0) == 0 && sem_init(pong, 1, 0) == 0);
    pid_t k = fork();
    if (!k) {
        char *b = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 4096);       /* at another address and offset */
        munmap(a, 8192);
        sem_t *pi = (sem_t *)b, *po = pi + 1;
        for (int i = 0; i < 200; i++) { if (sem_soon(pi)) _exit(1); sem_post(po); }
        _exit(0);
    }
    int st, i; struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    for (i = 0; i < 200; i++) { sem_post(ping); if (sem_soon(pong)) break; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(i == 200); CHECK(waitpid(k, &st, 0) == k && st == 0);
    CHECK((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 1500);     /* woken, not found out later */

    volatile int *s = mmap(0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);    /* never touched before the fork */
    k = fork();
    if (!k) { s[0] = 7; s[2048] = 9; syscall(SYS_futex, s, FUTEX_WAKE, 1, 0, 0, 0); _exit(0); }
    struct timespec w = { 3, 0 }; while (s[0] != 7) if (syscall(SYS_futex, s, FUTEX_WAIT, 0, &w, 0, 0) && errno == ETIMEDOUT) break;
    waitpid(k, &st, 0); CHECK(s[0] == 7 && s[2048] == 9 && s[1] == 0);
    k = fork(); if (!k) { volatile int *m = mremap((void *)s, 16384, 32768, MREMAP_MAYMOVE); if (m == MAP_FAILED) _exit(2); m[1] = 5; _exit(m[2048] != 9); }
    waitpid(k, &st, 0); CHECK(st == 0 && s[1] == 5);

    static long g[1] = { 42 }; unsigned long at = 0; pthread_t th[3]; void *bad;
    if (syscall(SYS_arch_prctl, 0x1001, g)) CHECK(!"ARCH_SET_GS");
    else {
        CHECK(syscall(SYS_arch_prctl, 0x1004, &at) == 0 && at == (unsigned long)g && gs0() == 42); CHECK(syscall(SYS_arch_prctl, 0x1001, 1UL << 63) == -1 && errno == EPERM);
        for (long n = 0; n < 3; n++) pthread_create(&th[n], 0, gs_thread, (void *)n);
        for (int n = 0; n < 3; n++) { pthread_join(th[n], &bad); CHECK(!bad); }
        CHECK(gs0() == 42); k = fork(); if (!k) _exit(gs0() == 42 ? 0 : 1);
        waitpid(k, &st, 0); CHECK(st == 0);
    }
    unsigned r, e, v; struct timespec res; struct rusage ru; struct stat q;
    CHECK(getresuid(&r, &e, &v) == 0 && r == getuid() && e == geteuid()); CHECK(getresgid(&r, &e, &v) == 0 && r == getgid());
    CHECK(clock_getres(CLOCK_MONOTONIC, &res) == 0 && res.tv_sec == 0 && res.tv_nsec > 0); CHECK(clock_getres(99, &res) == -1 && errno == EINVAL);
    CHECK(sched_get_priority_min(SCHED_FIFO) == 1 && sched_get_priority_max(SCHED_FIFO) == 99 && sched_get_priority_max(SCHED_OTHER) == 0 && sched_get_priority_max(77) == -1);
    CHECK(getrusage(RUSAGE_SELF, &ru) == 0 && ru.ru_maxrss > 0); CHECK(getrusage(5, &ru) == -1 && errno == EINVAL);
    CHECK(sched_getscheduler(0) == SCHED_OTHER);
    int f = open("/usr/bin/env", O_RDONLY); CHECK(f >= 0 && readahead(f, 0, 65536) == 0); close(f);
    /* the unused half of a 32-bit argument may hold anything */
#define J (0x7ab1UL << 32)
    f = syscall(SYS_memfd_create, "junk", J | 3); CHECK(f >= 0 && syscall(SYS_ftruncate, J | f, 4096) == 0 && syscall(SYS_lseek, J | f, 5, J | 0) == 5 && syscall(SYS_fcntl, J | f, J | F_GETFD) == 1);
    CHECK(syscall(SYS_mmap, 0, 4096, PROT_READ, MAP_SHARED, J | f, 0) != -1); CHECK(syscall(SYS_close, J | f) == 0);
    f = syscall(SYS_openat, J | (unsigned)AT_FDCWD, "/tmp", J | O_RDONLY | O_DIRECTORY, 0); CHECK(f >= 0); close(f);
    CHECK(syscall(SYS_poll, 0, J, J | 1) == 0 && syscall(SYS_clock_gettime, J | 1, &res) == 0 && syscall(SYS_kill, J | getpid(), J) == 0);
    clockid_t cpu; CHECK(pthread_getcpuclockid(pthread_self(), &cpu) == 0 && clock_gettime(cpu, &res) == 0);
    unlink("/tmp/ln_a"); unlink("/tmp/ln_b"); f = open("/tmp/ln_a", O_CREAT | O_RDWR, 0600); CHECK(write(f, "x", 1) == 1); close(f);
    CHECK(link("/tmp/ln_a", "/tmp/ln_b") == 0 && stat("/tmp/ln_a", &q) == 0 && q.st_nlink == 2); CHECK(link("/tmp/ln_a", "/tmp/ln_b") == -1 && errno == EEXIST);
    CHECK(link("/tmp", "/tmp/ln_c") == -1 && errno == EPERM); CHECK(link("/tmp/none", "/tmp/ln_c") == -1 && errno == ENOENT);
    CHECK(unlink("/tmp/ln_a") == 0 && stat("/tmp/ln_b", &q) == 0 && q.st_nlink == 1 && q.st_size == 1); CHECK(unlink("/tmp/ln_b") == 0);
    if (!fails) printf("shared_test: ok\n");
    return fails ? 1 : 0;
}
