/* Being told when files change (inotify), and copies made by the kernel (sendfile, copy_file_range). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/sendfile.h>
#include <sys/uio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fails++; } } while (0)

static int fd; static char buf[8192] __attribute__((aligned(8))); static int have, at;
static int waiting(void) { struct pollfd p = { fd, POLLIN, 0 }; return poll(&p, 1, 0) == 1; }
/* The next event is this one. */
static int next(int wd, uint32_t mask, const char *name, uint32_t *cookie) {
    if (at >= have) { if (!waiting()) { printf("  no event, wanted %x %s\n", mask, name ? name : "-"); return 0; } have = read(fd, buf, sizeof buf); at = 0; if (have <= 0) return 0; }
    struct inotify_event *e = (struct inotify_event *)(buf + at);
    at += sizeof *e + e->len;
    int ok = e->wd == wd && e->mask == mask && (name ? e->len && !(e->len & 15) && !strcmp(e->name, name) : !e->len);
    if (cookie) *cookie = e->cookie; else ok = ok && !e->cookie;
    if (!ok) printf("  got wd %d mask %x %s, wanted %d %x %s\n", e->wd, e->mask, e->len ? e->name : "-", wd, mask, name ? name : "-");
    return ok;
}
#define D "/tmp/ntf"
static int put(const char *p, const char *s) { int f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (f < 0) return -1; int n = write(f, s, strlen(s)); close(f); return n; }

