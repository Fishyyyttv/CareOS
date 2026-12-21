/* Phase-2 review findings that a program can hit on purpose: a bad TLS in
 * clone, user-raised exception vectors, read-only pages across fork, and
 * pids of unreaped children. Each must leave the kernel standing. */
#define _GNU_SOURCE
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); return 1; } } while (0)

static sigjmp_buf jb;
static volatile int got;
static void on_segv(int s) { got = s; siglongjmp(jb, 1); }

int main(void) {
    /* clone with a non-canonical TLS base: refused, not stored. */
    errno = 0;
    CHECK(syscall(SYS_clone, (long)(SIGCHLD | CLONE_SETTLS), 0L, 0L, 0L, 0x8000000000000000L) == -1 && errno == EPERM);
    static char stk[16384];
    errno = 0;
    CHECK(syscall(SYS_clone, (long)(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SETTLS),
                  stk + sizeof stk, 0L, 0L, 0x800000000000L) == -1 && errno == EPERM);

    /* int $14 / int $0x20 from user mode: a #GP, so SIGSEGV for the program. */
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_segv; sa.sa_flags = SA_NODEFER;
    CHECK(sigaction(SIGSEGV, &sa, 0) == 0);
    got = 0; if (!sigsetjmp(jb, 1)) __asm__ volatile ("int $14");
    CHECK(got == SIGSEGV);
    got = 0; if (!sigsetjmp(jb, 1)) __asm__ volatile ("int $0x20");
    CHECK(got == SIGSEGV);
    got = 0; if (!sigsetjmp(jb, 1)) __asm__ volatile ("int $0x30");
    CHECK(got == SIGSEGV);

    /* A page read-only at fork time stays private after mprotect back to RW. */
    volatile char *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    p[0] = 1;
    CHECK(mprotect((void *)p, 4096, PROT_READ) == 0);
    pid_t c = fork();
    if (c == 0) { if (mprotect((void *)p, 4096, PROT_READ | PROT_WRITE)) _exit(3); p[0] = 2; _exit(p[0] == 2 ? 0 : 4); }
    int st; CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(p[0] == 1);
    CHECK(mprotect((void *)p, 4096, PROT_READ | PROT_WRITE) == 0);
    c = fork();
    if (c == 0) { struct timespec t = {0, 50000000}; nanosleep(&t, 0); _exit(p[0] == 1 ? 0 : 5); }
    p[0] = 9;                                              /* parent writes after its own mprotect */
    CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    /* A zombie keeps its pid: the next child gets another one. */
    pid_t a = fork();
    if (a == 0) _exit(7);
    struct timespec t = {0, 100000000}; nanosleep(&t, 0);  /* a is a zombie now */
    pid_t b = fork();
    if (b == 0) _exit(9);
    CHECK(a != b);
    CHECK(waitpid(a, &st, 0) == a && WEXITSTATUS(st) == 7);
    CHECK(waitpid(b, &st, 0) == b && WEXITSTATUS(st) == 9);
    puts("PASS");
    return 0;
}
