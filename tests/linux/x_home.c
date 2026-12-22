/* Hard on the home folder, one thing per run (qa/linux/desk/home_*.txt):
 *   kill   programs end in the middle of page faults that write to the disk: the disk goes on for the others
 *   dirs   more folders in one than its link count holds
 *   many   many small files change at once: more than one commit holds
 *   swap   a file in Downloads is replaced while CareOS takes it in: the new one is what stays */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
#define N (72L << 20)
static char *map;
static void *toucher(void *a) { long from = (long)a; for (long i = from; i < N; i += 4 * 4096) map[i] = (char)i; return 0; }
static void t_kill(void) {
    for (int r = 0; r < 6; r++) {
        char name[20]; sprintf(name, "big%d", r % 2);
        pid_t p = fork();
        if (!p) {
            int fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0600); if (fd < 0 || ftruncate(fd, N)) _exit(9);
            map = mmap(0, N, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (map == MAP_FAILED) _exit(8);
            pthread_t t; for (long i = 0; i < 4; i++) pthread_create(&t, 0, toucher, (void *)(i * 4096));
            usleep(100000 + r * 60000); _exit(0);
        }
        long t0 = ms(); int st;
        while (waitpid(p, &st, WNOHANG) == 0) {
            int fd = open("small", O_WRONLY | O_CREAT | O_TRUNC, 0600);
            CHECK(fd >= 0 && write(fd, "x", 1) == 1 && !fsync(fd)); close(fd);
        }
        CHECK(WIFEXITED(st) && !WEXITSTATUS(st));
        int fd = open("small", O_WRONLY); CHECK(!fsync(fd)); close(fd);
        printf("[home] round %d: %ld ms\n", r, ms() - t0); fflush(stdout);
    }
}
static void t_dirs(void) {
    char n[24]; int i, rc = 0;
    CHECK(!mkdir("many", 0755) && !mkdir("extra", 0755));
    for (i = 0; i < 32100 && !rc; i++) { sprintf(n, "many/%d", i); rc = mkdir(n, 0755); }
    printf("[home] %d folders\n", i); CHECK(rc && errno == EMLINK && i > 31000);
    CHECK(rename("extra", "many/extra") && errno == EMLINK);
    struct stat st; CHECK(!stat("many", &st) && st.st_nlink == 32000);
    CHECK(!rmdir("many/7") && !rename("extra", "many/extra"));
}
static void t_many(void) {
    enum { F = 34000 }; char n[24]; static int fd[2200]; int k = 0;
    for (int d = 0; d < 34; d++) { sprintf(n, "d%d", d); CHECK(!mkdir(n, 0755)); }
    for (int i = 0; i < F; i++) { sprintf(n, "d%d/%d", i / 1000, i); int f = open(n, O_CREAT | O_WRONLY, 0600); if (f < 0 || write(f, "a", 1) != 1) { CHECK(!"make"); return; } close(f); }
    sync(); printf("[home] made\n"); fflush(stdout);
    for (int i = 0; i < F; i += 16) { sprintf(n, "d%d/%d", i / 1000, i); int f = open(n, O_WRONLY); if (f < 0 || write(f, "b", 1) != 1) CHECK(!"rewrite"); close(f); k++; }
    (void)fd; printf("[home] %d changed\n", k); fflush(stdout);
    sleep(7);
    int f = open("after", O_CREAT | O_WRONLY, 0600); CHECK(f >= 0 && write(f, "c", 1) == 1 && !fsync(f));
}
static void t_swap(void) {
    char dir[300], b[16]; snprintf(dir, sizeof dir, "%s/Downloads", getenv("HOME")); mkdir(dir, 0755); CHECK(!chdir(dir));
    long t0 = ms(); int bad = 0, i, links = 0;
    for (i = 1; ms() - t0 < 14000; i++) {
        int f = open("new.part", O_CREAT | O_TRUNC | O_WRONLY, 0600); char w[16]; int l = sprintf(w, "%d", i);
        if (f < 0 || write(f, w, l) != l) CHECK(!"write"); close(f);
        struct timespec old[2] = { { time(0) - 60, 0 }, { time(0) - 60, 0 } }; utimensat(AT_FDCWD, "new.part", old, 0);
        rename("new.part", "file.txt");
        usleep(1000 + i % 40 * 1000);
        f = open("file.txt", O_RDONLY); l = f < 0 ? 0 : read(f, b, 15); b[l < 0 ? 0 : l] = 0; close(f);
        if (atoi(b) != i) { if (!bad++) printf("[home] %s instead of %d\n", b, i); }
        struct stat st; links += !lstat("file.txt", &st) && S_ISLNK(st.st_mode);
    }
    printf("[home] %d versions, %d taken in, %d lost\n", i, links, bad); CHECK(!bad);
}
int main(int argc, char **argv) {
    const char *w = argc > 1 ? argv[1] : "";
    char at[300]; snprintf(at, sizeof at, "%s/t", getenv("HOME")); mkdir(at, 0755); CHECK(!chdir(at));
    if (!strcmp(w, "kill")) t_kill(); if (!strcmp(w, "dirs")) t_dirs(); if (!strcmp(w, "many")) t_many(); if (!strcmp(w, "swap")) t_swap();
    printf(fails ? "[home] bad\n" : "[home] good\n");
    return fails != 0;
}
