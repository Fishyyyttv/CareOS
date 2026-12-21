/* Pipes, poll, epoll, eventfd and sleeps. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <poll.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/select.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)
static long ms(struct timespec a, struct timespec b) { return (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000; }

int main(void) {
    int p[2]; char b[8];
    CHECK(pipe(p) == 0);
    fflush(stdout);
    if (!fork()) { close(p[0]); write(p[1], "hello", 5); _exit(0); }
    close(p[1]);
    CHECK(read(p[0], b, 8) == 5 && !memcmp(b, "hello", 5));
    CHECK(read(p[0], b, 8) == 0);                                    /* EOF: no writers left */
    close(p[0]); wait(0);

    CHECK(pipe(p) == 0); close(p[0]); signal(SIGPIPE, SIG_IGN);
    CHECK(write(p[1], "x", 1) == -1 && errno == EPIPE);
    close(p[1]);

    struct timespec t0, t1;
    CHECK(pipe(p) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct pollfd f = { p[0], POLLIN, 0 };
    CHECK(poll(&f, 1, 100) == 0);                                    /* timeout */
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(ms(t0, t1) >= 100 && ms(t0, t1) < 400);
    write(p[1], "y", 1);
    CHECK(poll(&f, 1, 100) == 1 && (f.revents & POLLIN));
    fd_set rs; FD_ZERO(&rs); FD_SET(p[0], &rs);
    struct timeval tv = { 0, 0 };
    CHECK(select(p[0] + 1, &rs, 0, 0, &tv) == 1 && FD_ISSET(p[0], &rs));
    close(p[0]); close(p[1]);

    int ep = epoll_create1(0), ev = eventfd(0, 0);
    CHECK(ep >= 0 && ev >= 0);
    struct epoll_event e = { .events = EPOLLIN, .data.fd = ev };
    CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e) == 0);
    fflush(stdout);
    if (!fork()) { usleep(50000); uint64_t one = 1; write(ev, &one, 8); _exit(0); }
    struct epoll_event out;
    CHECK(epoll_wait(ep, &out, 1, 2000) == 1 && out.data.fd == ev);
    uint64_t v = 0;
    CHECK(read(ev, &v, 8) == 8 && v == 1);
    wait(0);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct timespec nap = { 0, 30 * 1000000 };
    CHECK(nanosleep(&nap, 0) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK(ms(t0, t1) >= 30);

    /* 1 MiB through a pipe between two processes */
    CHECK(pipe(p) == 0);
    fflush(stdout);
    pid_t c = fork();
    if (!c) {
        close(p[0]);
        static unsigned char blk[3000];
        uint32_t s = 0;
        for (int sent = 0; sent < 1 << 20; ) {
            int n = (1 << 20) - sent < (int)sizeof blk ? (1 << 20) - sent : (int)sizeof blk;
            for (int i = 0; i < n; i++) { blk[i] = (unsigned char)((sent + i) * 7); s += blk[i]; }
            if (write(p[1], blk, n) != n) _exit(2);
            sent += n;
        }
        _exit(s == 0 ? 3 : 0);
    }
    close(p[1]);
    static unsigned char in[5000];
    uint32_t sum_in = 0, sum_out = 0; long got = 0; int r;
    while ((r = read(p[0], in, sizeof in)) > 0) { for (int i = 0; i < r; i++) sum_in += in[i]; got += r; }
    for (long i = 0; i < 1 << 20; i++) sum_out += (unsigned char)(i * 7);
    int st = 0;
    CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(got == 1 << 20 && sum_in == sum_out);

    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