int main(void) {
    alarm(60);
    mkdir(D, 0755);
    fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    CHECK(fd >= 0);
    if (fd < 0) return 1;
    CHECK(read(fd, buf, sizeof buf) == -1 && errno == EAGAIN && !waiting());
    CHECK(inotify_add_watch(fd, "/nope", IN_CREATE) == -1 && errno == ENOENT);
    CHECK(inotify_add_watch(fd, D, 0) == -1 && errno == EINVAL);
    const uint32_t ALL = IN_CREATE | IN_DELETE | IN_MODIFY | IN_CLOSE_WRITE | IN_MOVE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF;
    int w = inotify_add_watch(fd, D, ALL);
    CHECK(w >= 1 && inotify_add_watch(fd, D "/", ALL) == w);
    CHECK(put(D "/a", "one") == 3);
    CHECK(next(w, IN_CREATE, "a", 0) && next(w, IN_MODIFY, "a", 0) && next(w, IN_CLOSE_WRITE, "a", 0));
    /* the same thing twice in a row is told once */
    int f = open(D "/a", O_WRONLY); CHECK(write(f, "x", 1) == 1 && write(f, "y", 1) == 1); close(f);
    CHECK(next(w, IN_MODIFY, "a", 0) && next(w, IN_CLOSE_WRITE, "a", 0) && !waiting());
    CHECK(mkdir(D "/dir", 0755) == 0 && next(w, IN_CREATE | IN_ISDIR, "dir", 0));
    CHECK(chmod(D "/a", 0600) == 0 && next(w, IN_ATTRIB, "a", 0));
    uint32_t c1 = 0, c2 = 1;
    CHECK(rename(D "/a", D "/b") == 0 && next(w, IN_MOVED_FROM, "a", &c1) && next(w, IN_MOVED_TO, "b", &c2) && c1 && c1 == c2);
    /* a watch goes along when what it is for is renamed */
    int wd = inotify_add_watch(fd, D "/dir", ALL);
    CHECK(wd > w);
    CHECK(rename(D "/dir", D "/new") == 0);
    CHECK(next(w, IN_MOVED_FROM | IN_ISDIR, "dir", &c1) && next(w, IN_MOVED_TO | IN_ISDIR, "new", &c2) && next(wd, IN_MOVE_SELF, 0, 0));
    CHECK(put(D "/new/in", "z") == 1 && next(wd, IN_CREATE, "in", 0) && next(wd, IN_MODIFY, "in", 0) && next(wd, IN_CLOSE_WRITE, "in", 0));
    CHECK(unlink(D "/new/in") == 0 && next(wd, IN_DELETE, "in", 0));
    CHECK(rmdir(D "/new") == 0 && next(wd, IN_DELETE_SELF, 0, 0) && next(wd, IN_IGNORED, 0, 0) && next(w, IN_DELETE | IN_ISDIR, "new", 0));
    CHECK(inotify_rm_watch(fd, wd) == -1 && errno == EINVAL);
    /* a file that is watched itself, and another put in its place */
    int wf = inotify_add_watch(fd, D "/b", IN_MODIFY | IN_DELETE_SELF | IN_MOVE_SELF);
    CHECK(wf > wd && truncate(D "/b", 1) == 0 && next(w, IN_MODIFY, "b", 0) && next(wf, IN_MODIFY, 0, 0));
    CHECK(put(D "/t", "new") == 3 && next(w, IN_CREATE, "t", 0) && next(w, IN_MODIFY, "t", 0) && next(w, IN_CLOSE_WRITE, "t", 0));
    CHECK(rename(D "/t", D "/b") == 0 && next(w, IN_MOVED_FROM, "t", &c1) && next(w, IN_MOVED_TO, "b", &c2) && next(wf, IN_DELETE_SELF, 0, 0) && next(wf, IN_IGNORED, 0, 0));
    CHECK(symlink("b", D "/ln") == 0 && next(w, IN_CREATE, "ln", 0) && unlink(D "/ln") == 0 && next(w, IN_DELETE, "ln", 0));
    /* asked how much, and too little room */
    int n = 0; CHECK(put(D "/b", "q") == 1 && ioctl(fd, FIONREAD, &n) == 0 && n >= 64 && !(n & 15));
    CHECK(read(fd, buf, 8) == -1 && errno == EINVAL);
    CHECK(read(fd, buf, sizeof buf) == n && !waiting());
    /* a sleeper is woken by another process */
    pid_t p = fork();
    if (!p) { usleep(50000); _exit(put(D "/kid", "k") != 1); }
    struct pollfd pf = { fd, POLLIN, 0 }; int st;
    CHECK(poll(&pf, 1, 5000) == 1); waitpid(p, &st, 0); CHECK(st == 0);
    while (read(fd, buf, sizeof buf) > 0) {}
    CHECK(inotify_rm_watch(fd, w) == 0 && next(w, IN_IGNORED, 0, 0));
    CHECK(put(D "/b", "silent") == 6 && !waiting());
    CHECK(write(fd, "x", 1) == -1);
    close(fd);

    /* copies: file to file, from and to a place, and at the end */
    int a = open(D "/big", O_RDWR | O_CREAT | O_TRUNC, 0644), b = open(D "/copy", O_RDWR | O_CREAT | O_TRUNC, 0644);
    static char x[200000], y[200000]; for (int i = 0; i < (int)sizeof x; i++) x[i] = (char)(i * 7 + i / 251);
    CHECK(write(a, x, sizeof x) == sizeof x);
    off_t off = 0; size_t left = sizeof x; ssize_t r;
    while (left && (r = sendfile(b, a, &off, left)) > 0) left -= r;
    CHECK(!left && off == sizeof x && lseek(b, 0, SEEK_CUR) == sizeof x && lseek(a, 0, SEEK_CUR) == sizeof x);
    CHECK(pread(b, y, sizeof y, 0) == sizeof y && !memcmp(x, y, sizeof x) && sendfile(b, a, &off, 10) == 0);
    lseek(a, 5, SEEK_SET); CHECK(sendfile(b, a, NULL, 10) == 10 && lseek(a, 0, SEEK_CUR) == 15 && pread(b, y, 10, sizeof x) == 10 && !memcmp(y, x + 5, 10));
    loff_t i = 100, o = 3; CHECK(copy_file_range(a, &i, b, &o, 50, 0) == 50 && i == 150 && o == 53 && pread(b, y, 50, 3) == 50 && !memcmp(y, x + 100, 50));
    int ro = open(D "/copy", O_RDONLY); CHECK(sendfile(ro, a, &off, 1) == -1 && errno == EBADF);
    CHECK(sendfile(b, 99, 0, 1) == -1 && errno == EBADF);
    close(a); close(b); close(ro);
    unlink(D "/big"); unlink(D "/copy"); unlink(D "/b"); unlink(D "/kid");
    CHECK(rmdir(D) == 0);
    /* whose it is, and several pieces at a place */
    {
    int o = open("/tmp/own", O_RDWR | O_CREAT | O_TRUNC, 0644); char x[4] = "", y[4] = "";
    CHECK(o >= 0 && !fchown(o, -1, -1) && !fchown(o, getuid(), getgid()) && !chown("/tmp/own", getuid(), -1) && !symlink("own", "/tmp/ownl") && !lchown("/tmp/ownl", getuid(), getgid()) && !fchownat(AT_FDCWD, "/tmp/own", getuid(), getgid(), 0));
    CHECK(chown("nothere", -1, -1) == -1 && errno == ENOENT); CHECK(getuid() == 0 || (fchown(o, 0, 0) == -1 && errno == EPERM));
    struct iovec v[2] = { { "abc", 3 }, { "de", 2 } }, u[2] = { { x, 2 }, { y, 2 } };
    CHECK(pwritev(o, v, 2, 4) == 5 && lseek(o, 0, SEEK_CUR) == 0 && lseek(o, 0, SEEK_END) == 9 && preadv(o, u, 2, 5) == 4 && !strcmp(x, "bc") && !strcmp(y, "de"));
    close(o); unlink("/tmp/own"); unlink("/tmp/ownl");
    }
    printf("notify_test: %d failures\n", fails);
    return fails != 0;
}
