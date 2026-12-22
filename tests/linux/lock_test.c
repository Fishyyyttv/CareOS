/* File locks: ranges held by a process (what databases use), by an open file,
 * and whole-file flock; and memory given back with madvise. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
#define F "/tmp/lock_test_file"
static int lk(int fd, int cmd, int type, long at, long n) { struct flock l = { .l_type = type, .l_whence = SEEK_SET, .l_start = at, .l_len = n }; return fcntl(fd, cmd, &l); }
static struct flock who(int fd, int type, long at, long n) { struct flock l = { .l_type = type, .l_whence = SEEK_SET, .l_start = at, .l_len = n }; if (fcntl(fd, F_GETLK, &l)) l.l_type = 99; return l; }
/* what another process sees: 'u' free, 'r' read lock, 'w' write lock */
static char seen(long at) {
    int st; pid_t k = fork();
    if (!k) { int fd = open(F, O_RDWR); struct flock l = who(fd, F_WRLCK, at, 1); _exit(l.l_type == F_UNLCK ? 'u' : l.l_type == F_RDLCK ? 'r' : l.l_type == F_WRLCK ? 'w' : '?'); }
    waitpid(k, &st, 0); return (char)WEXITSTATUS(st);
}
static void on_alarm(int s) { (void)s; }

int main(void) {
    int st; unlink(F);
    int fd = open(F, O_RDWR | O_CREAT, 0600); CHECK(fd >= 0 && write(fd, "0123456789", 10) == 10);
    CHECK(lk(fd, F_SETLK, F_WRLCK, 10, 10) == 0); CHECK(seen(9) == 'u' && seen(10) == 'w' && seen(19) == 'w' && seen(20) == 'u');
    CHECK(who(fd, F_WRLCK, 10, 1).l_type == F_UNLCK);                       /* one's own is no obstacle */
    CHECK(lk(fd, F_SETLK, F_UNLCK, 13, 2) == 0); CHECK(seen(12) == 'w' && seen(13) == 'u' && seen(14) == 'u' && seen(15) == 'w');
    CHECK(lk(fd, F_SETLK, F_RDLCK, 11, 6) == 0); CHECK(seen(10) == 'w' && seen(11) == 'r' && seen(14) == 'r' && seen(16) == 'r' && seen(17) == 'w');
    pid_t k = fork();
    if (!k) {
        int f = open(F, O_RDWR); struct flock l = who(f, F_WRLCK, 0, 0);
        if (l.l_start != 10 || l.l_len != 1 || l.l_type != F_WRLCK || l.l_pid != getppid()) _exit(1);
        if (lk(f, F_SETLK, F_RDLCK, 12, 2)) _exit(2);                         /* readers share */
        if (lk(f, F_SETLK, F_WRLCK, 12, 2) != -1 || (errno != EAGAIN && errno != EACCES)) _exit(3);
        struct flock e = { .l_type = F_RDLCK, .l_whence = SEEK_END, .l_start = -2, .l_len = -3 };   /* 5..7 */
        if (fcntl(f, F_SETLK, &e)) _exit(4);
        _exit(0);
    }
    waitpid(k, &st, 0); CHECK(st == 0);
    int two = open(F, O_RDONLY); CHECK(lk(two, F_SETLK, F_WRLCK, 0, 1) == -1 && errno == EBADF); CHECK(lk(two, F_SETLK, 7, 0, 1) == -1 && errno == EINVAL);
    close(two); CHECK(seen(10) == 'u');                                         /* closing any descriptor of the file lets go */

    CHECK(lk(fd, F_SETLK, F_WRLCK, 0, 0) == 0 && seen(1L << 40) == 'w');       /* to the end, however far */
    k = fork();
    if (!k) { int f = open(F, O_RDWR); _exit(lk(f, F_SETLKW, F_WRLCK, 0, 0) == 0 ? 0 : 1); }
    struct timespec t = { 0, 60000000 }; nanosleep(&t, 0); CHECK(waitpid(k, &st, WNOHANG) == 0);
    CHECK(lk(fd, F_SETLK, F_UNLCK, 0, 0) == 0); CHECK(waitpid(k, &st, 0) == k && st == 0); CHECK(seen(0) == 'u');   /* and a dead process holds nothing */
    CHECK(lk(fd, F_SETLK, F_WRLCK, 0, 0) == 0);
    k = fork();
    if (!k) { struct sigaction sa = { .sa_handler = on_alarm }; sigaction(SIGALRM, &sa, 0); alarm(1); int f = open(F, O_RDWR); _exit(lk(f, F_SETLKW, F_WRLCK, 0, 0) == -1 && errno == EINTR ? 0 : 1); }
    waitpid(k, &st, 0); CHECK(st == 0); lk(fd, F_SETLK, F_UNLCK, 0, 0);

    int a = open(F, O_RDWR), b = open(F, O_RDWR), c = dup(a);                   /* held by the open file */
    CHECK(lk(a, F_OFD_SETLK, F_WRLCK, 0, 5) == 0); CHECK(lk(c, F_OFD_SETLK, F_WRLCK, 0, 5) == 0); CHECK(lk(b, F_OFD_SETLK, F_WRLCK, 4, 5) == -1 && errno == EAGAIN);
    struct flock l = who(b, F_WRLCK, 0, 1); CHECK(l.l_type == F_WRLCK && l.l_pid == -1);
    close(a); CHECK(lk(b, F_OFD_SETLK, F_WRLCK, 0, 5) == -1); close(c); CHECK(lk(b, F_OFD_SETLK, F_WRLCK, 0, 5) == 0); close(b);

    a = open(F, O_RDONLY); b = open(F, O_RDONLY);
    CHECK(flock(a, LOCK_EX) == 0 && flock(b, LOCK_SH | LOCK_NB) == -1 && errno == EWOULDBLOCK); CHECK(flock(a, LOCK_SH) == 0 && flock(b, LOCK_SH | LOCK_NB) == 0);
    CHECK(flock(a, LOCK_EX | LOCK_NB) == -1); CHECK(flock(b, LOCK_UN) == 0 && flock(a, LOCK_EX | LOCK_NB) == 0); close(a); CHECK(flock(b, LOCK_EX | LOCK_NB) == 0);
    CHECK(flock(b, 3) == -1 && errno == EINVAL); close(b); close(fd); unlink(F);

    char *p = mmap(0, 1L << 34, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); CHECK(p != MAP_FAILED);     /* address space only */
    if (p != MAP_FAILED) {
        char *m = p + (5L << 30); CHECK(mprotect(m, 65536, PROT_READ | PROT_WRITE) == 0); memset(m, 7, 65536);
        CHECK(madvise(m + 4096, 8192, MADV_DONTNEED) == 0); CHECK(m[4095] == 7 && m[4096] == 0 && m[12287] == 0 && m[12288] == 7);      /* given back: zero when touched again */
        m[4096] = 3; CHECK(m[4096] == 3); CHECK(madvise(m + 1, 4096, MADV_DONTNEED) == -1 && errno == EINVAL);
        struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); CHECK(munmap(p, 1L << 34) == 0); clock_gettime(CLOCK_MONOTONIC, &t1);
        CHECK((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 < 15);
    }
    if (!fails) printf("lock_test: ok\n");
    return fails ? 1 : 0;
}
