// fixed
/* A program built for one address (no PIE), in the low memory where such programs live:
 * everything it hands to the kernel from there must work as it does from anywhere else. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <linux/futex.h>
static volatile int fails;              /* or it is counted before the fault */
#define V(x) (*(volatile char *)&(x))
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
static char page[3 * 4096] __attribute__((aligned(4096))) = "text in the file";
static char big[1 << 20], stack2[65536] __attribute__((aligned(16)));
static atomic_uint word; static atomic_int seen;
static sigjmp_buf back; static void *volatile fault_at; static volatile char *volatile sp_was;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; static long sum;
static void on_fault(int s, siginfo_t *i, void *u) { char here; (void)s; (void)u; fault_at = i->si_addr; sp_was = &here; siglongjmp(back, 1); }
static void *add(void *a) { for (int i = 0; i < 20000; i++) { pthread_mutex_lock(&lock); sum++; pthread_mutex_unlock(&lock); } return a; }
static void *sleeper(void *a) { while (!atomic_load(&word)) syscall(SYS_futex, &word, FUTEX_WAIT_PRIVATE, 0, 0, 0, 0); seen++; return a; }
int main(int argc, char **argv) {
    setvbuf(stdout, 0, _IOLBF, 0); alarm(60);
    if (argc > 1) return strcmp(argv[1], "again") ? 1 : (unsigned long)main < 0x10000000 ? 7 : 2;
    CHECK((unsigned long)main < 0x10000000 && (unsigned long)page < 0x10000000);
    /* bytes in and out, whole and in pieces */
    int p[2]; CHECK(!pipe(p));
    CHECK(write(p[1], page, 16) == 16 && read(p[0], big + 4090, 16) == 16 && !memcmp(big + 4090, "text in the file", 16));
    struct iovec v[2] = { { page, 4 }, { page + 8, 8 } };
    CHECK(writev(p[1], v, 2) == 12 && read(p[0], big, 64) == 12 && !memcmp(big, "textthe file", 12));
    int f = open("/tmp/fixed", O_RDWR | O_CREAT | O_TRUNC, 0600); memset(big, 'x', sizeof big);
    CHECK(write(f, big, sizeof big) == sizeof big && !lseek(f, 0, 0)); memset(big, 0, sizeof big);
    CHECK(read(f, big, sizeof big) == sizeof big && big[0] == 'x' && big[sizeof big - 1] == 'x'); close(f); unlink("/tmp/fixed");
    /* its pages: protected, given back, mapped anew */
    struct sigaction sa = { .sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK }; stack_t st = { .ss_sp = stack2, .ss_size = sizeof stack2 };
    CHECK(!sigaltstack(&st, 0) && !sigaction(SIGSEGV, &sa, 0));
    V(page[4096]) = 5; CHECK(!mprotect(page + 4096, 4096, PROT_READ) && V(page[4096]) == 5);
    if (!sigsetjmp(back, 1)) { V(page[4100]) = 1; CHECK(!"written"); }
    CHECK(fault_at == page + 4100 && (char *)sp_was >= stack2 && (char *)sp_was < stack2 + sizeof stack2);
    CHECK(!mprotect(page + 4096, 4096, PROT_READ | PROT_WRITE)); V(page[4100]) = 1; CHECK(V(page[4100]) == 1);
    if (!sigsetjmp(back, 1)) { *(volatile int *)16 = 1; CHECK(!"written"); }
    CHECK(fault_at == (void *)16);
    if (!sigsetjmp(back, 1)) { CHECK(!*(volatile int *)0x200000 && !"read the kernel's memory"); }
    CHECK(fault_at == (void *)0x200000);
    CHECK(mmap(page + 4096, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == page + 4096 && !V(page[4096]));
    CHECK(!madvise(page + 8192, 4096, MADV_DONTNEED));
    char *hint = mmap((void *)0x20000000, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(hint == (char *)0x20000000); if (hint != MAP_FAILED) { hint[5000] = 3; CHECK(hint[5000] == 3 && !munmap(hint, 8192)); }
    if (!sigsetjmp(back, 1)) { (void)*(volatile char *)0x20000000; CHECK(!"still there"); }
    /* what the kernel must refuse */
    errno = 0; CHECK(write(p[1], (void *)0x200000, 4) == -1 && errno == EFAULT);
    CHECK(write(p[1], page, 4) == 4); errno = 0; CHECK(read(p[0], (void *)8, 4) == -1 && (errno == EFAULT));
    errno = 0; CHECK(syscall(SYS_futex, (void *)0x200000, FUTEX_WAIT_PRIVATE, 5, 0, 0, 0) == -1 && errno == EFAULT);
    /* threads, on words in the program itself */
    pthread_t t[4]; for (int i = 0; i < 4; i++) pthread_create(&t[i], 0, add, 0);
    for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
    CHECK(sum == 80000);
    for (int i = 0; i < 4; i++) pthread_create(&t[i], 0, sleeper, 0);
    usleep(50000); atomic_store(&word, 1); syscall(SYS_futex, &word, FUTEX_WAKE_PRIVATE, 99, 0, 0, 0);
    for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
    CHECK(seen == 4);
    /* a copy of it has memory of its own; it can start itself again; a program built the other way too */
    int st2; pid_t c = fork();
    if (!c) { sum = 1; page[0] = 'T'; malloc(100000); _exit(sum == 1 && page[0] == 'T' ? 9 : 1); }
    CHECK(waitpid(c, &st2, 0) == c && WEXITSTATUS(st2) == 9 && sum == 80000 && page[0] == 't');
    if (!(c = fork())) { execl("/proc/self/exe", "fixed", "again", (char *)0); _exit(1); }
    CHECK(waitpid(c, &st2, 0) == c && WIFEXITED(st2) && WEXITSTATUS(st2) == 7);
    /* what it is told about itself */
    FILE *m = fopen("/proc/self/maps", "r"); char line[256]; int mine = 0;
    while (m && fgets(line, sizeof line, m)) { unsigned long a, b; if (sscanf(line, "%lx-%lx", &a, &b) == 2 && a <= (unsigned long)main && b > (unsigned long)main) mine = !!strstr(line, "r-x"); }
    CHECK(mine);
    char *heap = malloc(3 << 20), *more = sbrk(8192); CHECK(heap && more != (void *)-1); if (heap) memset(heap, 1, 3 << 20); if (more != (void *)-1) more[8191] = 1;
    printf("fixed_test: %d failures\n", fails);
    return fails ? 1 : 0;
}
