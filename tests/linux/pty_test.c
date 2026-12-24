/* Pseudo-terminals, sessions and process groups: what the terminal in VS Code is made of. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fails++; } } while (0)
static volatile sig_atomic_t got_int, got_winch, got_hup;
static void on(int s) { if (s == SIGINT) got_int++; if (s == SIGWINCH) got_winch++; if (s == SIGHUP) got_hup++; }

/* What comes out of fd within ms, up to and with `want`. */
static char b[4096];
static int upto(int fd, const char *want, int ms) {
    int n = 0; b[0] = 0;
    while (n < (int)sizeof b - 1) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, ms) != 1) break;
        int r = read(fd, b + n, sizeof b - 1 - n);
        if (r <= 0) break;
        n += r; b[n] = 0;
        if (strstr(b, want)) return 1;
    }
    printf("  got: "); for (int i = 0; i < n; i++) printf(b[i] >= 32 ? "%c" : "<%d>", b[i]); printf("\n");
    return 0;
}
static int is(const char *s) { return !strcmp(b, s); }

int main(void) {
    alarm(60);
    int m = posix_openpt(O_RDWR | O_NOCTTY); char name[64];
    CHECK(m >= 0 && !grantpt(m) && !unlockpt(m) && !ptsname_r(m, name, sizeof name) && !strncmp(name, "/dev/pts/", 9));
    if (m < 0) return 1;
    int s = open(name, O_RDWR | O_NOCTTY);
    CHECK(s >= 0 && isatty(s) && isatty(m));
    if (s < 0) return 1;
    char t[64]; struct stat a, c; CHECK(!ttyname_r(s, t, sizeof t) && !strcmp(t, name));
    CHECK(!fstat(s, &a) && !stat(name, &c) && S_ISCHR(a.st_mode) && a.st_rdev == c.st_rdev && a.st_ino == c.st_ino);
    CHECK(lseek(s, 0, SEEK_CUR) == -1 && errno == ESPIPE);
    /* a line at a time, shown as it is typed, with corrections */
    CHECK(write(m, "helq\177lo\r", 8) == 8 && upto(m, "\n", 1000) && is("helq\b \blo\r\n"));
    int r = read(s, b, sizeof b); CHECK(r == 6 && !memcmp(b, "hello\n", 6));
    CHECK(write(m, "ab", 2) == 2); struct pollfd p = { s, POLLIN, 0 }; CHECK(poll(&p, 1, 30) == 0);
    CHECK(write(m, "\025\n", 2) == 2 && read(s, b, sizeof b) == 1 && b[0] == '\n');
    CHECK(write(m, "end\004", 4) == 4 && read(s, b, sizeof b) == 3 && !memcmp(b, "end", 3));
    CHECK(write(m, "\004", 1) == 1 && read(s, b, sizeof b) == 0);
    tcflush(m, TCIFLUSH); while (poll(&(struct pollfd){ m, POLLIN, 0 }, 1, 20) == 1) read(m, b, sizeof b);
    CHECK(write(s, "x\ny", 3) == 3 && upto(m, "y", 1000) && is("x\r\ny"));
    /* key by key, as editors and shells do */
    struct termios o, w; CHECK(!tcgetattr(s, &o) && (o.c_lflag & ICANON) && (o.c_lflag & ECHO) && o.c_cc[VINTR] == 3);
    w = o; cfmakeraw(&w); CHECK(!tcsetattr(s, TCSANOW, &w) && !tcgetattr(m, &w) && !(w.c_lflag & ICANON));
    CHECK(write(m, "\r\003k", 3) == 3 && read(s, b, sizeof b) == 3 && !memcmp(b, "\r\003k", 3) && poll(&(struct pollfd){ m, POLLIN, 0 }, 1, 20) == 0);
    CHECK(write(s, "\n", 1) == 1 && upto(m, "\n", 1000) && is("\n"));
    w.c_cc[VMIN] = 0; w.c_cc[VTIME] = 1; CHECK(!tcsetattr(s, TCSAFLUSH, &w) && read(s, b, 1) == 0);
    CHECK(!tcsetattr(s, TCSANOW, &o));
    int nb = 0; CHECK(write(m, "12\n", 3) == 3 && poll(&(struct pollfd){ s, POLLIN, 0 }, 1, 1000) == 1 && !ioctl(s, FIONREAD, &nb) && nb == 3 && read(s, b, sizeof b) == 3);
    fcntl(s, F_SETFL, O_RDWR | O_NONBLOCK); CHECK(read(s, b, 1) == -1 && errno == EAGAIN); fcntl(s, F_SETFL, O_RDWR);
    while (poll(&(struct pollfd){ m, POLLIN, 0 }, 1, 20) == 1) read(m, b, sizeof b);
    struct winsize ws = { 30, 100, 0, 0 }, wg; CHECK(!ioctl(m, TIOCSWINSZ, &ws) && !ioctl(s, TIOCGWINSZ, &wg) && wg.ws_row == 30 && wg.ws_col == 100);

    /* a session of its own, whose terminal this is; Ctrl+C and a new size reach the group in front */
    pid_t kid = fork();
    if (!kid) {
        close(m);
        struct sigaction sa = { .sa_handler = on }; sigaction(SIGINT, &sa, 0); sigaction(SIGWINCH, &sa, 0); sigaction(SIGHUP, &sa, 0);
        if (setsid() != getpid() || getsid(0) != getpid() || getpgrp() != getpid()) _exit(11);
        if (ioctl(s, TIOCSCTTY, 0)) _exit(12);
        if (tcgetpgrp(s) != getpid()) _exit(13);
        int tt = open("/dev/tty", O_RDWR); struct winsize z; if (tt < 0 || ioctl(tt, TIOCGWINSZ, &z) || z.ws_col != 100) _exit(14);
        pid_t in = fork();                                   /* a job in front, with a child of its own */
        if (!in) {
            setpgid(0, 0); signal(SIGTTOU, SIG_IGN); if (tcsetpgrp(s, getpid())) _exit(21);
            pid_t deep = fork();
            if (!deep) { while (!got_int) pause(); _exit(7); }
            write(s, "ready\n", 6);
            while (!got_int || !got_winch) pause();
            int st; while (waitpid(deep, &st, 0) < 0 && errno == EINTR) {}
            _exit(WIFEXITED(st) && WEXITSTATUS(st) == 7 ? 5 : 22);
        }
        setpgid(in, in);
        int st; pid_t e; while ((e = waitpid(-in, &st, 0)) < 0 && errno == EINTR) {}
        if (e != in || !WIFEXITED(st) || WEXITSTATUS(st) != 5) _exit(WIFEXITED(st) ? 30 + WEXITSTATUS(st) : 15);
        if (got_int) _exit(16);                              /* it was not in front */
        signal(SIGTTOU, SIG_IGN); tcsetpgrp(s, getpid());
        write(s, "back\n", 5);
        while (!got_hup) pause();
        if (read(s, b, 1) > 0 || write(s, "x", 1) != -1 || errno != EIO) _exit(17);
        _exit(0);
    }
    close(s);
    CHECK(upto(m, "ready\r\n", 5000));
    CHECK(write(m, "\003", 1) == 1); ws.ws_col = 90; CHECK(!ioctl(m, TIOCSWINSZ, &ws));
    CHECK(upto(m, "back\r\n", 5000) && strstr(b, "^C"));
    close(m);
    int st = 0; CHECK(waitpid(kid, &st, 0) == kid && WIFEXITED(st)); if (st) { printf("  the session ended with %d (signal %d)\n", WEXITSTATUS(st), WTERMSIG(st)); fails++; }

    /* a whole group is signalled and waited for */
    pid_t g = fork(); if (!g) { setpgid(0, 0); pause(); _exit(0); } setpgid(g, g);
    pid_t h = fork(); if (!h) { setpgid(0, g); pause(); _exit(0); } CHECK(!setpgid(h, g) && getpgid(h) == g && getpgid(0) != g);
    CHECK(waitpid(-g, &st, WNOHANG) == 0 && !kill(-g, SIGTERM));
    CHECK(waitpid(-g, &st, 0) > 0 && WTERMSIG(st) == SIGTERM && waitpid(-g, &st, 0) > 0 && waitpid(-g, &st, 0) == -1 && errno == ECHILD);
    CHECK(kill(-g, 0) == -1 && errno == ESRCH);
    /* when the last program of the terminal is gone, the other end is told */
    m = posix_openpt(O_RDWR | O_NOCTTY); unlockpt(m); ptsname_r(m, name, sizeof name); s = open(name, O_RDWR | O_NOCTTY);
    CHECK(write(s, "bye", 3) == 3); close(s);
    CHECK(upto(m, "bye", 1000) && read(m, b, 1) == -1 && errno == EIO);
    p = (struct pollfd){ m, POLLIN, 0 }; CHECK(poll(&p, 1, 0) == 1 && (p.revents & POLLHUP)); close(m);
    CHECK(open(name, O_RDWR | O_NOCTTY) == -1);
    /* looked at first (as Go does), then waited for; and by group */
    pid_t p1 = fork(); if (!p1) _exit(5);
    siginfo_t w1 = {0};
    CHECK(!waitid(P_PID, p1, &w1, WEXITED | WNOWAIT) && w1.si_pid == p1 && w1.si_code == CLD_EXITED && w1.si_status == 5);
    CHECK(!waitid(P_PID, p1, &w1, WEXITED | WNOWAIT | WNOHANG) && w1.si_pid == p1);
    CHECK(waitpid(p1, &st, 0) == p1 && WEXITSTATUS(st) == 5 && waitid(P_PID, p1, &w1, WEXITED) == -1 && errno == ECHILD);
    p1 = fork(); if (!p1) { setpgid(0, 0); _exit(6); }
    setpgid(p1, p1); CHECK(!waitid(P_PGID, p1, &w1, WEXITED) && w1.si_pid == p1 && w1.si_status == 6 && waitid(P_PGID, p1, &w1, WEXITED) == -1 && errno == ECHILD);
    CHECK(waitid(99, 1, &w1, WEXITED) == -1 && errno == EINVAL);
    printf("pty_test: %d failures\n", fails);
    return fails != 0;
}
