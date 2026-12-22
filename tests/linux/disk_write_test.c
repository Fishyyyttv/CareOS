/* The home folder is on the disk: everything a program does with files there,
 * and that it is still there later.
 *   (nothing)       all of it once, in $HOME/dw; removed again
 *   hammer DIR      (in $HOME) save files the careful way, for ever; "[d] N" once save N is on the disk
 *   check DIR N     after a power cut: every save up to N is there, whole
 *   fill DIR        until the disk is full, and what is said then
 * Passes on Linux too. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <pthread.h>
#include <ftw.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
#define SLOTS 30

static unsigned size_of(unsigned n) { return n % 7 == 0 ? 300000 + n * 977 % 200000 : n * 7919 % 30000; }
static void pattern(unsigned char *b, unsigned n, unsigned len) { unsigned x = n * 2654435761u + 1; for (unsigned i = 0; i < len; i++) { x = x * 1103515245u + 12345; b[i] = (unsigned char)(x >> 16); } }
static unsigned char a[600000], b[600000];

static int save(const char *dir, unsigned n) {
    char t[300], p[300]; snprintf(t, sizeof t, "%s/f%u.tmp", dir, n % SLOTS); snprintf(p, sizeof p, "%s/f%u", dir, n % SLOTS);
    unsigned len = size_of(n);
    pattern(a, n, len);
    int fd = open(t, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0) return -1;
    if (write(fd, &n, 4) != 4) return -1;
    for (unsigned at = 0; at < len;) { unsigned k = len - at < 7000 ? len - at : 7000; if (write(fd, a + at, k) != (ssize_t)k) return -1; at += k; }
    if (fsync(fd) || close(fd) || rename(t, p)) return -1;
    fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0 || fsync(fd)) return -1;
    return close(fd);
}
static int hammer(const char *dir) {
    mkdir(dir, 0700);
    for (unsigned n = 1;; n++) { if (save(dir, n)) { printf("FAIL save %u (errno %d)\n", n, errno); return 1; } printf("[d] %u\n", n); fflush(stdout); }
}
static int check(const char *dir, unsigned last) {
    unsigned newest = 0, files = 0;
    for (unsigned s = 0; s < SLOTS; s++) {
        char p[300]; snprintf(p, sizeof p, "%s/f%u", dir, s);
        unsigned want = last >= s ? last - (last - s) % SLOTS : 0, n = 0;
        int fd = open(p, O_RDONLY);
        if (fd < 0) { if (want) { printf("FAIL slot %u is missing\n", s); fails++; } continue; }
        files++;
        CHECK(read(fd, &n, 4) == 4 && n % SLOTS == s);
        if (n < want) { printf("FAIL slot %u has save %u, not %u\n", s, n, want); fails++; }
        ssize_t len = read(fd, b, sizeof b); pattern(a, n, size_of(n));
        if (len != (ssize_t)size_of(n) || memcmp(a, b, len)) { printf("FAIL save %u is not whole\n", n); fails++; }
        if (n > newest) newest = n;
        close(fd);
    }
    printf("[d] checked %u files, newest %u, told of %u: %s\n", files, newest, last, fails ? "bad" : "good");
    return fails != 0;
}
static int fill(const char *dir) {
    char p[300]; snprintf(p, sizeof p, "%s/fill", dir); mkdir(dir, 0700);
    int fd = open(p, O_CREAT | O_TRUNC | O_RDWR, 0600); unsigned long long at = 0; ssize_t r;
    struct statvfs v0, v; CHECK(!fsync(fd) && !statvfs(dir, &v0));
    memset(a, 0x5a, sizeof a);
    while ((r = write(fd, a, 524288)) > 0) { at += r; if (r < 524288) break; }
    CHECK(write(fd, a, 524288) < 0 && errno == ENOSPC);
    CHECK(!fsync(fd) && !statvfs(dir, &v) && v.f_bfree < 1100);
    CHECK(at / 4096 > v0.f_bfree * 99 / 100);
    CHECK(pread(fd, b, 4096, at - 4096) == 4096 && !memcmp(a, b, 4096));
    CHECK(pwrite(fd, "over", 4, 100) == 4);                /* what has its place can still change */
    CHECK(!close(fd) && !unlink(p)); sync();
    CHECK(!save(dir, 7));                                   /* and there is room again */
    printf("[d] filled %llu MB: %s\n", at >> 20, fails ? "bad" : "good");
    return fails != 0;
}

