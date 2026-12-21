/* The guest file layer over the Linux disk: symlinks, physical "..", 64-bit
 * offsets and sizes, holes, a 3000-entry (htree) directory, openat, mounts.
 * Fixtures: tools/linux-root/build.sh (/opt/careos-test). */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); return __LINE__ % 200 + 1; } } while (0)

static int slurp(const char *p, char *buf, int cap) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, cap - 1);
    close(fd);
    if (n >= 0) buf[n] = 0;
    return n;
}

int main(void) {
    char b[256];
    const char *hello = "hello from the linux disk\n";
    CHECK(chdir("/opt/careos-test") == 0);
    CHECK(slurp("hello.txt", b, sizeof b) == 26 && !strcmp(b, hello));
    CHECK(slurp("chain1", b, sizeof b) == 26 && !strcmp(b, hello));          /* two relative links */
    CHECK(slurp("abs", b, sizeof b) == 26);                                  /* absolute link, guest root */
    CHECK(readlink("chain1", b, sizeof b) == 6 && !memcmp(b, "chain2", 6));
    ssize_t n = readlink("longlink", b, sizeof b);                            /* slow symlink */
    CHECK(n > 60 && !memcmp(b, "../careos-test/./", 17));
    CHECK(readlink("hello.txt", b, sizeof b) == -1 && errno == EINVAL);
    CHECK(open("loop1", O_RDONLY) == -1 && errno == ELOOP);
    CHECK(open("hello.txt/", O_RDONLY) == -1 && errno == ENOTDIR);
    CHECK(open("hello.txt/x", O_RDONLY) == -1 && errno == ENOTDIR);
    CHECK(open("nothere/x", O_RDONLY) == -1 && errno == ENOENT);
    CHECK(open("", O_RDONLY) == -1 && errno == ENOENT);

    struct stat st, su, sr, srp;
    CHECK(stat("/usr", &su) == 0 && S_ISDIR(su.st_mode));
    CHECK(stat("dirlink/..", &st) == 0 && st.st_ino == su.st_ino);          /* physical .. */
    CHECK(stat("dirlink/", &st) == 0 && S_ISDIR(st.st_mode));                 /* trailing slash follows */
    CHECK(lstat("dirlink", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(lstat("abs", &st) == 0 && S_ISLNK(st.st_mode) && st.st_size == 26);
    CHECK(stat("abs", &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 26);
    CHECK(fstatat(AT_FDCWD, "abs", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
    CHECK(stat("/", &sr) == 0 && stat("/..", &srp) == 0 && sr.st_ino == srp.st_ino);
    CHECK(stat("/../../opt/careos-test/hello.txt", &st) == 0 && st.st_size == 26);

    CHECK(chdir("dirlink") == 0);
    CHECK(getcwd(b, sizeof b) && !strcmp(b, "/usr/share"));
    CHECK(chdir("..") == 0 && getcwd(b, sizeof b) && !strcmp(b, "/usr"));
    CHECK(chdir("/opt/careos-test") == 0);

    int fd = open("big", O_RDONLY);
    CHECK(fd >= 0);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 5LL << 30);
    CHECK(pread(fd, b, 3, (4LL << 30) + 4096) == 3 && !memcmp(b, "FAR", 3));
    memset(b, 1, 64);
    CHECK(pread(fd, b, 64, 1LL << 30) == 64);
    for (int i = 0; i < 64; i++) CHECK(b[i] == 0);                            /* a hole */
    CHECK(lseek(fd, -2, SEEK_END) == (5LL << 30) - 2 && read(fd, b, 8) == 2);
    CHECK(read(fd, b, 8) == 0);
    close(fd);

    int dfd = open("many", O_RDONLY | O_DIRECTORY);
    CHECK(dfd >= 0);
    static unsigned char seen[3000];
    int total = 0, bad = 0;
    char dents[4096];
    for (;;) {
        long r = syscall(SYS_getdents64, dfd, dents, sizeof dents);
        CHECK(r >= 0);
        if (r == 0) break;
        for (long off = 0; off < r;) {
            struct { unsigned long long ino; long long off; unsigned short reclen; unsigned char type; char name[]; } *d = (void *)(dents + off);
            total++;
            if (d->name[0] == 'f') {
                int k = atoi(d->name + 1);
                if (k < 0 || k >= 3000 || seen[k]++ || d->type != DT_REG) bad++;
            }
            off += d->reclen;
        }
    }
    CHECK(total == 3002 && bad == 0);
    for (int k = 0; k < 3000; k++) CHECK(seen[k] == 1);
    CHECK(fstatat(dfd, "f2999", &st, 0) == 0 && S_ISREG(st.st_mode) && st.st_size == 0);
    int f2 = openat(dfd, "../hello.txt", O_RDONLY);
    CHECK(f2 >= 0 && read(f2, b, 5) == 5 && !memcmp(b, "hello", 5));
    close(f2); close(dfd);

    DIR *d = opendir("/careos/System/linux");                                 /* the CareOS VFS, mounted */
    CHECK(d != NULL);
    int any = 0; struct dirent *e;
    while ((e = readdir(d))) if (!strcmp(e->d_name, "vfs_test")) any = 1;
    closedir(d);
    CHECK(any);
    CHECK(stat("/careos/System/linux/..", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(open("/careos/../opt/careos-test/hello.txt", O_RDONLY) >= 0);       /* .. out of a mount */
    CHECK(stat("/usr/bin/python3", &st) == 0 && S_ISREG(st.st_mode));         /* python3 -> python3.13 */
    CHECK(access("/usr/bin/ls", X_OK) == 0);
    if (getuid() != 0) CHECK(access("/root", R_OK) == -1 && errno == EACCES);   /* 0700, root's */
    puts("PASS");
    return 0;
}
