/* TCP and UDP: over loopback, then against qa/linux/netserver.py on the host. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>

static int fails;
static const char *in = "?";
#define CHECK(c) do { if (!(c)) { printf("FAIL %d (%s): %s (errno %d)\n", __LINE__, in, #c, errno); fflush(stdout); fails++; } } while (0)
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static struct sockaddr_in at(const char *ip, int port) { struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((unsigned short)port) }; inet_pton(AF_INET, ip, &a.sin_addr); return a; }
#define SA(a) ((struct sockaddr *)&(a)), sizeof(a)
static int tcp(void) { int s = socket(AF_INET, SOCK_STREAM, 0); CHECK(s >= 0); return s; }
static int server(int *port) {
    int l = tcp(); struct sockaddr_in a = at("127.0.0.1", 0); socklen_t n = sizeof a;
    CHECK(bind(l, SA(a)) == 0 && listen(l, 16) == 0 && getsockname(l, (void *)&a, &n) == 0 && n == sizeof a); *port = ntohs(a.sin_port); CHECK(*port > 0); return l;
}
static unsigned char pat(long i, int k) { return (unsigned char)(i * 31 + ((i >> 8) & 255) * 7 + k); }
static int full(int s, const void *b, size_t n) { while (n) { ssize_t r = write(s, b, n); if (r <= 0) return -1; b = (const char *)b + r; n -= (size_t)r; } return 0; }
/* n bytes out and the same back, both at once, through fd s. */
static long echo(int s, long n) {
    static unsigned char o[20000], i[20000]; long so = 0, ri = 0; fcntl(s, F_SETFL, O_NONBLOCK);
    while (ri < n) {
        struct pollfd p = { s, (short)(POLLIN | (so < n ? POLLOUT : 0)), 0 };
        if (poll(&p, 1, 10000) != 1) return -1;
        if (p.revents & POLLOUT) { long k = n - so < (long)sizeof o ? n - so : (long)sizeof o; for (long j = 0; j < k; j++) o[j] = pat(so + j, 5); ssize_t r = write(s, o, (size_t)k); if (r > 0) so += r; else if (errno != EAGAIN) return -2; }
        if (p.revents & (POLLIN | POLLHUP | POLLERR)) { ssize_t r = read(s, i, sizeof i); if (r == 0 || (r < 0 && errno != EAGAIN)) return -3; for (ssize_t j = 0; j < r; j++) if (i[j] != pat(ri + j, 5)) return -4; if (r > 0) ri += r; }
    }
    return ri;
}

