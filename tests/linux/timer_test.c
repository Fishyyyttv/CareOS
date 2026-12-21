/* timerfd, alarm and setitimer. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("  FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
static long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static struct itimerspec ms(long first, long every) { struct itimerspec s = { { every / 1000, every % 1000 * 1000000 }, { first / 1000, first % 1000 * 1000000 } }; return s; }
static volatile int hits; static void on(int s) { (void)s; hits++; }
int main(void) {
    uint64_t v; int t = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC); CHECK(t >= 0);
    CHECK(read(t, &v, 8) == -1 && errno == EAGAIN);
    struct itimerspec s = ms(50, 0), g; CHECK(timerfd_settime(t, 0, &s, 0) == 0 && timerfd_gettime(t, &g) == 0 && g.it_value.tv_nsec > 0);
    CHECK(read(t, &v, 8) == -1 && errno == EAGAIN);
    long t0 = now(); struct pollfd p = { t, POLLIN, 0 }; CHECK(poll(&p, 1, 1000) == 1); long d = now() - t0; CHECK(d >= 40 && d <= 200);
    CHECK(read(t, &v, 8) == 8 && v == 1 && read(t, &v, 8) == -1 && timerfd_gettime(t, &g) == 0 && !g.it_value.tv_sec && !g.it_value.tv_nsec);
    s = ms(25, 25); CHECK(timerfd_settime(t, 0, &s, 0) == 0); usleep(110000); CHECK(read(t, &v, 8) == 8 && v >= 3 && v <= 12);
    int e = epoll_create1(0); struct epoll_event ev = { .events = EPOLLIN | EPOLLET }, got; CHECK(epoll_ctl(e, EPOLL_CTL_ADD, t, &ev) == 0);
    for (int i = 0; i < 3; i++) CHECK(epoll_wait(e, &got, 1, 1000) == 1 && read(t, &v, 8) == 8);
    s = ms(0, 0); CHECK(timerfd_settime(t, 0, &s, &g) == 0 && g.it_interval.tv_nsec == 25000000); read(t, &v, 8); CHECK(poll(&p, 1, 60) == 0);
    struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n); s = ms(0, 0); s.it_value = n; s.it_value.tv_nsec += 40000000; if (s.it_value.tv_nsec >= 1000000000) { s.it_value.tv_sec++; s.it_value.tv_nsec -= 1000000000; }
    CHECK(timerfd_settime(t, TFD_TIMER_ABSTIME, &s, 0) == 0); t0 = now(); CHECK(poll(&p, 1, 1000) == 1); d = now() - t0; CHECK(d >= 25 && d <= 200);
    CHECK(write(t, &v, 8) == -1 && errno == EINVAL && timerfd_create(99, 0) == -1 && errno == EINVAL && timerfd_settime(0, 0, &s, 0) == -1);
    int b = timerfd_create(CLOCK_REALTIME, 0); s = ms(30, 0); timerfd_settime(b, 0, &s, 0); t0 = now(); CHECK(read(b, &v, 8) == 8 && now() - t0 >= 20); close(b); close(t);
    signal(SIGALRM, on); CHECK(alarm(1) == 0); t0 = now(); pause(); d = now() - t0; CHECK(hits == 1 && d >= 900 && d < 1300);
    CHECK(alarm(5) == 0 && alarm(0) == 5); hits = 0;
    struct itimerval i = { { 0, 30000 }, { 0, 30000 } }, o; CHECK(setitimer(ITIMER_REAL, &i, 0) == 0);
    t0 = now(); while (hits < 3 && now() - t0 < 1000) { } CHECK(hits >= 3);                  /* a program that only computes is interrupted too */
    i.it_value.tv_usec = i.it_interval.tv_usec = 0; CHECK(getitimer(ITIMER_REAL, &o) == 0 && o.it_interval.tv_usec == 30000 && setitimer(ITIMER_REAL, &i, 0) == 0);
    hits = 0; usleep(80000); CHECK(hits == 0);
    printf(fails ? "timer_test: %d failed\n" : "timer_test: ok\n", fails);
    return fails != 0;
}
