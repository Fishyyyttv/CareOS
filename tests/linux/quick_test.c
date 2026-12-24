/* Calls answered on the processor they come from (kernel/linux/lx_quick.c): the same answers, no wake lost. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fails++; } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static long fx(void *a, int op, unsigned v, const struct timespec *t, void *b, unsigned c) { return syscall(SYS_futex, a, op, v, t, b, c); }
typedef struct { atomic_uint a, b; atomic_long lost; } pair_t;
static int priv; static long rounds = 20000;
/* Sleeps until *w is no longer v. Half a second without a wake although it changed: the wake was lost. */
static void until(pair_t *p, atomic_uint *w, unsigned v) {
    struct timespec t = { 0, 500000000 };
    while (*w == v) if (fx(w, FUTEX_WAIT | priv, v, &t, 0, 0) && errno == ETIMEDOUT && *w != v) p->lost++;
}
static void spin(unsigned n) { while (n--) __asm__ volatile ("pause"); }
static void side(pair_t *p, int first, unsigned seed) {
    atomic_uint *mine = first ? &p->a : &p->b, *other = first ? &p->b : &p->a;
    for (long i = 0; i < rounds && !p->lost; i++) {
        if (!first) until(p, other, (unsigned)i);
        spin(rand_r(&seed) % 200);
        (*mine)++; fx(mine, FUTEX_WAKE | priv, 1, 0, 0, 0);
        if (first) until(p, other, (unsigned)i);
    }
}
static void *second(void *p) { side(p, 0, 7); return 0; }
static atomic_uint word, cond, lock2; static atomic_int up; static volatile int go;
static void *none(void *a) { while (!go) ; for (int i = 0; i < 50000; i++) if (fx(&word, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0)) fails++; return a; }
static void *moved(void *a) { up++; return (void *)fx(&cond, FUTEX_WAIT_PRIVATE, 0, 0, 0, 0); }

int main(void) {
    setvbuf(stdout, 0, _IOLBF, 0);
    errno = 0; CHECK(fx(&word, FUTEX_WAIT_PRIVATE, 5, 0, 0, 0) == -1 && errno == EAGAIN);
    errno = 0; CHECK(fx(&word, FUTEX_WAIT_BITSET_PRIVATE, 5, 0, 0, 0) == -1 && errno == EINVAL);
    errno = 0; CHECK(fx(&word, FUTEX_WAKE_BITSET_PRIVATE, 5, 0, 0, 0) == -1 && errno == EINVAL);
    errno = 0; CHECK(fx((char *)&word + 1, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0) == -1 && errno == EINVAL);
    errno = 0; CHECK(fx((void *)0x10000, FUTEX_WAIT_PRIVATE, 5, 0, 0, 0) == -1 && errno == EFAULT);
    errno = 0; CHECK(fx((void *)0xffff800000000000ul, FUTEX_WAIT_PRIVATE, 5, 0, 0, 0) == -1 && errno == EFAULT);
    CHECK(fx(&word, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0) == 0 && sched_yield() == 0);
    atomic_uint *fresh = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);      /* not there yet */
    errno = 0; CHECK(fx(fresh, FUTEX_WAIT_PRIVATE, 5, 0, 0, 0) == -1 && errno == EAGAIN);

    pthread_t th[6]; static pair_t p; double t = now();
    priv = FUTEX_PRIVATE_FLAG; pthread_create(th, 0, second, &p); side(&p, 1, 3); pthread_join(th[0], 0);
    CHECK(!p.lost); printf("threads, to and fro: %.1f us\n", (now() - t) * 1e6 / rounds);
    /* two processes, the same memory at two addresses */
    int fd = memfd_create("f", 0); CHECK(!ftruncate(fd, 4096));
    pair_t *q = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0), *r = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    priv = 0; t = now(); pid_t c = fork(); if (!c) { side(r, 0, 5); _exit(0); } side(q, 1, 9); waitpid(c, 0, 0);
    CHECK(!q->lost); printf("processes, to and fro: %.1f us\n", (now() - t) * 1e6 / rounds);

    /* waiters moved to another word are found there */
    for (int k = 0; k < 200; k++) {
        up = 0; for (int i = 0; i < 4; i++) pthread_create(th + i, 0, moved, 0);
        while (up < 4) sched_yield();
        long n = 0; double e = now() + 3; while (n < 4 && now() < e) { n += fx(&cond, FUTEX_CMP_REQUEUE_PRIVATE, 0, (void *)4, &lock2, 0); }
        CHECK(n == 4); long w = 0; while (w < 4 && now() < e) { long g = fx(&lock2, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0); CHECK(g == 1); w += g; if (g != 1) break; }
        CHECK(fx(&lock2, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0) == 0);
        if (fails) return 1;
        for (int i = 0; i < 4; i++) pthread_join(th[i], 0);
    }
    /* an ended wait leaves nothing behind */
    struct timespec ms = { 0, 1000000 };
    for (int i = 0; i < 20; i++) fx(&word, FUTEX_WAIT_PRIVATE, 0, &ms, 0, 0);
    CHECK(fx(&word, FUTEX_WAKE_PRIVATE, 9, 0, 0, 0) == 0);

    /* "nobody waits" is said by every processor by itself */
    int cpus = sysconf(_SC_NPROCESSORS_ONLN); double one = 1e9, three = 1e9;
    for (int k = 0; k < 3; k++) {
        go = 1; t = now(); none(0); double d = now() - t; if (d < one) one = d;
        go = 0; for (int i = 0; i < 3; i++) pthread_create(th + i, 0, none, 0);
        usleep(20000); t = now(); go = 1; for (int i = 0; i < 3; i++) pthread_join(th[i], 0); d = now() - t; if (d < three) three = d;
    }
    printf("a wake for nobody: %.2f us; three at once %.2f us each\n", one * 20, three * 20);
    CHECK(cpus < 3 || three < one * 2);
    printf("quick: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
