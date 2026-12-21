/* AF_UNIX sockets: pairs, names, descriptor passing, credentials, blocking. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>

static int fails;
static void *volatile BADP = (void *)8;
static const char *in = "?";
#define CHECK(c) do { if (!(c)) { printf("FAIL %d (%s): %s (errno %d)\n", __LINE__, in, #c, errno); fflush(stdout); fails++; } } while (0)
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int nfds_open(void) { int n = 0; for (int i = 0; i < 1024; i++) if (fcntl(i, F_GETFD) >= 0) n++; return n; }
static socklen_t un(struct sockaddr_un *a, const char *path) {
    memset(a, 0, sizeof *a); a->sun_family = AF_UNIX;
    if (path[0] == '@') { memcpy(a->sun_path + 1, path + 1, strlen(path) - 1); return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(path)); }
    strcpy(a->sun_path, path); return sizeof *a;
}
/* One data byte string and n descriptors; the result of sendmsg. */
static ssize_t send_fds(int s, const void *b, size_t len, const int *fd, int n, int flags) {
    union { char b[CMSG_SPACE(16 * sizeof(int))]; struct cmsghdr h; } u; memset(&u, 0, sizeof u);
    struct iovec v = { (void *)b, len };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = u.b, .msg_controllen = CMSG_SPACE((size_t)n * sizeof(int)) };
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN((size_t)n * sizeof(int));
    memcpy(CMSG_DATA(c), fd, (size_t)n * sizeof(int));
    return sendmsg(s, &m, flags);
}
/* room: how many descriptors fit in the control buffer. *got = how many came. */
static ssize_t recv_fds(int s, void *b, size_t len, int *fd, int room, int *got, int *mflags, int flags) {
    union { char b[CMSG_SPACE(16 * sizeof(int))]; struct cmsghdr h; } u; memset(&u, 0, sizeof u);
    struct iovec v = { b, len };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = room ? u.b : 0, .msg_controllen = room ? CMSG_LEN((size_t)room * sizeof(int)) : 0 };
    ssize_t r = recvmsg(s, &m, flags);
    *got = 0;
    if (r >= 0) for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) { *got = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int)); memcpy(fd, CMSG_DATA(c), (size_t)*got * sizeof(int)); }
    if (mflags) *mflags = m.msg_flags;
    return r;
}

