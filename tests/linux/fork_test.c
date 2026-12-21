/* Processes: fork with copy-on-write, wait statuses, a child killed by a
 * signal, exec of another program, a kernel write into a shared page. */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)

int g = 1;

int main(void) {
    char *h = malloc(4096); h[0] = 'p';
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) { g = 2; h[0] = 'c'; printf("child %d\n", g); fflush(stdout); _exit(7); }
    int st = 0;
    CHECK(c > 0 && waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 7);
    CHECK(g == 1 && h[0] == 'p');

    for (int i = 0; i < 20; i++) if (!fork()) _exit(i);
    int sum = 0;
    for (int i = 0; i < 20; i++) { CHECK(wait(&st) > 0); sum += WEXITSTATUS(st); }
    CHECK(sum == 190);

    if (!(c = fork())) *(volatile int *)0 = 0;
    CHECK(waitpid(c, &st, 0) == c && WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);

    if (!(c = fork())) { execl("/careos/System/linux/hello_raw", "hello_raw", (char *)0); _exit(99); }
    CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    char *buf = malloc(64); buf[0] = 0;
    if (!(c = fork())) { if (read(0, buf, 4) != 4) _exit(1); _exit(buf[0]); }
    CHECK(waitpid(c, &st, 0) == c && WEXITSTATUS(st) == 'a');
    CHECK(buf[0] == 0);

    errno = 0;
    CHECK(waitpid(-1, &st, WNOHANG) == -1 && errno == ECHILD);
    CHECK(getppid() > 0);
    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
