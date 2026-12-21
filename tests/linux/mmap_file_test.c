// dynamic
#define _GNU_SOURCE
/* File mappings through the page cache: private copies stay private, bytes
 * past EOF are zero, offsets past 4 GiB, many threads faulting one uncached
 * page, munmap racing a fault, and a forked child reading a mapping. */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/sysinfo.h>


static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)

#define HELLO "hello from the linux disk\n"
#define GiB (1024L * 1024 * 1024)

static int bigfd;
static volatile int go;
static int zeroes[8];

static void *toucher(void *arg) {
    long i = (long)arg;
    char *p = mmap(0, 4096, PROT_READ, MAP_PRIVATE, bigfd, 3 * GiB);
    if (p == MAP_FAILED) return 0;
    while (!go) sched_yield();
    int z = 1;
    for (int k = 0; k < 4096; k++) if (p[k]) z = 0;
    zeroes[i] = z;
    munmap(p, 4096);
    return 0;
}

static char *racing;
static volatile int stop;
static volatile unsigned rounds;
static void *reader(void *arg) {                  /* the range stays mapped: only what backs it changes */
    (void)arg;
    for (unsigned k = 0; !stop; k++) { volatile char c = racing[4096 * (k & 3)]; (void)c; rounds++; if ((k & 63) == 63) sched_yield(); }   /* mapped already: nothing to race with */
    return 0;
}

