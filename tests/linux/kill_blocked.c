/* exit_group while sibling threads are blocked in pipe read, poll and
 * epoll_wait: the kernel must unwind each of them (run in the leak loop). */
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

static int pfd[2], efd, ep;
static void *rd(void *a) { char c; (void)a; read(pfd[0], &c, 1); return 0; }
static void *pl(void *a) { struct pollfd p = { efd, POLLIN, 0 }; (void)a; poll(&p, 1, -1); return 0; }
static void *ew(void *a) { struct epoll_event e; (void)a; epoll_wait(ep, &e, 1, -1); return 0; }

int main(void) {
    if (pipe(pfd) || (efd = eventfd(0, 0)) < 0 || (ep = epoll_create1(0)) < 0) { puts("FAIL setup"); return 1; }
    struct epoll_event e = { EPOLLIN, { .fd = pfd[0] } };
    if (epoll_ctl(ep, EPOLL_CTL_ADD, pfd[0], &e)) { puts("FAIL ctl"); return 1; }
    pthread_t t;
    for (int i = 0; i < 2; i++) {
        if (pthread_create(&t, 0, rd, 0) || pthread_create(&t, 0, pl, 0) || pthread_create(&t, 0, ew, 0)) { puts("FAIL create"); return 1; }
    }
    struct timespec ts = { 0, 100000000 }; nanosleep(&ts, 0);   /* all six are blocked now */
    puts("PASS");
    return 0;                                                   /* exit_group with them blocked */
}
