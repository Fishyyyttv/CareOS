/* Signals: handlers with siginfo, masks, an alternate stack for SIGSEGV,
 * a hostile rt_sigreturn context, and abort(). Expected exit: 134 (SIGABRT). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#include <ucontext.h>
#include <stdint.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static volatile int got1, got_pid, got2, segv_count, on_alt_stack;
static volatile uintptr_t segv_addr;
static sigjmp_buf jb;
static char alt[65536];

static void h1(int s, siginfo_t *si, void *uc) { (void)uc; got1 = s; got_pid = si->si_pid; }
static void h2(int s) { (void)s; got2++; }
static void hsegv(int s, siginfo_t *si, void *uc) {
    (void)s; (void)uc; char here;
    segv_count++; segv_addr = (uintptr_t)si->si_addr;
    on_alt_stack = (uintptr_t)&here >= (uintptr_t)alt && (uintptr_t)&here < (uintptr_t)alt + sizeof alt;
    siglongjmp(jb, 1);
}
static void evil_flags(int s, siginfo_t *si, void *v) {
    (void)s; (void)si; ucontext_t *uc = v;
    uc->uc_mcontext.gregs[REG_CSGSFS] = (uc->uc_mcontext.gregs[REG_CSGSFS] & ~0xFFFFLL) | 0x08;
    uc->uc_mcontext.gregs[REG_EFL] |= 0x3000;
}
static void evil_rip(int s, siginfo_t *si, void *v) {
    (void)s; (void)si; ucontext_t *uc = v;
    uc->uc_mcontext.gregs[REG_RIP] = (greg_t)0x8000000000000000ULL;
}
static unsigned read_cs(void) { unsigned short c; __asm__ volatile ("mov %%cs, %0" : "=r"(c)); return c; }
static unsigned long read_rflags(void) { unsigned long f; __asm__ volatile ("pushfq; pop %0" : "=r"(f)); return f; }

int main(void) {
    struct sigaction sa = {0};
    sa.sa_sigaction = h1; sa.sa_flags = SA_SIGINFO;
    CHECK(sigaction(SIGUSR1, &sa, 0) == 0);
    raise(SIGUSR1);
    CHECK(got1 == SIGUSR1 && got_pid == getpid());

    sigset_t usr2; sigemptyset(&usr2); sigaddset(&usr2, SIGUSR2);
    signal(SIGUSR2, h2);
    sigprocmask(SIG_BLOCK, &usr2, 0); raise(SIGUSR2);
    CHECK(got2 == 0);
    sigset_t pend; sigpending(&pend); CHECK(sigismember(&pend, SIGUSR2));
    sigprocmask(SIG_UNBLOCK, &usr2, 0);
    CHECK(got2 == 1);

    stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt };
    CHECK(sigaltstack(&ss, 0) == 0);
    struct sigaction sg = {0}; sg.sa_sigaction = hsegv; sg.sa_flags = SA_SIGINFO | SA_ONSTACK;
    CHECK(sigaction(SIGSEGV, &sg, 0) == 0);
    if (!sigsetjmp(jb, 1)) *(volatile int *)8 = 1;
    CHECK(segv_count == 1 && segv_addr == 8 && on_alt_stack);

    struct sigaction ev = {0}; ev.sa_sigaction = evil_flags; ev.sa_flags = SA_SIGINFO;
    sigaction(SIGUSR2, &ev, 0);
    raise(SIGUSR2);
    CHECK((read_cs() & 3) == 3 && (read_rflags() & 0x3000) == 0);

    struct sigaction er = {0}; er.sa_sigaction = evil_rip; er.sa_flags = SA_SIGINFO;
    sigaction(SIGWINCH, &er, 0);
    if (!sigsetjmp(jb, 1)) raise(SIGWINCH);
    CHECK(segv_count == 2);

    if (!fails) puts("PASS");
    fflush(stdout);
    abort();
}