int main(void) {
    setvbuf(stdout, 0, _IONBF, 0);                   /* a timed-out run still shows how far it got */
    int fd = open("/opt/careos-test/hello.txt", O_RDONLY);
    CHECK(fd >= 0);
    char *a = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    char *b = mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    CHECK(a != MAP_FAILED && b != MAP_FAILED);
    CHECK(!memcmp(a, HELLO, sizeof HELLO - 1) && !memcmp(b, HELLO, sizeof HELLO - 1));
    int past = 1;
    for (int k = sizeof HELLO - 1; k < 4096; k++) if (b[k]) past = 0;
    CHECK(past);                                                        /* zeroes past EOF */
    a[0] = 'J';                                                         /* a private copy */
    CHECK(a[0] == 'J' && b[0] == 'h');
    char buf[8] = {0};
    CHECK(pread(fd, buf, 5, 0) == 5 && !memcmp(buf, "hello", 5));
    char *c = mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);             /* a fresh mapping: the file, unchanged */
    CHECK(c != MAP_FAILED && c[0] == 'h');
    CHECK(mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED);   /* no write-back here */

    pid_t pid = fork();
    if (pid == 0) _exit(b[0] == 'h' && a[0] == 'J' ? 0 : 1);           /* the child sees the same mappings */
    int st = 0;
    CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    munmap(a, 4096); munmap(b, 4096); munmap(c, 4096);
    close(fd);

    bigfd = open("/opt/careos-test/big", O_RDONLY);
    CHECK(bigfd >= 0);
    char *far = mmap(0, 8192, PROT_READ, MAP_PRIVATE, bigfd, 4 * GiB);   /* offset past 32 bits */
    CHECK(far != MAP_FAILED && !memcmp(far + 4096, "FAR", 3) && far[0] == 0);
    munmap(far, 8192);

    /* Read faults share the page cache's frames: a second mapping of 8 MiB
     * already in the cache costs page tables, not another 8 MiB. */
    long n8 = 8L << 20;
    volatile char *m1 = mmap(0, n8, PROT_READ, MAP_PRIVATE, bigfd, 1 * GiB);
    volatile char *m2 = mmap(0, n8, PROT_READ, MAP_PRIVATE, bigfd, 1 * GiB);
    CHECK(m1 != MAP_FAILED && m2 != MAP_FAILED);
    for (long k = 0; k < n8; k += 4096) (void)m1[k];                   /* fills the cache */
    struct sysinfo s0, s1;
    sysinfo(&s0);
    for (long k = 0; k < n8; k += 4096) (void)m2[k];
    sysinfo(&s1);
    long used = (long)s0.freeram - (long)s1.freeram;
    CHECK(used < (2L << 20));
    if (used >= (2L << 20)) printf("second mapping took %ld KiB\n", used >> 10);
    munmap((void *)m1, n8); munmap((void *)m2, n8);

    pthread_t t[8];                                                     /* one uncached page, eight faults at once */
    for (long i = 0; i < 8; i++) pthread_create(&t[i], 0, toucher, (void *)i);
    go = 1;
    for (int i = 0; i < 8; i++) pthread_join(t[i], 0);
    int allz = 1;
    for (int i = 0; i < 8; i++) if (!zeroes[i]) allz = 0;
    CHECK(allz);

    /* The mapping is replaced (munmap + map as one MAP_FIXED step) while another
     * thread faults its pages: a fault must re-check the region after its I/O. */
    racing = mmap(0, 4096 * 4, PROT_READ, MAP_PRIVATE, bigfd, 2 * GiB);
    CHECK(racing != MAP_FAILED);
    pthread_t r;
    pthread_create(&r, 0, reader, 0);
    for (int i = 0; i < 200; i++) {
        void *p = (i & 1) ? mmap(racing, 4096 * 4, PROT_READ, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0)
                          : mmap(racing, 4096 * 4, PROT_READ, MAP_PRIVATE | MAP_FIXED, bigfd, (long)(i % 16) * 4096 * 4 + 2 * GiB);
        if (p != racing) { CHECK(0); break; }
        sched_yield();
    }
    stop = 1;
    pthread_join(r, 0);
    munmap(racing, 4096 * 4);
    close(bigfd);

    {   /* mremap: shrink keeps the head; growing in place keeps the data; moving is refused */
        char *m = mmap(0, 4 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        CHECK(m != MAP_FAILED);
        memset(m, 'q', 4 * 4096);
        munmap(m + 2 * 4096, 2 * 4096);                    /* room after the first two pages */
        CHECK(mremap(m, 2 * 4096, 4096, 0) == m && m[0] == 'q');
        char *g = mremap(m, 4096, 3 * 4096, 0);
        CHECK(g == m && m[0] == 'q' && m[4096] == 0 && m[2 * 4096] == 0);
        char *blk = mmap(m + 3 * 4096, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        CHECK(blk == m + 3 * 4096);
        CHECK(mremap(m, 3 * 4096, 8 * 4096, 0) == MAP_FAILED);              /* blocked, may not move */
        CHECK(mremap((char *)m + 1, 4096, 4096, 0) == MAP_FAILED);
        munmap(m, 4 * 4096);
    }
    {   /* review 4: reading a hole costs no cache frames */
        struct sysinfo s0, s1; char hb[65536];
        sysinfo(&s0);
        for (long off = 0; off < (32L << 20); off += sizeof hb) pread(bigfd, hb, sizeof hb, 3 * GiB + (512L << 20) + off);
        sysinfo(&s1);
        long used = (long)s0.freeram - (long)s1.freeram;
        CHECK(used < (4L << 20));
        if (used >= (4L << 20)) printf("holes took %ld KiB\n", used >> 10);
    }
    {   /* review 2: a fault that waits for a page while its region is replaced keeps the file alive */
        for (int it = 0; it < 40; it++) {
            int tf = open("/tmp/t_race", O_RDWR | O_CREAT | O_TRUNC, 0600);
            char pg[4096]; memset(pg, 'r', sizeof pg);
            for (int k = 0; k < 4; k++) pwrite(tf, pg, sizeof pg, k * 4096L);
            char *tm = mmap(0, 4 * 4096, PROT_READ, MAP_SHARED, tf, 0);
            close(tf); unlink("/tmp/t_race");                        /* the mapping holds the only reference */
            CHECK(tm != MAP_FAILED);
            racing = tm; stop = 0;
            unsigned r0 = rounds;
            pthread_t rt; pthread_create(&rt, 0, reader, 0);
            while (rounds - r0 < (unsigned)(it % 5)) sched_yield();   /* replace it after a few of the reader's touches */
            mmap(tm, 4 * 4096, PROT_READ, MAP_PRIVATE | MAP_FIXED | MAP_ANONYMOUS, -1, 0);
            stop = 1; pthread_join(rt, 0);
            munmap(tm, 4 * 4096);
        }
    }
    printf("mmap_file_test: %d failures\n", fails);
    return fails ? 1 : 0;
}
