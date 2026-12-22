/* The clock moves in small steps and never back, and nothing that waits comes back early. */
#define _GNU_SOURCE
#include <stdio.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <sys/auxv.h>
#include <sys/wait.h>
#include <string.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fails++; } } while (0)
static long long at(clockid_t c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static long long now(void) { return at(CLOCK_MONOTONIC); }
static void burn(int us) { long long e = now() + us * 1000LL; while (now() < e) ; }
static long long asked(clockid_t c) { struct timespec t; syscall(SYS_clock_gettime, c, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
/* The time without a call into the kernel (the vDSO): the same time, and quick. */
static void vdso(const char *who) {
    static const clockid_t clk[] = { CLOCK_MONOTONIC, CLOCK_REALTIME, CLOCK_BOOTTIME, CLOCK_MONOTONIC_COARSE };
    for (int k = 0; k < 4; k++) {
        long long far = 0;
        for (int i = 0; i < 20000; i++) {
            long long a = asked(clk[k]), b = at(clk[k]), c = asked(clk[k]);
            if (a > b || b > c) { printf("FAIL %s clock %d: %lld is not from %lld to %lld\n", who, clk[k], b, a, c); fails++; break; }
            if (c - a > far) far = c - a;
        }
    }
    long long a = now(), n = 1000000; for (int i = 0; i < n; i++) (void)now();
    a = now() - a; printf("%s: %lld ns to ask the time\n", who, a / n); CHECK(a / n < 150);
}
int main(void) {
    const char *lib = (const char *)getauxval(AT_SYSINFO_EHDR); CHECK(lib && !memcmp(lib, "\177ELF", 4));
    vdso("a program");
    fflush(stdout); if (!fork()) { fails = 0; vdso("its child"); fflush(stdout); _exit(fails); } int st = -1; wait(&st); CHECK(st == 0);
    long long t0 = now(), was = t0, big = 0; int steps = 0;
    while (was - t0 < 300000000) { long long n = now(); if (n < was) { printf("FAIL back by %lld\n", was - n); fails++; break; } if (n - was > big) big = n - was; steps += n != was; was = n; }
    printf("%d steps, the largest %lld us\n", steps, big / 1000); CHECK(steps > 3000);
    long long off = at(CLOCK_REALTIME) - now(); usleep(50000); long long off2 = at(CLOCK_REALTIME) - now(); CHECK(off2 - off < 3000000 && off - off2 < 3000000);
    struct timeval tv; gettimeofday(&tv, 0); long long d = at(CLOCK_REALTIME) - (tv.tv_sec * 1000000000LL + tv.tv_usec * 1000LL); CHECK(d >= 0 && d < 5000000);
    long long low[5] = { 1 << 30, 1 << 30, 1 << 30, 1 << 30, 1 << 30 };
    int tf = timerfd_create(CLOCK_MONOTONIC, 0), ep = epoll_create1(0);
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; pthread_condattr_t ca; pthread_cond_t cv;
    pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&cv, &ca);
    for (int i = 0; i < 12; i++) {
        long long a, t; burn(i * 370);
#define TOOK(k, what) a = now(); what; t = now() - a; if (t < low[k]) low[k] = t
        struct timespec ten = { 0, 10000000 }; unsigned long long x; struct epoll_event ev;
        TOOK(0, nanosleep(&ten, 0)); burn(170);
        TOOK(1, poll(0, 0, 10)); burn(170);
        TOOK(2, epoll_wait(ep, &ev, 1, 10)); burn(170);
        struct itimerspec it = { { 0, 0 }, ten };
        TOOK(3, timerfd_settime(tf, 0, &it, 0); CHECK(read(tf, &x, 8) == 8)); burn(170);
        long long e = now() + 10000000; struct timespec until = { e / 1000000000, e % 1000000000 };
        pthread_mutex_lock(&m); TOOK(4, CHECK(pthread_cond_timedwait(&cv, &m, &until) == ETIMEDOUT)); pthread_mutex_unlock(&m);
    }
    for (int k = 0; k < 5; k++) if (low[k] < 9990000) { printf("FAIL wait %d of 10 ms took %lld us\n", k, low[k] / 1000); fails++; }
    struct sched_param sp = { 7 }; CHECK(!sched_getparam(0, &sp) && sp.sched_priority == 0);
    CHECK(syscall(SYS_ioprio_get, 1, 0) >= 0);
    struct timespec r; CHECK(!clock_getres(CLOCK_MONOTONIC, &r) && r.tv_sec == 0 && r.tv_nsec <= 1000);
    puts(fails ? "clock_test: bad" : "clock_test: ok");
    return fails != 0;
}
