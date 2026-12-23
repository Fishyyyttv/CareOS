/* The wide registers (AVX): programs use them as soon as the processor has them, some without asking the
 * system (Debian's libatomic, which Spotify died in). Each thread keeps its own, over switches between
 * processors, system calls, signals and fork; a signal's frame carries them. Expected exit: 0. */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <cpuid.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); __atomic_add_fetch(&fails, 1, __ATOMIC_SEQ_CST); } } while (0)
typedef struct { uint8_t y[16][32]; } __attribute__((aligned(32))) regs_t;
#define EACH(op) op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) op(8) op(9) op(10) op(11) op(12) op(13) op(14) op(15)
#define IN(n)  "vmovdqa " #n "*32(%[in]), %%ymm" #n "\n"
#define OUT(n) "vmovdqa %%ymm" #n ", " #n "*32(%[out])\n"
#define CLOB "rcx", "r11", "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"
/* All sixteen loaded, a while in the program, a system call, a while again, and what is in them then. */
static long keep(const regs_t *in, regs_t *out, long nr, long a, long b, long c, long spin) {
    long r = nr, s = spin;
    __asm__ volatile (EACH(IN) "1: pause\n dec %[s]\n jnz 1b\n syscall\n mov %[again], %[s]\n 2: pause\n dec %[s]\n jnz 2b\n" EACH(OUT) "vzeroupper\n"
                      : "+&a"(r), [s] "+&r"(s) : "D"(a), "S"(b), "d"(c), [in] "r"(in), [out] "r"(out), [again] "r"(spin) : CLOB);
    return r;
}
static void fill(regs_t *p, unsigned seed) { for (unsigned i = 0; i < sizeof *p; i++) ((uint8_t *)p)[i] = (uint8_t)((seed + i) * 167u + (seed >> 3)); }
static volatile int handled, framed;
static void wipes(int s, siginfo_t *i, void *u) {
    (void)s; (void)i; const uint8_t *f = (const uint8_t *)((ucontext_t *)u)->uc_mcontext.fpregs;
    uint32_t m1, whole, size, m2; memcpy(&m1, f + 464, 4); memcpy(&whole, f + 468, 4); memcpy(&size, f + 480, 4);
    if (m1 == 0x46505853 && size >= 832 && whole == size + 4 && !((uintptr_t)f & 63) && (memcpy(&m2, f + size, 4), m2 == 0x46505845)) framed++;
    __asm__ volatile ("vzeroall" ::: "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
    handled++;
}
static void changes(int s, siginfo_t *i, void *u) {          /* the upper half of ymm5, in the frame */
    (void)s; (void)i; memset((uint8_t *)((ucontext_t *)u)->uc_mcontext.fpregs + 576 + 5 * 16, 0x5A, 16);
}
static void breaks(int s, siginfo_t *i, void *u) { (void)s; (void)i; memset((uint8_t *)((ucontext_t *)u)->uc_mcontext.fpregs + 512, 0xFF, 64); }
static void *many(void *arg) {
    unsigned me = (unsigned)(uintptr_t)arg; regs_t a, b;
    for (unsigned k = 0; k < 60; k++) {
        fill(&a, me * 1000 + k); memset(&b, 0, sizeof b);
        struct timespec t = { 0, 300000 };
        if (k % 3 == 2) keep(&a, &b, SYS_nanosleep, (long)&t, 0, 0, 3000); else keep(&a, &b, SYS_sched_yield, 0, 0, 0, 9000);
        if (memcmp(&a, &b, sizeof a)) { CHECK(!"another thread's registers"); break; }
    }
    return 0;
}
static void on(int s, void (*h)(int, siginfo_t *, void *)) { struct sigaction x = { .sa_sigaction = h, .sa_flags = SA_SIGINFO }; sigaction(s, &x, 0); }
int main(void) {
    unsigned a, b, c, d; __cpuid(1, a, b, c, d);
    if (!(c & (1u << 28))) { printf("no AVX here\n"); return 0; }
    printf("AVX, the system %s\n", c & (1u << 27) ? "keeps it" : "does not know"); fflush(stdout);
    static uint8_t cell[16] __attribute__((aligned(16)));
    __asm__ volatile ("movdqu %1, %%xmm0\n vmovdqa %%xmm0, %0" : "=m"(cell) : "m"(*(const uint8_t (*)[16])"sixteen letters.") : "xmm0");      /* as libatomic stores 16 bytes */
    CHECK(!memcmp(cell, "sixteen letters.", 16));
    CHECK(c & (1u << 27));
    unsigned lo, hi; __asm__ volatile ("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0)); CHECK((lo & 7) == 7);
    regs_t x, y; fill(&x, 7);
    on(SIGUSR1, wipes); on(SIGUSR2, changes); on(SIGTERM, breaks);
    long pid = getpid(), tid = gettid();
    memset(&y, 0, sizeof y); keep(&x, &y, SYS_tgkill, pid, tid, SIGUSR1, 100);
    CHECK(handled == 1 && framed == 1 && !memcmp(&x, &y, sizeof x));
    regs_t z = x; memset(z.y[5] + 16, 0x5A, 16);
    keep(&x, &y, SYS_tgkill, pid, tid, SIGUSR2, 100); CHECK(!memcmp(&z, &y, sizeof z));
    fflush(stdout);
    long p = keep(&x, &y, SYS_fork, 0, 0, 0, 100);
    if (!p) _exit(memcmp(&x, &y, sizeof x) ? 1 : 0);
    CHECK(!memcmp(&x, &y, sizeof x));
    int st = -1; waitpid((pid_t)p, &st, 0); CHECK(st == 0);
    if (!(p = fork())) { keep(&x, &y, SYS_tgkill, getpid(), gettid(), SIGTERM, 100); _exit(0); }      /* a frame that makes no sense: only this one may suffer */
    waitpid((pid_t)p, &st, 0); CHECK(st == 0 || WTERMSIG(st) == SIGSEGV);
    pthread_t t[12]; for (unsigned i = 0; i < 12; i++) pthread_create(&t[i], 0, many, (void *)(uintptr_t)(i + 1));
    for (int i = 0; i < 40; i++) { pthread_kill(t[i % 12], 0); keep(&x, &y, SYS_tgkill, pid, tid, SIGUSR1, 20000); if (memcmp(&x, &y, sizeof x)) { CHECK(!"mine, after a signal"); break; } }
    for (unsigned i = 0; i < 12; i++) pthread_join(t[i], 0);
    CHECK(handled == 41 && framed == 41);
    printf(fails ? "wide registers: bad\n" : "wide registers: good\n"); return fails != 0;
}