static volatile int stop;
static void *reader(void *arg) {                            /* each record is one letter all through */
    int fd = *(int *)arg; static unsigned char r[4096]; long bad = 0;
    while (!stop) for (int i = 0; i < 16; i++) if (pread(fd, r, 4096, i * 4096) == 4096) for (int k = 0; k < 4096; k += 512) if (r[k] < 'a' || r[k] > 'z') bad++;
    return (void *)bad;
}
static int listed(const char *dir, const char *name) {
    DIR *d = opendir(dir); int n = 0; struct dirent *e;
    if (!d) return -1;
    while ((e = readdir(d))) if (name ? !strcmp(e->d_name, name) : e->d_name[0] != '.') n++;
    closedir(d);
    return n;
}
static void all(void) {
    struct stat st, s2; char n[64]; int fd, f2;
    fd = open("one", O_CREAT | O_EXCL | O_RDWR, 0640);
    CHECK(fd >= 0 && write(fd, "hello", 5) == 5 && !fstat(fd, &st) && st.st_size == 5 && (st.st_mode & 07777) == 0640 && st.st_nlink == 1 && st.st_uid == geteuid());
    CHECK(open("one", O_CREAT | O_EXCL | O_RDWR, 0640) < 0 && errno == EEXIST);
    CHECK(!link("one", "two") && !stat("two", &s2) && s2.st_ino == st.st_ino && s2.st_nlink == 2);
    CHECK(!unlink("one") && !fstat(fd, &st) && st.st_nlink == 1 && access("one", F_OK) < 0 && errno == ENOENT);
    CHECK(!unlink("two") && !fsync(fd) && pread(fd, n, 5, 0) == 5 && !memcmp(n, "hello", 5));      /* open without a name */
    CHECK(pwrite(fd, "J", 1, 0) == 1 && !fsync(fd) && pread(fd, n, 5, 0) == 5 && !memcmp(n, "Jello", 5) && !close(fd));
    /* sparse, far, cut and grown */
    CHECK((fd = open("far", O_CREAT | O_RDWR, 0600)) >= 0 && pwrite(fd, "end", 3, 5000000000LL) == 3 && !fstat(fd, &st) && st.st_size == 5000000003LL);
    CHECK(pread(fd, b, 4096, 4999999000LL) == 1003 && b[0] == 0 && !memcmp(b + 1000, "end", 3));
    CHECK(pwrite(fd, "0123456789", 10, 4090) == 10 && !ftruncate(fd, 4095) && !ftruncate(fd, 9000) && pread(fd, b, 9000, 0) == 9000);
    CHECK(!memcmp(b + 4090, "01234", 5) && b[4095] == 0 && b[4096] == 0 && b[4099] == 0);
    CHECK(!fsync(fd) && !ftruncate(fd, 0) && !fstat(fd, &st) && st.st_size == 0 && !close(fd) && !unlink("far"));
    /* folders */
    CHECK(!mkdir("d", 0755) && !mkdir("d/e", 0700) && !stat("d", &st) && st.st_nlink == 3 && rmdir("d") < 0 && errno == ENOTEMPTY);
    CHECK(rename("d", "d/e/x") < 0 && errno == EINVAL);
    CHECK(!mkdir("g", 0755) && !rename("d/e", "g/e") && !stat("d", &st) && st.st_nlink == 2 && !stat("g/e/..", &s2) && !stat("g", &st) && s2.st_ino == st.st_ino && st.st_nlink == 3);
    CHECK(!rename("d", "g/e") && !rmdir("g/e") && !rmdir("g"));                                    /* over an empty one */
    CHECK(!symlink("nowhere/at/all", "sl") && readlink("sl", n, sizeof n) == 14 && !memcmp(n, "nowhere/at/all", 14) && !unlink("sl"));
    CHECK(unlink("sl") < 0 && errno == ENOENT);
    mkdir("many", 0755);
    for (int i = 0; i < 400; i++) { snprintf(n, sizeof n, "many/some-file-of-many-%d", i); f2 = open(n, O_CREAT | O_WRONLY, 0600); CHECK(f2 >= 0 && write(f2, n, strlen(n)) > 0 && !close(f2)); }
    CHECK(listed("many", 0) == 400 && listed("many", "some-file-of-many-399") == 1);
    DIR *d = opendir("many"); struct dirent *e; int gone = 0;                                        /* deleted while listed, as rm -r does */
    while ((e = readdir(d))) if (e->d_name[0] != '.') { snprintf(n, sizeof n, "many/%.50s", e->d_name); CHECK(!unlink(n)); gone++; }
    closedir(d);
    CHECK(gone == 400 && listed("many", 0) == 0 && !rmdir("many"));
    /* careful saving, and a look past what is in memory */
    for (unsigned i = 1; i <= 8; i++) CHECK(!save(".", i));
    sync();
    for (unsigned i = 1; i <= 8; i++) { snprintf(n, sizeof n, "f%u", i); unsigned k = 0; f2 = open(n, O_RDONLY); pattern(a, i, size_of(i)); CHECK(read(f2, &k, 4) == 4 && k == i && read(f2, b, sizeof b) == (ssize_t)size_of(i) && !memcmp(a, b, size_of(i))); close(f2); unlink(n); }
    /* a shared mapping is the file */
    CHECK((fd = open("map", O_CREAT | O_RDWR, 0600)) >= 0 && !ftruncate(fd, 40000));
    char *m = mmap(0, 40000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED);
    if (m != MAP_FAILED) {
        strcpy(m + 9000, "through the map");
        CHECK(pread(fd, n, 16, 9000) == 16 && !strcmp(n, "through the map") && pwrite(fd, "back", 4, 9100) == 4 && !memcmp(m + 9100, "back", 4));
        CHECK(!msync(m, 40000, MS_SYNC) && msync(m + 1, 10, MS_SYNC) < 0 && errno == EINVAL);
        pid_t p = fork();
        if (!p) { int f = open("map", O_RDWR); char *k = mmap(0, 40000, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); k[20000] = 'c'; _exit(k[9000] != 't'); }
        int ws = 1; CHECK(waitpid(p, &ws, 0) == p && ws == 0 && m[20000] == 'c');
        strcpy(m + 30000, "last words"); munmap(m, 40000);                                         /* no msync: it is the file all the same */
        CHECK(pread(fd, n, 11, 30000) == 11 && !strcmp(n, "last words"));
        char *q = mmap(0, 40000, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        q[9000] = 'T'; CHECK(pread(fd, n, 1, 9000) == 1 && n[0] == 't'); munmap(q, 40000);
    }
    close(fd); unlink("map");
    /* reading and writing at once */
    pthread_t t; void *bad; CHECK((fd = open("rw", O_CREAT | O_RDWR, 0600)) >= 0);
    memset(a, 'a', 65536); CHECK(pwrite(fd, a, 65536, 0) == 65536);
    pthread_create(&t, 0, reader, &fd);
    for (int i = 0; i < 300; i++) { memset(a, 'a' + i % 26, 4096); CHECK(pwrite(fd, a, 4096, i % 16 * 4096) == 4096); if (i % 50 == 0) CHECK(!fdatasync(fd)); }
    stop = 1; pthread_join(t, &bad); CHECK(!bad); close(fd); unlink("rw");
    CHECK(!posix_fallocate((fd = open("pre", O_CREAT | O_RDWR, 0600)), 0, 100000) && !fstat(fd, &st) && st.st_size == 100000 && !close(fd) && !unlink("pre"));
    struct timespec ts[2] = { { 1000000000, 0 }, { 1100000000, 0 } };
    CHECK((fd = open("when", O_CREAT | O_RDWR, 0600)) >= 0 && !futimens(fd, ts) && !fchmod(fd, 0444) && !stat("when", &st) && st.st_mtime == 1100000000 && (st.st_mode & 0777) == 0444 && !close(fd) && !unlink("when"));
    CHECK(listed(".", 0) == 0);
}
static int away(const char *p, const struct stat *st, int t, struct FTW *w) { (void)st; (void)t; (void)w; return remove(p); }
int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    CHECK(home && !chdir(home));
    if (argc == 3 && !strcmp(argv[1], "hammer")) return hammer(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "check")) return check(argv[2], (unsigned)atoi(argv[3]));
    if (argc == 3 && !strcmp(argv[1], "fill")) return fill(argv[2]);
    nftw("dw", away, 16, FTW_DEPTH | FTW_PHYS);              /* left by a run that was cut off */
    CHECK(!mkdir("dw", 0700) && !chdir("dw"));
    if (!fails) all();
    CHECK(!chdir("..") && !rmdir("dw"));
    return fails != 0;
}
