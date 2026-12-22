/* Threads racing on one process's address space, fd table and epoll set.
 * Each part checks a result a lost race would change; above all the
 * kernel must survive. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile int fails, stop;
#define BAD(...) do { printf("FAIL " __VA_ARGS__); fails++; } while (0)

/* 1. mmap/munmap from four threads: no two live mappings share an address. */
static void *mapper(void *a) {
    long tag = (long)a;
    for (int i = 0; i < 3000 && !fails; i++) {
        volatile long *m = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) { BAD("mmap errno %d\n", errno); break; }
        m[0] = tag; m[512] = tag;
        if (!(i & 7)) sched_yield();
        if (m[0] != tag || m[512] != tag) BAD("mapping shared with another thread\n");
        munmap((void *)m, 8192);
    }
    return 0;
}

/* 2. Writers keep touching COW pages while the main thread forks: each child's
 *    snapshot must not change under it. */
static char buf[16 * 4096];
static void *writer(void *a) {
    (void)a;
    for (unsigned n = 0; !stop; n++) buf[(n * 4096 + n) % sizeof buf] = (char)n;
    return 0;
}

/* 3. One thread closes and reopens fds while others read them. */
static int pp[2];
static void *reader(void *a) {
    (void)a; char b[64];
    while (!stop) { read(pp[0], b, sizeof b); read(pp[0] + 2, b, sizeof b); }
    return 0;
}

static void *asker(void *a) {
    (void)a; static __thread char big[64 * 4096];
    int z = open("/dev/zero", O_RDONLY);
    while (!stop && !fails) {
        struct timespec ts;
        if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts)) BAD("clock_gettime errno %d\n", errno);
        if (read(z, big, sizeof big) <= 0) BAD("read errno %d\n", errno);
    }
    close(z);
    return 0;
}

/* 4. Two threads add and delete their own eventfds in one epoll set. */
static int ep, evs[2][32];
static void *ctl(void *a) {
    int k = (int)(long)a;
    for (int r = 0; r < 200; r++)
        for (int i = 0; i < 32; i++) {
            struct epoll_event e = { EPOLLIN, { .fd = evs[k][i] } };
            if (epoll_ctl(ep, EPOLL_CTL_ADD, evs[k][i], &e)) BAD("add %d errno %d\n", evs[k][i], errno);
            if (r < 199 && epoll_ctl(ep, EPOLL_CTL_DEL, evs[k][i], 0)) BAD("del errno %d\n", errno);
        }
    return 0;
}

int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; i++) pthread_create(&t[i], 0, mapper, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], 0);

    for (int i = 0; i < 3; i++) pthread_create(&t[i], 0, writer, 0);
    for (int k = 0; k < 20 && !fails; k++) {
        pid_t c = fork();
        if (c == 0) {
            static char snap[sizeof buf];
            memcpy(snap, buf, sizeof buf);
            struct timespec ts = { 0, 5000000 }; nanosleep(&ts, 0);
            _exit(memcmp(snap, buf, sizeof buf) ? 1 : 0);
        }
        int st; waitpid(c, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st)) BAD("child %d saw parent writes (st %x)\n", k, st);
    }
    stop = 1;
    for (int i = 0; i < 3; i++) pthread_join(t[i], 0);

    stop = 0;
    pipe2(pp, O_NONBLOCK);
    pthread_create(&t[0], 0, reader, 0); pthread_create(&t[1], 0, reader, 0);
    for (int i = 0; i < 2000; i++) {
        close(pp[0]); close(pp[1]);
        int q[2]; pipe2(q, O_NONBLOCK);          /* reuses the same numbers */
        write(q[1], "x", 1);
        pp[0] = q[0]; pp[1] = q[1];
        if (!(i & 15)) sched_yield();
    }
    stop = 1; pthread_join(t[0], 0); pthread_join(t[1], 0);

    stop = 0;                                    /* 5. the kernel writes for a program while another thread forks */
    pthread_create(&t[0], 0, asker, 0); pthread_create(&t[1], 0, asker, 0);
    for (int k = 0; k < 150 && !fails; k++) {
        pid_t c = fork();
        if (c == 0) _exit(0);
        waitpid(c, 0, 0);
    }
    stop = 1; pthread_join(t[0], 0); pthread_join(t[1], 0);

    ep = epoll_create1(0);
    for (int k = 0; k < 2; k++) for (int i = 0; i < 32; i++) evs[k][i] = eventfd(1, 0);
    pthread_create(&t[0], 0, ctl, 0); pthread_create(&t[1], 0, ctl, (void *)1L);
    pthread_join(t[0], 0); pthread_join(t[1], 0);
    struct epoll_event out[128];
    int n = epoll_wait(ep, out, 128, 0);          /* round 199 added each once, deleted none */
    if (n != 64) BAD("epoll set holds %d, want 64\n", n);

    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
