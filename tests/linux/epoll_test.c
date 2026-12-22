/* epoll as event loops use it: edges, one-shots, reused descriptor numbers. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>

static int fails;
static const char *in = "?";
#define CHECK(c) do { if (!(c)) { printf("FAIL %d (%s): %s (errno %d)\n", __LINE__, in, #c, errno); fflush(stdout); fails++; } } while (0)
static struct epoll_event ev[256];
static int ep;
static int add(int fd, unsigned e) { struct epoll_event x = { .events = e, .data.u64 = 0x1234567800000000ull | (unsigned)fd }; return epoll_ctl(ep, EPOLL_CTL_ADD, fd, &x); }
static int mod(int fd, unsigned e) { struct epoll_event x = { .events = e, .data.u64 = (unsigned)fd }; return epoll_ctl(ep, EPOLL_CTL_MOD, fd, &x); }
static int now(void) { return epoll_wait(ep, ev, 256, 0); }
static void pair(int s[2]) { CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, s) == 0); }

static void level(void) {
    int s[2]; char b[8]; pair(s); CHECK(add(s[0], EPOLLIN) == 0 && now() == 0);
    CHECK(add(s[0], EPOLLIN) == -1 && errno == EEXIST);
    write(s[1], "ab", 2); CHECK(now() == 1 && ev[0].events == EPOLLIN && ev[0].data.u64 == (0x1234567800000000ull | (unsigned)s[0]) && now() == 1);
    read(s[0], b, 1); CHECK(now() == 1); read(s[0], b, 1); CHECK(now() == 0);
    CHECK(epoll_ctl(ep, EPOLL_CTL_DEL, s[0], 0) == 0 && epoll_ctl(ep, EPOLL_CTL_DEL, s[0], 0) == -1 && errno == ENOENT);
    close(s[0]); close(s[1]);
}
static void edge(void) {
    int s[2], p[2]; char b[8]; pair(s); CHECK(add(s[0], EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET) == 0);
    CHECK(now() == 1 && ev[0].events == EPOLLOUT && now() == 0 && now() == 0);         /* writable, said once */
    write(s[1], "ab", 2); CHECK(now() == 1 && ev[0].events == (EPOLLIN | EPOLLOUT) && now() == 0);
    read(s[0], b, 1); CHECK(now() == 0);                                    /* the rest is not news */
    write(s[1], "c", 1); CHECK(now() == 1 && (ev[0].events & EPOLLIN) && now() == 0);
    CHECK(mod(s[0], EPOLLIN | EPOLLET) == 0 && now() == 1 && now() == 0);    /* asking anew tells anew */
    CHECK(read(s[0], b, 8) == 2);
    close(s[1]); CHECK(now() == 1 && (ev[0].events & (EPOLLIN | EPOLLHUP)) == (EPOLLIN | EPOLLHUP) && now() == 0); close(s[0]);
    CHECK(pipe2(p, O_NONBLOCK) == 0 && add(p[0], EPOLLIN | EPOLLET) == 0 && add(p[1], EPOLLOUT | EPOLLET) == 0);
    CHECK(now() == 1 && now() == 0); write(p[1], "ab", 2); CHECK(now() == 1 && ev[0].events == EPOLLIN && now() == 0);
    read(p[0], b, 1); CHECK(now() == 0); close(p[0]); close(p[1]);
    int e = eventfd(0, EFD_NONBLOCK); eventfd_t v; CHECK(add(e, EPOLLIN | EPOLLET) == 0 && now() == 0);
    eventfd_write(e, 1); CHECK(now() == 1 && now() == 0); eventfd_write(e, 1); CHECK(now() == 1 && now() == 0);   /* a wake-up fd never read */
    eventfd_read(e, &v); CHECK(v == 2 && now() == 0); close(e);
}
static void oneshot_rearm(void) {
    int s[2]; pair(s); CHECK(add(s[0], EPOLLIN | EPOLLONESHOT) == 0); write(s[1], "x", 1);
    CHECK(now() == 1 && now() == 0); write(s[1], "y", 1); CHECK(now() == 0);
    CHECK(mod(s[0], EPOLLIN | EPOLLONESHOT) == 0 && now() == 1 && now() == 0);
    CHECK(mod(s[0], EPOLLIN | EPOLLET | EPOLLONESHOT) == 0 && now() == 1 && now() == 0); close(s[0]); close(s[1]);
}
static void epoll_fd_reuse(void) {
    int s[2], t[2]; pair(s); CHECK(add(s[0], EPOLLIN | EPOLLOUT) == 0 && now() == 1); int n = s[0]; close(s[0]); close(s[1]);
    pair(t); if (t[0] != n) { CHECK(dup2(t[0], n) == n); }
    CHECK(now() == 0);                                                      /* the number is somebody else's now */
    CHECK(mod(n, EPOLLOUT) == -1 && errno == ENOENT && add(n, EPOLLOUT) == 0 && now() == 1);
    close(t[0]); close(t[1]); close(n); CHECK(now() == 0);
}
static void rdhup(void) {
    int s[2]; pair(s); CHECK(add(s[0], EPOLLIN | EPOLLRDHUP) == 0 && now() == 0); shutdown(s[1], SHUT_WR);
    CHECK(now() == 1 && ev[0].events == (EPOLLIN | EPOLLRDHUP)); close(s[0]); close(s[1]);
}
static void many(void) {
    static int s[200][2]; unsigned char seen[1024] = {0}; char b;
    for (int i = 0; i < 200; i++) { pair(s[i]); CHECK(add(s[i][0], EPOLLIN) == 0); write(s[i][1], "x", 1); }
    int got = 0; for (int k = 0; k < 20 && got < 200; k++) { int n = epoll_wait(ep, ev, 16, 0); CHECK(n == 16); for (int i = 0; i < n; i++) { int fd = (int)(unsigned)ev[i].data.u64; if (!seen[fd]) { seen[fd] = 1; got++; } } }
    CHECK(got == 200);                                                      /* a short list still gets round to everyone */
    for (int i = 0; i < 200; i++) read(s[i][0], &b, 1);
    CHECK(now() == 0); for (int i = 0; i < 200; i++) { close(s[i][0]); close(s[i][1]); }
}
static void *waker(void *a) { usleep(40000); write(*(int *)a, "x", 1); return 0; }
static void blocked(void) {
    int s[2]; pair(s); CHECK(add(s[0], EPOLLIN | EPOLLOUT | EPOLLET) == 0 && now() == 1);
    pthread_t t; pthread_create(&t, 0, waker, &s[1]);
    CHECK(epoll_wait(ep, ev, 4, 2000) == 1 && (ev[0].events & EPOLLIN));
    pthread_join(t, 0); close(s[0]); close(s[1]);
}
/* An epoll set inside another, as Electron and libuv have it: ready when something in it is. */
static void inside(void) {
    int s[2], in2 = epoll_create1(0); pair(s); char b;
    struct epoll_event e = { EPOLLIN, { .u64 = 7 } }, got;
    CHECK(epoll_ctl(in2, EPOLL_CTL_ADD, s[0], &e) == 0 && add(in2, EPOLLIN) == 0 && now() == 0);
    struct pollfd p = { in2, POLLIN, 0 }; CHECK(poll(&p, 1, 0) == 0);
    write(s[1], "x", 1);
    CHECK(now() == 1 && ev[0].events == EPOLLIN && now() == 1 && poll(&p, 1, 0) == 1 && p.revents == POLLIN);      /* looking takes nothing away */
    CHECK(epoll_wait(in2, &got, 1, 0) == 1 && got.data.u64 == 7 && read(s[0], &b, 1) == 1 && now() == 0);
    pthread_t t; pthread_create(&t, 0, waker, &s[1]);
    struct timespec a, z; clock_gettime(CLOCK_MONOTONIC, &a);
    CHECK(epoll_wait(ep, ev, 4, 2000) == 1); clock_gettime(CLOCK_MONOTONIC, &z);
    CHECK((z.tv_sec - a.tv_sec) * 1000 + (z.tv_nsec - a.tv_nsec) / 1000000 < 500); pthread_join(t, 0);
    e.events = EPOLLIN | EPOLLET; CHECK(epoll_ctl(in2, EPOLL_CTL_MOD, s[0], &e) == 0 && now() == 1);
    CHECK(epoll_wait(in2, &got, 1, 0) == 1 && now() == 0); write(s[1], "y", 1); CHECK(now() == 1);                 /* an edge in there counts once */
    CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, ep, &e) == -1 && errno == EINVAL);
    close(in2); CHECK(now() == 0); close(s[0]); close(s[1]);
}
/* Sets that hold each other are refused, and many that could be looked through in endless ways cost little. */
static void rings(void) {
    static int s[5][25]; int a = epoll_create1(0), b = epoll_create1(0), d = dup(a); struct epoll_event e = { EPOLLIN, { .u64 = 1 } };
    CHECK(epoll_ctl(a, EPOLL_CTL_ADD, b, &e) == 0 && epoll_ctl(b, EPOLL_CTL_ADD, a, &e) == -1 && errno == ELOOP);
    CHECK(epoll_ctl(a, EPOLL_CTL_ADD, d, &e) == -1 && errno == EINVAL); close(a); close(b); close(d);
    struct timespec t, z; clock_gettime(CLOCK_MONOTONIC, &t);
    for (int l = 0; l < 5; l++) for (int i = 0; i < 25; i++) { s[l][i] = epoll_create1(0); if (l) for (int k = 0; k < 25; k++) epoll_ctl(s[l][i], EPOLL_CTL_ADD, s[l - 1][k], &e); }
    for (int i = 0; i < 25; i++) add(s[4][i], EPOLLIN);
    CHECK(now() == 0); clock_gettime(CLOCK_MONOTONIC, &z);
    CHECK(z.tv_sec - t.tv_sec < 5);
    for (int l = 5; l--; ) for (int i = 0; i < 25; i++) close(s[l][i]);
}
int main(void) {
    struct rlimit r = { 1024, 1024 }; setrlimit(RLIMIT_NOFILE, &r);
    ep = epoll_create1(0); CHECK(ep >= 0);
#define RUN(f) do { in = #f; f(); CHECK(now() == 0); } while (0)
    RUN(level); RUN(edge); RUN(oneshot_rearm); RUN(epoll_fd_reuse); RUN(rdhup); RUN(many); RUN(blocked); RUN(inside); RUN(rings);
    printf(fails ? "epoll_test: %d failed\n" : "epoll_test: ok\n", fails);
    return fails != 0;
}
