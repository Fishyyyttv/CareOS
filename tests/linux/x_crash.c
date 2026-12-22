/* Programs that crash leave a record in ~/.careos-crashes.txt (kernel/linux/lx_crash.c). */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
static void again(int s) { signal(s, SIG_DFL); raise(s); }          /* as crash reporters do */
static int run(int how) {
    int st; fflush(stdout); pid_t p = fork();
    if (!p) {
        if (how == 0) { fprintf(stderr, "terminate called: reason 42\n"); abort(); }
        if (how == 1) { signal(SIGSEGV, again); *(volatile int *)16 = 1; }
        if (how == 2) { signal(SIGTERM, SIG_DFL); raise(SIGTERM); }
        _exit(9);
    }
    waitpid(p, &st, 0); return WIFSIGNALED(st) ? WTERMSIG(st) : -1;
}
int main(void) {
    char p[300]; static char b[70000]; snprintf(p, sizeof p, "%s/.careos-crashes.txt", getenv("HOME")); unlink(p);
    int a = run(0), c = run(1), t = run(2);
    sleep(4);
    FILE *f = fopen(p, "r"); size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0; b[n] = 0;
    int recs = 0; for (char *q = b; (q = strstr(q, "== CareOS")); q++) recs++;
    int ok = a == SIGABRT && c == SIGSEGV && t == SIGTERM && recs == 2 && strstr(b, "signal 6 at") && strstr(b, "signal 11 at x_crash+") && strstr(b, "address 10,") && strstr(b, "reason 42");
    if (!ok) printf("FAIL %d %d %d, %d records:\n%.1500s\n", a, c, t, recs, b);
    printf(ok ? "[crash-test] good\n" : "[crash-test] bad\n"); return !ok;
}
