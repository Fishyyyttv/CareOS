// dynamic
/* Synthesized files: /dev devices, /proc, /sys and the /etc files CareOS
 * writes for its users. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pwd.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)

static int hold[2];
static void *waits(void *a) { char c; if (read(hold[0], &c, 1) < 0) return a; return 0; }
static char text[65536];
static long slurp(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    long n = 0, r;
    while (n < (long)sizeof text - 1 && (r = read(fd, text + n, sizeof text - 1 - n)) > 0) n += r;
    close(fd);
    text[n] = 0;
    return n;
}

int main(int argc, char **argv) {
    (void)argc;
    char b[64];
    int fd = open("/dev/zero", O_RDONLY);
    memset(b, 1, sizeof b);
    CHECK(fd >= 0 && read(fd, b, sizeof b) == sizeof b);
    int allz = 1; for (int i = 0; i < 64; i++) if (b[i]) allz = 0;
    CHECK(allz); close(fd);
    fd = open("/dev/null", O_WRONLY);
    CHECK(fd >= 0 && write(fd, "x", 1) == 1); close(fd);
    fd = open("/dev/null", O_RDONLY);
    CHECK(fd >= 0 && read(fd, b, 4) == 0); close(fd);
    fd = open("/dev/full", O_WRONLY);
    CHECK(fd >= 0 && write(fd, "x", 1) == -1 && errno == ENOSPC); close(fd);
    fd = open("/dev/urandom", O_RDONLY);
    CHECK(fd >= 0 && read(fd, b, 64) == 64); close(fd);
    int same = 1; for (int i = 1; i < 64; i++) if (b[i] != b[0]) same = 0;
    CHECK(!same);
    struct stat st;
    CHECK(stat("/dev/null", &st) == 0 && S_ISCHR(st.st_mode) && major(st.st_rdev) == 1 && minor(st.st_rdev) == 3);
    CHECK(stat("/dev/tty", &st) == 0 && major(st.st_rdev) == 5 && minor(st.st_rdev) == 0);
    fd = open("/dev/tty", O_WRONLY);
    CHECK(fd >= 0 && write(fd, "tty ok\n", 7) == 7); close(fd);

    char exe[256] = {0};
    CHECK(readlink("/proc/self/exe", exe, sizeof exe - 1) > 0 && !strcmp(exe, argv[0]));
    fd = open("/opt/careos-test/hello.txt", O_RDONLY);
    char link[64], tgt[256] = {0};
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    CHECK(fd >= 0 && readlink(link, tgt, sizeof tgt - 1) > 0 && !strcmp(tgt, "/opt/careos-test/hello.txt"));
    close(fd);
    CHECK(slurp("/proc/self/maps") > 0 && strstr(text, exe) && strstr(text, "r-xp"));
    CHECK(strstr(text, "[stack]") != 0);
    CHECK(slurp("/proc/self/status") > 0);
    char want[64]; snprintf(want, sizeof want, "Pid:\t%d\n", getpid());
    CHECK(strstr(text, want) != 0 && strstr(text, "Name:\t") && strstr(text, "VmRSS:"));
    CHECK(slurp("/proc/self/cmdline") > 0 && !strcmp(text, argv[0]));
    CHECK(slurp("/proc/self/comm") > 0 && !strcmp(text, "synth_test\n"));
    CHECK(slurp("/proc/self/stat") > 0 && strstr(text, "(synth_test)"));
    CHECK(slurp("/proc/cpuinfo") > 0 && strstr(text, "processor"));
    CHECK(slurp("/proc/meminfo") > 0 && strstr(text, "MemTotal:"));
    CHECK(slurp("/proc/uptime") > 0 && slurp("/proc/version") > 0 && strstr(text, "Linux version"));
    CHECK(slurp("/proc/mounts") > 0 && strstr(text, " /tmp tmpfs "));
    CHECK(slurp("/proc/sys/kernel/osrelease") > 0);
    struct utsname u; uname(&u);
    char rel[80]; snprintf(rel, sizeof rel, "%s\n", u.release);
    CHECK(!strcmp(text, rel));
    { char want[16]; long n = sysconf(_SC_NPROCESSORS_ONLN); if (n > 1) sprintf(want, "0-%ld\n", n - 1); else strcpy(want, "0\n");
      CHECK(slurp("/sys/devices/system/cpu/online") == (int)strlen(want) && !strcmp(text, want)); }
    CHECK(access("/proc/self/fd", F_OK) == 0 && access("/proc/1234567", F_OK) == -1);

    struct passwd *pw = getpwuid(getuid());
    CHECK(pw && pw->pw_name[0] && pw->pw_dir[0] == '/');
    CHECK(slurp("/etc/resolv.conf") > 0 && strstr(text, "nameserver "));
    CHECK(slurp("/etc/hostname") > 0 && slurp("/etc/machine-id") == 33);
    CHECK(slurp("/etc/os-release") > 0);                 /* the disk's /etc shows through */

    {   /* review 3: /etc lists the disk's names and CareOS's, each once */
        DIR *d = opendir("/etc");
        CHECK(d != 0);
        int npass = 0, osrel = 0, mid = 0, n = 0;
        struct dirent *e;
        errno = 0;
        while (d && (e = readdir(d))) { n++; npass += !strcmp(e->d_name, "passwd"); osrel += !strcmp(e->d_name, "os-release"); mid += !strcmp(e->d_name, "machine-id"); }
        CHECK(errno == 0 && n > 10 && npass == 1 && osrel == 1 && mid == 1);
        if (d) closedir(d);
    }
    {   /* what Chromium's own checks look at */
        struct stat st; pthread_t t;
        CHECK(!stat("/proc/self/task/", &st) && st.st_nlink == 3);
        CHECK(!pipe(hold) && !pthread_create(&t, 0, waits, 0));
        CHECK(!stat("/proc/self/task/", &st) && st.st_nlink == 4);
        close(hold[1]); pthread_join(t, 0);
        CHECK(syscall(SYS_getpgrp, 99999) == getpid());         /* these two take no argument: whatever is there is not one */
        pid_t c = fork();
        if (!c) _exit(syscall(SYS_setsid, 99999) != getpid());
        int how = -1; waitpid(c, &how, 0); CHECK(how == 0);
        int f = creat("/tmp/creat.txt", 0600); CHECK(f >= 0 && write(f, "x", 1) == 1); close(f); unlink("/tmp/creat.txt");
        CHECK(syscall(SYS_creat, "/tmp/creat.txt", 0600) >= 0); unlink("/tmp/creat.txt");
        unsigned h[2] = { 0x20080522, 0 }, v[6] = { 1, 1, 1, 1, 1, 1 };
        CHECK(!syscall(SYS_capget, h, v));
        if (geteuid()) {                                         /* no special rights: none to see, none to get, giving up none is fine */
            CHECK(!(v[0] | v[1] | v[3] | v[4]) && !syscall(SYS_capset, h, v));
            v[0] = v[1] = 1; CHECK(syscall(SYS_capset, h, v) == -1 && errno == EPERM);
        }
        CHECK(slurp("/proc/sys/fs/inotify/max_user_watches") > 0);
    }
    {   /* /proc/self/fd/N leads to the open file itself, also where that has no name */
        int p[2], s[2], m = memfd_create("shared", 0), q; char b[8]; struct stat st;
        CHECK(!pipe(p) && !socketpair(AF_UNIX, SOCK_STREAM, 0, s) && m >= 0 && write(m, "inside", 6) == 6);
        int all[] = { p[0], p[1], s[0], m, epoll_create1(0), eventfd(0, 0) };
        for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) {
            char n[40]; snprintf(n, sizeof n, "/proc/self/fd/%d", all[i]);
            struct stat a; CHECK(!stat(n, &a) && !fstat(all[i], &st) && a.st_mode == st.st_mode && a.st_ino == st.st_ino);
            struct statx x; CHECK(!statx(AT_FDCWD, n, 0, STATX_BASIC_STATS, &x) && x.stx_mode == (unsigned short)st.st_mode);
            CHECK(!lstat(n, &a) && S_ISLNK(a.st_mode));
        }
        char n[40]; snprintf(n, sizeof n, "/proc/self/fd/%d", m);
        CHECK((q = open(n, O_RDONLY)) >= 0 && read(q, b, 8) == 6 && !memcmp(b, "inside", 6) && write(q, "x", 1) == -1);
        close(m); CHECK(stat(n, &st) == -1 && errno == ENOENT);
    }
    printf("synth_test: %d failures\n", fails);
    return fails ? 1 : 0;
}