static void pair_stream(void) {
    int s[2]; char b[32]; struct stat st;
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s) == 0);
    CHECK(fcntl(s[0], F_GETFD) == FD_CLOEXEC && (fcntl(s[0], F_GETFL) & O_ACCMODE) == O_RDWR);
    CHECK(fstat(s[0], &st) == 0 && S_ISSOCK(st.st_mode));
    CHECK(write(s[0], "abc", 3) == 3 && send(s[0], "def", 3, 0) == 3);
    int q = 0; CHECK(ioctl(s[1], FIONREAD, &q) == 0 && q == 6);
    CHECK(recv(s[1], b, 4, MSG_PEEK) == 4 && !memcmp(b, "abcd", 4));
    CHECK(read(s[1], b, sizeof b) == 6 && !memcmp(b, "abcdef", 6));       /* no boundaries */
    CHECK(write(s[1], "back", 4) == 4 && read(s[0], b, 2) == 2 && read(s[0], b + 2, 9) == 2 && !memcmp(b, "back", 4));
    struct iovec w[3] = { { "one", 3 }, { "", 0 }, { "two", 3 } }, r[2] = { { b, 2 }, { b + 10, 9 } };
    CHECK(writev(s[0], w, 3) == 6 && readv(s[1], r, 2) == 6 && !memcmp(b, "on", 2) && !memcmp(b + 10, "etwo", 4));
    CHECK(recv(s[1], b, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    int t = 0; socklen_t l = sizeof t; CHECK(getsockopt(s[0], SOL_SOCKET, SO_TYPE, &t, &l) == 0 && t == SOCK_STREAM && l == 4);
    CHECK(getsockopt(0, SOL_SOCKET, SO_TYPE, &t, &l) == -1 && errno == ENOTSOCK);
    CHECK(send(s[0], BADP, 5, 0) == -1 && errno == EFAULT);
    CHECK(write(s[0], "keep", 4) == 4 && read(s[1], BADP, 4) == -1 && errno == EFAULT && read(s[1], b, 9) == 4);   /* not lost */
    close(s[0]); close(s[1]);
    struct utsname u; uname(&u);
    if (strstr(u.release, "careos")) CHECK(socket(AF_INET6, SOCK_STREAM, 0) == -1 && errno == EAFNOSUPPORT);
}
static void pair_dgram(int type) {
    int s[2]; char b[32];
    CHECK(socketpair(AF_UNIX, type, 0, s) == 0);
    CHECK(send(s[0], "first", 5, 0) == 5 && send(s[0], "", 0, 0) == 0 && send(s[0], "third", 5, 0) == 5);
    CHECK(recv(s[1], b, 32, MSG_PEEK) == 5);
    CHECK(recv(s[1], b, 2, MSG_TRUNC) == 5 && !memcmp(b, "fi", 2));       /* the rest of it is gone */
    CHECK(recv(s[1], b, 32, 0) == 0);
    struct iovec v = { b, 3 }; struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
    CHECK(recvmsg(s[1], &m, 0) == 3 && (m.msg_flags & MSG_TRUNC));
    struct iovec w[2] = { { "ab", 2 }, { "cd", 2 } };
    CHECK(writev(s[1], w, 2) == 4 && read(s[0], b, 32) == 4);             /* one message */
    struct mmsghdr mm[2]; memset(mm, 0, sizeof mm); struct iovec mv[2] = { { "x", 1 }, { "yy", 2 } };
    for (int i = 0; i < 2; i++) { mm[i].msg_hdr.msg_iov = &mv[i]; mm[i].msg_hdr.msg_iovlen = 1; }
    CHECK(sendmmsg(s[0], mm, 2, 0) == 2 && mm[1].msg_len == 2);
    char c1[4], c2[4]; mv[0].iov_base = c1; mv[0].iov_len = 4; mv[1].iov_base = c2; mv[1].iov_len = 4;
    CHECK(recvmmsg(s[1], mm, 2, MSG_WAITFORONE, 0) == 2 && mm[0].msg_len == 1 && mm[1].msg_len == 2 && c2[0] == 'y');
    char *big = calloc(1, 300000); CHECK(send(s[0], big, 300000, MSG_DONTWAIT) == -1 && errno == EMSGSIZE);
    CHECK(send(s[0], big, 100000, MSG_DONTWAIT) == 100000 && recv(s[1], big, 300000, 0) == 100000);
    free(big); close(s[0]);
    if (type == SOCK_SEQPACKET) { CHECK(recv(s[1], b, 9, 0) == 0); CHECK(send(s[1], "x", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE); }
    else CHECK(send(s[1], "x", 1, 0) == -1 && errno == ECONNREFUSED);
    close(s[1]);
}
static void path_server(void) {
    struct sockaddr_un a, g; char b[16]; struct stat st; socklen_t l;
    unlink("/tmp/u.sock"); un(&a, "/tmp/u.sock");
    int l1 = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(connect(c, (void *)&a, sizeof a) == -1 && errno == ENOENT);
    CHECK(bind(l1, (void *)&a, sizeof a) == 0 && stat("/tmp/u.sock", &st) == 0 && S_ISSOCK(st.st_mode));
    CHECK(open("/tmp/u.sock", O_RDWR) == -1 && errno == ENXIO);
    CHECK(connect(c, (void *)&a, sizeof a) == -1 && errno == ECONNREFUSED);   /* bound, not listening */
    CHECK(accept(l1, 0, 0) == -1 && errno == EINVAL);
    CHECK(listen(l1, 2) == 0);
    int l2 = socket(AF_UNIX, SOCK_STREAM, 0); CHECK(bind(l2, (void *)&a, sizeof a) == -1 && errno == EADDRINUSE); close(l2);
    CHECK(connect(c, (void *)&a, sizeof a) == 0 && write(c, "early", 5) == 5);        /* before accept */
    CHECK(connect(c, (void *)&a, sizeof a) == -1 && errno == EISCONN);
    struct pollfd p = { l1, POLLIN, 0 }; CHECK(poll(&p, 1, 0) == 1 && p.revents == POLLIN);
    l = sizeof g; memset(&g, 1, sizeof g);
    int s = accept4(l1, (void *)&g, &l, SOCK_CLOEXEC | SOCK_NONBLOCK);
    CHECK(s >= 0 && l == 2 && g.sun_family == AF_UNIX && fcntl(s, F_GETFD) == FD_CLOEXEC && (fcntl(s, F_GETFL) & O_NONBLOCK));
    CHECK(read(s, b, 16) == 5 && read(s, b, 16) == -1 && errno == EAGAIN);
    l = sizeof g; CHECK(getsockname(s, (void *)&g, &l) == 0 && !strcmp(g.sun_path, "/tmp/u.sock") && l == 2 + sizeof "/tmp/u.sock");
    l = sizeof g; CHECK(getpeername(c, (void *)&g, &l) == 0 && !strcmp(g.sun_path, "/tmp/u.sock"));
    l = 4; CHECK(getsockname(l1, (void *)&g, &l) == 0 && l == 2 + sizeof "/tmp/u.sock");      /* cut, true length */
    close(s); close(c);
    c = socket(AF_UNIX, SOCK_STREAM, 0); CHECK(connect(c, (void *)&a, sizeof a) == 0);
    close(l1);                                                             /* never accepted: reset */
    CHECK(read(c, b, 1) == -1 && errno == ECONNRESET); close(c);
    c = socket(AF_UNIX, SOCK_STREAM, 0); CHECK(connect(c, (void *)&a, sizeof a) == -1 && errno == ECONNREFUSED); close(c);
    CHECK(unlink("/tmp/u.sock") == 0);
    /* relative to the working directory, and a name that moved */
    CHECK(chdir("/tmp") == 0); un(&a, "rel.sock"); l1 = socket(AF_UNIX, SOCK_DGRAM, 0); CHECK(bind(l1, (void *)&a, sizeof a) == 0);
    CHECK(rename("/tmp/rel.sock", "/tmp/moved.sock") == 0); un(&a, "/tmp/moved.sock"); c = socket(AF_UNIX, SOCK_DGRAM, 0);
    CHECK(sendto(c, "hey", 3, 0, (void *)&a, sizeof a) == 3 && recv(l1, b, 16, 0) == 3);
    int x = socket(AF_UNIX, SOCK_STREAM, 0); CHECK(connect(x, (void *)&a, sizeof a) == -1 && errno == EPROTOTYPE); close(x);
    unlink("/tmp/moved.sock"); close(c); close(l1); chdir("/");
}
static void abstract(void) {
    struct sockaddr_un a, g; char b[16];
    int l = socket(AF_UNIX, SOCK_DGRAM, 0), c = socket(AF_UNIX, SOCK_DGRAM, 0), d = socket(AF_UNIX, SOCK_DGRAM, 0);
    socklen_t n = un(&a, "@careos-test");
    CHECK(bind(l, (void *)&a, n) == 0 && bind(d, (void *)&a, n) == -1 && errno == EADDRINUSE);
    sa_family_t f = AF_UNIX; CHECK(bind(c, (void *)&f, 2) == 0);           /* the system picks a name */
    socklen_t gl = sizeof g; CHECK(getsockname(c, (void *)&g, &gl) == 0 && gl == 8 && g.sun_path[0] == 0);
    CHECK(sendto(c, "q", 1, 0, (void *)&a, n) == 1);
    gl = sizeof g; CHECK(recvfrom(l, b, 16, 0, (void *)&g, &gl) == 1 && gl == 8);
    CHECK(sendto(l, "ans", 3, 0, (void *)&g, gl) == 3 && recv(c, b, 16, 0) == 3);
    close(l); CHECK(sendto(c, "q", 1, 0, (void *)&a, n) == -1 && errno == ECONNREFUSED);   /* the name went with it */
    close(c); close(d);
}
static void rights(void) {
    int s[2], p[2], fd[16], got, mf; char b[32]; int before = nfds_open();
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && pipe(p) == 0);
    int f = open("/tmp/passed", O_RDWR | O_CREAT | O_TRUNC, 0600); CHECK(write(f, "contents", 8) == 8 && lseek(f, 3, SEEK_SET) == 3);
    int give[2] = { p[1], f }; CHECK(send_fds(s[0], "x", 1, give, 2, 0) == 1);
    close(p[1]); close(f); close(s[0]);                                    /* the message keeps them alive */
    struct pollfd pf = { p[0], POLLIN, 0 }; CHECK(poll(&pf, 1, 0) == 0);    /* its writer is in flight, not gone */
    CHECK(recv_fds(s[1], b, 32, fd, 8, &got, &mf, MSG_CMSG_CLOEXEC) == 1 && got == 2 && !(mf & MSG_CTRUNC));
    CHECK(fcntl(fd[0], F_GETFD) == FD_CLOEXEC);
    CHECK(write(fd[0], "through", 7) == 7 && read(p[0], b, 32) == 7);
    CHECK(read(fd[1], b, 32) == 5 && !memcmp(b, "tents", 5));              /* the same open file: its offset */
    close(fd[0]); close(fd[1]); CHECK(read(p[0], b, 1) == 0); close(p[0]); close(s[1]); unlink("/tmp/passed");

    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && pipe(p) == 0);
    int three[3] = { p[1], p[1], p[1] };
    CHECK(send(s[0], "AA", 2, 0) == 2 && send_fds(s[0], "BB", 2, three, 3, 0) == 2 && send(s[0], "CC", 2, 0) == 2);
    CHECK(recv_fds(s[1], b, 32, fd, 1, &got, &mf, 0) == 4 && got == 1 && (mf & MSG_CTRUNC) && !memcmp(b, "AABB", 4));   /* stops after the descriptors */
    close(fd[0]); close(p[1]); CHECK(read(p[0], b, 1) == 0);               /* those that did not fit are closed */
    CHECK(send_fds(s[0], "D", 1, p, 1, 0) == 1 && read(s[1], b, 32) == 3);   /* read drops them */
    int none = 900; CHECK(send_fds(s[0], "x", 1, &none, 1, 0) == -1 && errno == EBADF);
    close(p[0]); close(s[0]); close(s[1]);
    CHECK(nfds_open() == before);
}
static void creds(void) {
    int s[2], one = 1; char b[8]; CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, s) == 0);
    struct ucred u; socklen_t l = sizeof u; CHECK(getsockopt(s[0], SOL_SOCKET, SO_PEERCRED, &u, &l) == 0 && u.pid == getpid() && u.uid == getuid());
    CHECK(setsockopt(s[1], SOL_SOCKET, SO_PASSCRED, &one, 4) == 0);
    fflush(stdout);
    pid_t k = fork(); if (!k) { send(s[0], "hi", 2, 0); _exit(0); }
    waitpid(k, 0, 0);
    union { char b[CMSG_SPACE(sizeof u)]; struct cmsghdr h; } c; struct iovec v = { b, 8 };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = c.b, .msg_controllen = sizeof c.b };
    CHECK(recvmsg(s[1], &m, 0) == 2); struct cmsghdr *h = CMSG_FIRSTHDR(&m);
    CHECK(h && h->cmsg_type == SCM_CREDENTIALS); if (h) { memcpy(&u, CMSG_DATA(h), sizeof u); CHECK(u.pid == k && u.uid == getuid()); }
    close(s[0]); close(s[1]);
}
static volatile int pipes; static void on_pipe(int n) { (void)n; pipes++; }
static void eof_epipe(void) {
    int s[2]; char b[8]; signal(SIGPIPE, on_pipe);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && write(s[0], "last", 4) == 4); close(s[0]);
    CHECK(read(s[1], b, 8) == 4 && read(s[1], b, 8) == 0 && read(s[1], b, 8) == 0);
    pipes = 0; CHECK(send(s[1], "x", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE && pipes == 0);
    CHECK(write(s[1], "x", 1) == -1 && errno == EPIPE && pipes == 1); close(s[1]);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && shutdown(s[0], SHUT_WR) == 0);
    CHECK(read(s[1], b, 8) == 0 && write(s[1], "yes", 3) == 3 && read(s[0], b, 8) == 3 && send(s[0], "n", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE);
    CHECK(write(s[1], "unread", 6) == 6); close(s[0]);                     /* closed with data it never read */
    CHECK(read(s[1], b, 8) == -1 && errno == ECONNRESET); close(s[1]);
    int u = socket(AF_UNIX, SOCK_STREAM, 0); CHECK(send(u, "x", 1, MSG_NOSIGNAL) == -1 && errno == ENOTCONN && read(u, b, 1) == -1 && errno == EINVAL); close(u);
    signal(SIGPIPE, SIG_DFL);
}
static void nonblock_shared(void) {
    int s[2]; char b[4]; CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0); int d = dup(s[0]);
    CHECK(fcntl(d, F_SETFL, O_NONBLOCK) == 0 && (fcntl(s[0], F_GETFL) & O_NONBLOCK) && read(s[0], b, 1) == -1 && errno == EAGAIN);
    int off = 0; CHECK(ioctl(s[0], FIONBIO, &off) == 0 && !(fcntl(d, F_GETFL) & O_NONBLOCK));
    close(d); close(s[0]); close(s[1]);
}
static void poll_ready(void) {
    int s[2]; static char big[4096]; CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, s) == 0);
    struct pollfd p = { s[0], POLLIN | POLLOUT | POLLRDHUP, 0 };
    CHECK(poll(&p, 1, 0) == 1 && p.revents == POLLOUT);
    long total = 0; ssize_t r; while ((r = write(s[0], big, sizeof big)) > 0) total += r;
    CHECK(errno == EAGAIN && total >= 100000 && total <= 400000 && poll(&p, 1, 0) == 0);
    long back = 0; while ((r = read(s[1], big, sizeof big)) > 0) back += r;
    CHECK(back == total && poll(&p, 1, 0) == 1 && p.revents == POLLOUT);
    shutdown(s[1], SHUT_WR); CHECK(poll(&p, 1, 0) == 1 && p.revents == (POLLIN | POLLOUT | POLLRDHUP));
    close(s[1]); CHECK(poll(&p, 1, 0) == 1 && (p.revents & POLLHUP)); close(s[0]);
}
static void blocking(void) {
    int s[2]; static char b[65536]; CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0); fflush(stdout);
    if (!fork()) { close(s[0]); usleep(30000); write(s[1], "go", 2); long n = 0; ssize_t r; unsigned bad = 0;
        while ((r = read(s[1], b, sizeof b)) > 0) { for (ssize_t i = 0; i < r; i++) bad |= (unsigned char)b[i] ^ (unsigned char)((n + i) % 251); n += r; } _exit(n == 2000000 && !bad ? 7 : 8); }
    close(s[1]); CHECK(read(s[0], b, 9) == 2);                             /* waits for it */
    long n = 0; while (n < 2000000) { long k = 2000000 - n < 50000 ? 2000000 - n : 50000; for (long i = 0; i < k; i++) b[i] = (char)((n + i) % 251); ssize_t r = write(s[0], b, (size_t)k); if (r != k) break; n += r; }   /* and for room */
    CHECK(n == 2000000); close(s[0]); int st; wait(&st); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 7);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0); fflush(stdout);     /* round trips are prompt */
    if (!fork()) { close(s[0]); while (read(s[1], b, 1) == 1) write(s[1], b, 1); _exit(0); }
    close(s[1]); long t = now_ms(); for (int i = 0; i < 300; i++) { write(s[0], "p", 1); read(s[0], b, 1); }
    t = now_ms() - t; CHECK(t < 1500); if (t >= 1500) printf("  300 round trips: %ld ms\n", t); close(s[0]); wait(0);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0); fflush(stdout);
    if (!fork()) { close(s[0]); write(s[1], "ab", 2); usleep(20000); write(s[1], "cd", 2); _exit(0); }
    close(s[1]); CHECK(recv(s[0], b, 4, MSG_WAITALL) == 4); close(s[0]); wait(0);
}
static void timeouts(void) {
    int s[2]; char b[4]; struct timeval tv = { 0, 60000 }, g; socklen_t l = sizeof g; CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    CHECK(setsockopt(s[0], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0 && getsockopt(s[0], SOL_SOCKET, SO_RCVTIMEO, &g, &l) == 0 && g.tv_usec == 60000);
    long t = now_ms(); CHECK(read(s[0], b, 4) == -1 && errno == EAGAIN); t = now_ms() - t; CHECK(t >= 60 && t < 600);
    close(s[0]); close(s[1]);
}
static void perm(void) {
    if (getuid()) return;                                                  /* needs root to become somebody */
    struct sockaddr_un a; unlink("/tmp/mine.sock"); un(&a, "/tmp/mine.sock"); int l = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(l, (void *)&a, sizeof a) == 0 && chmod("/tmp/mine.sock", 0600) == 0 && listen(l, 1) == 0); fflush(stdout);
    if (!fork()) { if (setuid(1234)) _exit(1); int c = socket(AF_UNIX, SOCK_STREAM, 0); int r = connect(c, (void *)&a, sizeof a);
        struct sockaddr_un e; un(&e, "/etc/x.sock"); int r2 = bind(c, (void *)&e, sizeof e), e2 = errno;
        errno = 0; _exit(r == -1 && r2 == -1 && (e2 == EACCES || e2 == EROFS) && connect(c, (void *)&a, sizeof a) == -1 && errno == EACCES ? 0 : 2); }
    int st; wait(&st); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0); close(l); unlink("/tmp/mine.sock");
}
static void inflight(void) {
    int s[2], n[2]; CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    CHECK(send_fds(s[0], "x", 1, &s[1], 1, 0) == 1); close(s[0]); close(s[1]);          /* holds itself: gone when the run ends */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0);
    for (int i = 0; i < 200; i++) {                                         /* each pair travels inside the next */
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, n) == 0); CHECK(send_fds(n[0], "x", 1, s, 2, 0) == 1);
        close(s[0]); close(s[1]); s[0] = n[0]; s[1] = n[1];
    }
    close(s[0]); close(s[1]);                                              /* 400 sockets close here */
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0); send_fds(s[0], "x", 1, s, 2, 0);        /* left to exit */
}

int main(void) {
#define RUN(f, ...) do { in = #f; f(__VA_ARGS__); } while (0)
    RUN(pair_stream); RUN(pair_dgram, SOCK_DGRAM); RUN(pair_dgram, SOCK_SEQPACKET); RUN(path_server); RUN(abstract); RUN(rights); RUN(creds);
    RUN(eof_epipe); RUN(nonblock_shared); RUN(poll_ready); RUN(blocking); RUN(timeouts); RUN(perm); RUN(inflight);
    printf(fails ? "unix_test: %d failed\n" : "unix_test: ok\n", fails);
    return fails != 0;
}
