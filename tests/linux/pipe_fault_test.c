/* Pipes whose writers hand over file pages nobody has read yet, while others
 * keep the disk busy: every record has to arrive once and whole. */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define REC 4096
#define WRITERS 6
static struct { char p[512]; size_t n; } f[128]; static int nf; static int pp[2]; static volatile int stop;
static struct { const unsigned char *b; size_t recs; uint64_t sum; } w[128]; static int nw; static size_t total;
static uint64_t hash(const unsigned char *b) { uint64_t h = 1469598103934665603ull; for (int i = 0; i < REC; i += 8) { uint64_t v; memcpy(&v, b + i, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; } return h; }
static void scan(const char *d) {
    DIR *D = opendir(d); struct dirent *e; if (!D) return;
    while ((e = readdir(D)) && nf < 128) { struct stat s; snprintf(f[nf].p, sizeof f[0].p, "%s/%s", d, e->d_name); if (!lstat(f[nf].p, &s) && S_ISREG(s.st_mode) && s.st_size > 200000) f[nf++].n = (size_t)s.st_size; }
    closedir(D);
}
static void *writer(void *a) { for (int i = (int)(intptr_t)a; i < nw; i += WRITERS) for (size_t r = 0; r < w[i].recs; r++) if (write(pp[1], w[i].b + r * REC, REC) != REC) { printf("FAIL short write\n"); _exit(1); } return 0; }
static void *disk(void *a) { static __thread char b[65536]; for (int i = (int)(intptr_t)a; i < nf && !stop; i += 2) { int d = open(f[i].p, O_RDONLY); while (d >= 0 && !stop && read(d, b, sizeof b) > 0) { } if (d >= 0) close(d); } return 0; }
int main(void) {
    scan("/usr/lib/x86_64-linux-gnu"); scan("/usr/bin"); if (nf < 8) { printf("pipe_fault_test: no files\n"); return 0; }
    for (int i = 0; i < nf && nw < 24; i += 2) {                 /* the even ones are written, the odd ones only read */
        int d = open(f[i].p, O_RDONLY); size_t n = 4 * REC; void *m = mmap(0, n, PROT_READ, MAP_PRIVATE, d, 0); close(d);
        if (m == MAP_FAILED) continue;
        w[nw].b = m; w[nw].recs = n / REC; total += n / REC; nw++;
    }
    if (pipe(pp)) return 2;
    pthread_t t[WRITERS], q[2]; for (long i = 0; i < 2; i++) pthread_create(&q[i], 0, disk, (void *)(i * 2 + 1)); for (long i = 0; i < WRITERS; i++) pthread_create(&t[i], 0, writer, (void *)i);
    static unsigned char b[REC]; uint64_t got = 0, want = 0;
    for (size_t r = 0; r < total; r++) { size_t k = 0; while (k < REC) { ssize_t n = read(pp[0], b + k, REC - k); if (n <= 0) return 3; k += (size_t)n; } got += hash(b); }
    for (int i = 0; i < WRITERS; i++) pthread_join(t[i], 0);
    stop = 1; for (int i = 0; i < 2; i++) pthread_join(q[i], 0);
    for (int i = 0; i < nw; i++) for (size_t r = 0; r < w[i].recs; r++) want += hash(w[i].b + r * REC);
    fcntl(pp[0], F_SETFL, O_NONBLOCK); ssize_t left = read(pp[0], b, 1);
    if (got != want || left != -1) { printf("FAIL %zu records: %s, %zd left over\n", total, got == want ? "right" : "garbled", left); return 1; }
    printf("pipe_fault_test: ok\n"); return 0;
}
