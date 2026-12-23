/* Programs that crash leave a record in ~/.careos-crashes.txt (kernel/linux/lx_crash.c). */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
static void again(int s) { signal(s, SIG_DFL); raise(s); }          /* as crash reporters do */
/* As Chromium's does: the signal is sent again with what came with it, and where that fails it leaves with 191. */
static void as_chromium(int s, siginfo_t *i, void *u) {
    (void)u; signal(s, SIG_DFL);
    if (syscall(SYS_rt_tgsigqueueinfo, getpid(), gettid(), s, i)) _exit(191);
}
static void leaves(int s) { (void)s; _exit(191); }
static int run(int how) {
    int st; fflush(stdout); pid_t p = fork();
    if (!p) {
        if (how == 0) { fprintf(stderr, "terminate called: reason 42\n"); abort(); }
        if (how == 1) { signal(SIGSEGV, again); *(volatile int *)16 = 1; }
        if (how == 2) { signal(SIGTERM, SIG_DFL); raise(SIGTERM); }
        if (how == 3) { struct sigaction a = { .sa_sigaction = as_chromium, .sa_flags = SA_SIGINFO }; sigaction(SIGABRT, &a, 0); raise(SIGABRT); }
        if (how == 4) { signal(SIGTRAP, leaves); __asm__ volatile ("int3"); }
        _exit(9);
    }
    waitpid(p, &st, 0); return WIFSIGNALED(st) ? WTERMSIG(st) : -WEXITSTATUS(st);
}
int main(void) {
    char p[300]; static char b[70000]; snprintf(p, sizeof p, "%s/.careos-crashes.txt", getenv("HOME")); unlink(p);
    fflush(stdout); pid_t o = fork(); if (!o) { execl("/usr/bin/echo", "echo", "a private word", (char *)0); _exit(1); }
    waitpid(o, 0, 0);
    int a = run(0), c = run(1), t = run(2), q3 = run(3), q4 = run(4);
    sleep(4);
    FILE *f = fopen(p, "r"); size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0; b[n] = 0;
    int recs = 0; for (char *q = b; (q = strstr(q, "== CareOS")); q++) recs++;
    int ok = a == SIGABRT && c == SIGSEGV && t == SIGTERM && q3 == SIGABRT && q4 == -191 && recs == 4 && strstr(b, "signal 5 at x_crash+") && strstr(b, "signal 6 at") && strstr(b, "signal 11 at x_crash+") && strstr(b, "address 10,") && strstr(b, "reason 42") && !strstr(b, "a private word");
    if (!ok) printf("FAIL %d %d %d %d %d, %d records:\n%.1500s\n", a, c, t, q3, q4, recs, b);
    printf(ok ? "[crash-test] good\n" : "[crash-test] bad\n"); return !ok;
}