static void tcp_loop(void) {
    int port, l = server(&port), st; fflush(stdout);
    if (!fork()) { struct sockaddr_in p; socklen_t n = sizeof p; int c = accept(l, (void *)&p, &n); static char b[30000]; ssize_t r;
        int ok = c >= 0 && n == sizeof p && p.sin_family == AF_INET && ntohl(p.sin_addr.s_addr) == 0x7F000001 && ntohs(p.sin_port) > 1024;
        while ((r = read(c, b, sizeof b)) > 0) if (full(c, b, (size_t)r)) _exit(2);
        _exit(ok && r == 0 ? 0 : 1); }
    close(l); int c = tcp(); struct sockaddr_in a = at("127.0.0.1", port), g; socklen_t n = sizeof g;
    CHECK(connect(c, SA(a)) == 0 && getpeername(c, (void *)&g, &n) == 0 && g.sin_port == a.sin_port);
    CHECK(connect(c, SA(a)) == -1 && errno == EISCONN);
    long t = now_ms(); long r = echo(c, 1 << 20); CHECK(r == 1 << 20); t = now_ms() - t; CHECK(t < 5000); if (r != 1 << 20) printf("  echo: %ld\n", r);
    shutdown(c, SHUT_WR); wait(&st); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0); close(c);
}
static void prompt(void) {                      /* request and answer: no polling delay in between */
    int port, l = server(&port); char b; fflush(stdout);
    if (!fork()) { int c = accept(l, 0, 0); while (read(c, &b, 1) == 1) write(c, &b, 1); _exit(0); }
    close(l); int c = tcp(); struct sockaddr_in a = at("127.0.0.1", port); connect(c, SA(a));
    long t = now_ms(); for (int i = 0; i < 200; i++) { write(c, "x", 1); read(c, &b, 1); } t = now_ms() - t; CHECK(t < 1000); if (t >= 1000) printf("  200 round trips: %ld ms\n", t);
    close(c); wait(0);
}
static void udp_loop(void) {
    int s = socket(AF_INET, SOCK_DGRAM, 0), c = socket(AF_INET, SOCK_DGRAM, 0), q; char b[64]; struct sockaddr_in a = at("127.0.0.1", 0), f; socklen_t n = sizeof a;
    CHECK(bind(s, SA(a)) == 0 && getsockname(s, (void *)&a, &n) == 0);
    CHECK(sendto(c, "one", 3, 0, SA(a)) == 3 && sendto(c, "", 0, 0, SA(a)) == 0 && sendto(c, "threeee", 7, 0, SA(a)) == 7);
    CHECK(ioctl(s, FIONREAD, &q) == 0 && q == 3); n = sizeof f; CHECK(recvfrom(s, b, 64, 0, (void *)&f, &n) == 3 && n == sizeof f && f.sin_family == AF_INET);
    CHECK(recv(s, b, 64, 0) == 0 && recv(s, b, 3, MSG_TRUNC) == 7 && recv(s, b, 3, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    CHECK(connect(c, SA(a)) == 0 && send(c, "x", 1, 0) == 1 && sendto(s, "back", 4, 0, (void *)&f, n) == 4 && read(c, b, 64) == 4);
    struct sockaddr_in none = { .sin_family = AF_UNSPEC }, me; CHECK(connect(c, SA(none)) == 0 && send(c, "x", 1, 0) == -1 && errno == EDESTADDRREQ);   /* what getaddrinfo does */
    n = sizeof me; CHECK(getpeername(c, (void *)&me, &n) == -1 && errno == ENOTCONN);
    static char big[65508]; CHECK(recv(s, b, 64, 0) == 1 && sendto(c, big, 65507, 0, SA(a)) == 65507 && recv(s, big, 65508, 0) == 65507 && sendto(c, big, 65508, 0, SA(a)) == -1 && errno == EMSGSIZE);
    close(s); CHECK(connect(c, SA(a)) == 0); send(c, "x", 1, 0); CHECK(recv(c, b, 1, 0) == -1 && errno == ECONNREFUSED); close(c);
}
static void refused(void) {
    int port, l = server(&port), c = tcp(); struct sockaddr_in a = at("127.0.0.1", port); close(l); char b;
    CHECK(connect(c, SA(a)) == -1 && errno == ECONNREFUSED); CHECK(connect(c, SA(a)) == -1 && errno == ECONNREFUSED);
    l = tcp(); int one = 1; CHECK(setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, 4) == 0 && bind(l, SA(a)) == 0 && listen(l, 1) == 0);
    CHECK(connect(c, SA(a)) == 0);                /* the same socket, once somebody listens */
    int x = tcp(); CHECK(bind(x, SA(a)) == -1 && errno == EADDRINUSE); CHECK(read(x, &b, 1) == -1 && errno == ENOTCONN); close(x);
    int s = accept(l, 0, 0); CHECK(s >= 0); write(c, "unread", 6); struct pollfd p = { s, POLLIN, 0 }; CHECK(poll(&p, 1, 1000) == 1);
    close(s); CHECK(read(c, &b, 1) == -1 && errno == ECONNRESET); CHECK(send(c, "x", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE); close(c); close(l);
}
static void nonblock_connect(void) {
    int port, l = server(&port), c = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0), e = -1; socklen_t n = 4; char b; struct sockaddr_in a = at("127.0.0.1", port);
    CHECK(connect(c, SA(a)) == -1 && errno == EINPROGRESS); struct pollfd p = { c, POLLOUT, 0 };
    CHECK(poll(&p, 1, 2000) == 1 && p.revents == POLLOUT && getsockopt(c, SOL_SOCKET, SO_ERROR, &e, &n) == 0 && e == 0);
    CHECK(read(c, &b, 1) == -1 && errno == EAGAIN); int s = accept4(l, 0, 0, SOCK_NONBLOCK); CHECK(s >= 0);
    close(s); close(c); close(l);
    c = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0); CHECK(connect(c, SA(a)) == -1 && errno == EINPROGRESS); p.fd = c;
    CHECK(poll(&p, 1, 2000) == 1 && (p.revents & POLLERR) && getsockopt(c, SOL_SOCKET, SO_ERROR, &e, &n) == 0 && e == ECONNREFUSED); close(c);
}
static void sockopts(void) {
    int s = tcp(), v = 1, u = socket(AF_INET, SOCK_DGRAM, 0); socklen_t n = 4;
    CHECK(setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &v, 4) == 0 && getsockopt(s, IPPROTO_TCP, TCP_NODELAY, &v, &n) == 0 && v == 1);
    CHECK(setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &v, 4) == 0 && setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &v, 4) == 0);
    CHECK(getsockopt(s, SOL_SOCKET, SO_TYPE, &v, &n) == 0 && v == SOCK_STREAM && getsockopt(s, SOL_SOCKET, SO_PROTOCOL, &v, &n) == 0 && v == IPPROTO_TCP);
    CHECK(getsockopt(u, SOL_SOCKET, SO_DOMAIN, &v, &n) == 0 && v == AF_INET && getsockopt(s, SOL_SOCKET, SO_SNDBUF, &v, &n) == 0 && v > 4096);
    CHECK(setsockopt(s, IPPROTO_TCP, 999, &v, 4) == -1 && errno == ENOPROTOOPT);
    struct sockaddr_in a = at("255.255.255.255", 9); CHECK(sendto(u, "x", 1, 0, SA(a)) == -1 && (errno == EACCES || errno == ENETUNREACH));
    CHECK(socket(AF_INET, SOCK_STREAM, IPPROTO_UDP) == -1 && errno == EPROTONOSUPPORT); close(s); close(u);
}
static void edges(void) {                       /* edge-triggered epoll over TCP */
    int port, l = server(&port), c = tcp(), ep = epoll_create1(0); char b[8]; struct sockaddr_in a = at("127.0.0.1", port); connect(c, SA(a)); int s = accept(l, 0, 0);
    struct epoll_event e = { EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET, { 0 } }, o; CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, s, &e) == 0);
    CHECK(epoll_wait(ep, &o, 1, 0) == 1 && o.events == EPOLLOUT && epoll_wait(ep, &o, 1, 30) == 0);
    write(c, "ab", 2); CHECK(epoll_wait(ep, &o, 1, 1000) == 1 && (o.events & EPOLLIN) && epoll_wait(ep, &o, 1, 30) == 0); read(s, b, 1); CHECK(epoll_wait(ep, &o, 1, 30) == 0);
    write(s, "zz", 2); read(c, b, 2); read(s, b, 8); close(c); CHECK(epoll_wait(ep, &o, 1, 1000) == 1 && (o.events & EPOLLRDHUP)); close(s); close(l); close(ep);
}
static void unreachable(void) {
    int c = tcp(); struct timeval tv = { 0, 400000 }; setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); struct sockaddr_in a = at("10.255.255.1", 81);
    long t = now_ms(); int r = connect(c, SA(a)); t = now_ms() - t; CHECK(r == -1 && t < 3000); close(c);
}
static const char *HOST = "10.0.2.2";
static void host_echo(void) {
    int c = tcp(); struct sockaddr_in a = at(HOST, 18007); long t = now_ms(); CHECK(connect(c, SA(a)) == 0); long r = echo(c, 1 << 20); CHECK(r == 1 << 20);
    printf("  host echo: 1 MiB each way in %ld ms (%ld)\n", now_ms() - t, r); close(c);
}
static void host_parallel(void) {
    enum { N = 32 }; int s[N]; long got[N] = {0}; int open_ = 0, bad = 0; long t = now_ms(); struct sockaddr_in a = at(HOST, 18019); static unsigned char b[32768];
    for (int i = 0; i < N; i++) { s[i] = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0); if (connect(s[i], SA(a)) == 0 || errno == EINPROGRESS) open_++; else { close(s[i]); s[i] = -1; } }
    int asked[N] = {0};
    while (open_ && now_ms() - t < 20000) {
        struct pollfd p[N]; for (int i = 0; i < N; i++) p[i] = (struct pollfd){ s[i], (short)(asked[i] ? POLLIN : POLLOUT), 0 };
        poll(p, N, 2000);
        for (int i = 0; i < N; i++) if (s[i] >= 0 && p[i].revents) {
            if (!asked[i]) { char q[32]; int n = sprintf(q, "%d 262144\n", i); if (write(s[i], q, (size_t)n) == n) asked[i] = 1; continue; }
            ssize_t r = read(s[i], b, sizeof b); for (ssize_t k = 0; k < r; k++) if (b[k] != pat((got[i] + k) & 65535, i)) bad++;
            if (r > 0) got[i] += r; else if (r == 0 || errno != EAGAIN) { if (r < 0) bad++; close(s[i]); s[i] = -1; open_--; }
        }
    }
    int ok = 0; for (int i = 0; i < N; i++) ok += got[i] == 262144; CHECK(ok == N && !bad && !open_);
    printf("  host parallel: %d of 32 complete, 8 MiB in %ld ms\n", ok, now_ms() - t);
}
static void host_udp(void) {
    int c = socket(AF_INET, SOCK_DGRAM, 0), ok = 0; char b[2000], o[1400]; struct sockaddr_in a = at(HOST, 18007); struct timeval tv = { 0, 500000 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); connect(c, SA(a));
    memset(o, 'u', sizeof o); for (int i = 0; i < 20; i++) { o[0] = (char)i; send(c, o, sizeof o, 0); if (recv(c, b, sizeof b, 0) == (ssize_t)sizeof o && b[0] == i) ok++; } CHECK(ok >= 19); close(c);
}
static void accept_shutdown(void) {             /* shutdown() ends an accept() that waits */
    int port, l = server(&port), st; fflush(stdout); pid_t p = fork();
    if (!p) { int c = accept(l, 0, 0); _exit(c == -1 && errno == EINVAL ? 0 : 1); }
    usleep(100000); CHECK(shutdown(l, SHUT_RDWR) == 0);
    for (int i = 0; i < 100 && waitpid(p, &st, WNOHANG) == 0; i++) { usleep(10000); if (i == 98) kill(p, SIGKILL); }
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0); close(l);
}
static void answer_then_reset(void) {           /* a whole answer, then end of file, whatever we still sent */
    int port, l = server(&port), c = tcp(); char b[8]; struct sockaddr_in a = at("127.0.0.1", port); CHECK(connect(c, SA(a)) == 0); int s = accept(l, 0, 0);
    CHECK(write(s, "abc", 3) == 3); close(s); usleep(30000); CHECK(write(c, "x", 1) == 1); usleep(30000);
    CHECK(read(c, b, 8) == 3 && read(c, b, 8) == 0); close(c); close(l);
}
static void absent(void) {                      /* machines that are not there must not slow down one that is */
    int c = tcp(), s[30], u = socket(AF_INET, SOCK_DGRAM, 0), ok = 0; char b, ip[32]; struct sockaddr_in a = at(HOST, 18007); CHECK(connect(c, SA(a)) == 0);
    long t = now_ms();
    for (int i = 0; i < 30; i++) { sprintf(ip, "10.0.2.%d", 50 + i); a = at(ip, 81); s[i] = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0); connect(s[i], SA(a)); }
    for (int i = 0; i < 100; i++) { sprintf(ip, "10.0.2.%d", 100 + i % 20); a = at(ip, 81); sendto(u, "x", 1, 0, SA(a)); }
    long q = now_ms(); for (int i = 0; i < 20; i++) ok += write(c, "x", 1) == 1 && read(c, &b, 1) == 1;
    q = now_ms() - q; t = now_ms() - t; CHECK(ok == 20 && t < 1000); if (t >= 1000) printf("  absent hosts: %ld ms in all, 20 answers in %ld ms\n", t, q);
    for (int i = 0; i < 30; i++) close(s[i]); close(u); close(c);
}
/* Programs that end with connections open (run while lx_run.c keeps wiping the ARP cache). */
static int leave(void) {
    int ok = 0, st;
    for (int i = 0; i < 10; i++) {
        pid_t p = fork();
        if (!p) { int c = tcp(); char b; struct sockaddr_in a = at(HOST, 18007); int good = connect(c, SA(a)) == 0 && write(c, "x", 1) == 1 && read(c, &b, 1) == 1; usleep(20000); _exit(!good); }   /* by now the neighbour is forgotten */
        waitpid(p, &st, 0); ok += WIFEXITED(st) && WEXITSTATUS(st) == 0;
    }
    printf("left %d of 10\n", ok); return ok != 10;
}
int main(int argc, char **argv) {
    if (getenv("INET_HOST")) HOST = getenv("INET_HOST");
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && !strcmp(argv[1], "leave")) return leave();
#define RUN(f) do { in = #f; long t0 = now_ms(); f(); long t1 = now_ms() - t0; if (t1 > 1500) printf("  %s took %ld ms\n", #f, t1); fflush(stdout); } while (0)
    RUN(tcp_loop); RUN(prompt); RUN(udp_loop); RUN(refused); RUN(nonblock_connect); RUN(sockopts); RUN(edges); RUN(unreachable); RUN(host_echo); RUN(host_parallel); RUN(host_udp); RUN(accept_shutdown); RUN(answer_then_reset); RUN(absent);
    printf(fails ? "inet_test: %d failed\n" : "inet_test: ok\n", fails);
    return fails != 0;
}
