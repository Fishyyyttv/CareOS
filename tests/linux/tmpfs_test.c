/* tmpfs and the write side: /tmp, /dev/shm and $HOME are writable; the disk
 * is not. Everything made here is removed again (the selftest leak loop runs
 * this repeatedly). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/sysinfo.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)

static int listed(const char *dir, const char *name) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d))) if (!strcmp(e->d_name, name)) found = 1;
    closedir(d);
    return found;
}

int main(void) {
    enum { BIG = (1 << 20) + 3 };
    static unsigned char w[BIG], r[BIG];
    for (int i = 0; i < BIG; i++) w[i] = (unsigned char)(i * 7 + i / 4096);

    int fd = open("/tmp/t_big", O_CREAT | O_RDWR | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK(write(fd, w, BIG) == BIG);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == BIG && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0644);
    CHECK(pread(fd, r, BIG, 0) == BIG && !memcmp(w, r, BIG));
    CHECK(pwrite(fd, "XY", 2, 10) == 2);
    CHECK(pread(fd, r, 2, 10) == 2 && r[0] == 'X' && r[1] == 'Y');
    close(fd);
    CHECK(open("/tmp/t_big", O_CREAT | O_EXCL | O_WRONLY, 0644) == -1 && errno == EEXIST);

    fd = open("/tmp/t_app", O_CREAT | O_WRONLY | O_APPEND, 0600);
    CHECK(fd >= 0 && write(fd, "ab", 2) == 2);
    CHECK(lseek(fd, 0, SEEK_SET) == 0 && write(fd, "cd", 2) == 2);   /* O_APPEND: still at the end */
    close(fd);
    char b[16] = {0};
    fd = open("/tmp/t_app", O_RDWR);
    CHECK(fd >= 0 && read(fd, b, sizeof b) == 4 && !memcmp(b, "abcd", 4));
    CHECK(ftruncate(fd, 10000) == 0 && fstat(fd, &st) == 0 && st.st_size == 10000);
    CHECK(pread(fd, b, 4, 8000) == 4 && !memcmp(b, "\0\0\0\0", 4));             /* grows with zeroes */
    CHECK(ftruncate(fd, 2) == 0 && fstat(fd, &st) == 0 && st.st_size == 2);
    CHECK(ftruncate(fd, 4) == 0 && pread(fd, b, 4, 0) == 4 && !memcmp(b, "ab\0\0", 4));   /* shrink dropped "cd" */
    close(fd);

    CHECK(rename("/tmp/t_app", "/tmp/t_big") == 0);                              /* over an existing file */
    CHECK(stat("/tmp/t_big", &st) == 0 && st.st_size == 4 && listed("/tmp", "t_app") == 0);

    fd = open("/tmp/t_big", O_RDONLY);                                            /* unlink while open */
    CHECK(unlink("/tmp/t_big") == 0);
    CHECK(read(fd, b, 4) == 4 && !memcmp(b, "ab", 2));
    CHECK(listed("/tmp", "t_big") == 0 && stat("/tmp/t_big", &st) == -1 && errno == ENOENT);
    close(fd);

    CHECK(mkdir("/tmp/t_d", 0755) == 0 && mkdir("/tmp/t_d", 0755) == -1 && errno == EEXIST);
    fd = open("/tmp/t_d/f", O_CREAT | O_WRONLY, 0644);
    CHECK(fd >= 0); close(fd);
    CHECK(rmdir("/tmp/t_d") == -1 && errno == ENOTEMPTY);
    CHECK(symlink("t_d/f", "/tmp/t_l") == 0);
    fd = open("/tmp/t_l", O_WRONLY);
    CHECK(fd >= 0 && write(fd, "via", 3) == 3); close(fd);
    CHECK(stat("/tmp/t_d/f", &st) == 0 && st.st_size == 3);
    CHECK(lstat("/tmp/t_l", &st) == 0 && S_ISLNK(st.st_mode));
    char lt[32] = {0};
    CHECK(readlink("/tmp/t_l", lt, sizeof lt) == 5 && !strcmp(lt, "t_d/f"));
    CHECK(unlink("/tmp/t_l") == 0 && unlink("/tmp/t_d/f") == 0 && rmdir("/tmp/t_d") == 0);
    CHECK(chmod("/tmp", 01777) == 0 || errno == EPERM);

    CHECK(open("/opt/careos-test/x", O_CREAT | O_WRONLY, 0644) == -1 && errno == EROFS);
    CHECK(mkdir("/opt/careos-test/d", 0755) == -1 && errno == EROFS);
    CHECK(unlink("/opt/careos-test/hello.txt") == -1 && errno == EROFS);
    CHECK(rename("/tmp", "/run/x") == -1);

    fd = open("/dev/shm/t_shm", O_CREAT | O_RDWR, 0600);                         /* shared memory */
    CHECK(fd >= 0 && ftruncate(fd, 8192) == 0);
    char *m = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED);
    pid_t pid = fork();
    if (pid == 0) { m[4096] = 'K'; m[0] = 'k'; _exit(0); }
    int ws = 0;
    CHECK(waitpid(pid, &ws, 0) == pid && WIFEXITED(ws));
    CHECK(m[0] == 'k' && m[4096] == 'K');
    CHECK(pread(fd, b, 1, 4096) == 1 && b[0] == 'K');                            /* the file is the mapping */
    munmap(m, 8192); close(fd);
    CHECK(unlink("/dev/shm/t_shm") == 0);

    const char *home = getenv("HOME");
    CHECK(home && home[0] == '/');
    if (home) {
        char p[256]; snprintf(p, sizeof p, "%s/.t_home", home);
        fd = open(p, O_CREAT | O_WRONLY, 0600);
        CHECK(fd >= 0 && write(fd, "h", 1) == 1); close(fd);
        CHECK(unlink(p) == 0);
    }
    mode_t old = umask(077);
    fd = open("/tmp/t_um", O_CREAT | O_WRONLY, 0666);
    CHECK(fd >= 0 && fstat(fd, &st) == 0 && (st.st_mode & 0777) == 0600); close(fd);
    umask(old);
    CHECK(unlink("/tmp/t_um") == 0);
    CHECK(fsync(1) == 0 || errno == EINVAL);

    {   /* review 5: a far sparse write costs pages, not an index sized by the offset */
        struct sysinfo s0, s1; sysinfo(&s0);
        int sf = open("/tmp/t_sparse", O_RDWR | O_CREAT | O_TRUNC, 0600);
        CHECK(sf >= 0 && pwrite(sf, "x", 1, 256LL << 30) == 1 && pwrite(sf, "y", 1, 400LL << 30) == 1);
        char c = 0; struct stat st;
        CHECK(pread(sf, &c, 1, 256LL << 30) == 1 && c == 'x' && fstat(sf, &st) == 0 && st.st_size == (400LL << 30) + 1);
        CHECK(pread(sf, &c, 1, 300LL << 30) == 1 && c == 0);
        CHECK(pwrite(sf, "z", 1, (1LL << 40) - 8192) == 1);         /* near the 1 TiB limit (a dense index would be 1 GiB) */
        CHECK(pread(sf, &c, 1, (1LL << 40) - 8192) == 1 && c == 'z');
        sysinfo(&s1);
        CHECK((long)s0.freeram - (long)s1.freeram < (16L << 20));
        close(sf); CHECK(unlink("/tmp/t_sparse") == 0);
    }
    {   /* review 6: a dirfd keeps naming the directory it was opened on, not a path a symlink can take over */
        CHECK(mkdir("/tmp/t_ra", 0755) == 0 && mkdir("/tmp/t_ra/sub", 0755) == 0 && mkdir("/tmp/t_rb", 0755) == 0);
        int dfd = open("/tmp/t_ra/sub", O_RDONLY | O_DIRECTORY);
        CHECK(dfd >= 0);
        CHECK(rename("/tmp/t_ra/sub", "/tmp/t_ra/sub2") == 0 && symlink("/tmp/t_rb", "/tmp/t_ra/sub") == 0);
        int nf = openat(dfd, "f", O_WRONLY | O_CREAT, 0644);
        CHECK(access("/tmp/t_rb/f", F_OK) == -1);
        if (nf >= 0) { close(nf); CHECK(unlink("/tmp/t_ra/sub2/f") == 0); }
        close(dfd);
        unlink("/tmp/t_rb/f");
        CHECK(unlink("/tmp/t_ra/sub") == 0 && rmdir("/tmp/t_ra/sub2") == 0 && rmdir("/tmp/t_ra") == 0 && rmdir("/tmp/t_rb") == 0);
    }
    printf("tmpfs_test: %d failures\n", fails);
    return fails ? 1 : 0;
}
