/* Threads of one program on several processors at once. */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fails++; } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
__attribute__((noinline)) static double work(long n) { double x = 1; for (long i = 0; i < n; i++) { x = x * 1.0000001 + 0.5; __asm__ volatile ("" : "+x"(x)); } return x; }
static long one_ms; static volatile double sink;
static void *burn(void *a) { sink = work(one_ms * (long)a); return a; }

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER; static long counter; static atomic_long at;
static void *count(void *a) { for (int i = 0; i < 100000; i++) { pthread_mutex_lock(&mx); counter++; pthread_mutex_unlock(&mx); at++; } return a; }

/* Floating point stays with its thread, however often it moves. */
static void *floats(void *a) {
    double k = (double)(long)a, x = k; long bad = 0;
    for (int i = 0; i < 4000; i++) { for (int j = 0; j < 200; j++) x = x * 1.5 - x * 0.5; if (i % 16 == 0) sched_yield(); if (x != k) { bad++; x = k; } }
    return (void *)bad;
}

/* A page turned read-only is read-only for the thread that writes to it all the time. */
static volatile int *page; static volatile int stop; static _Thread_local sigjmp_buf out; static atomic_int caught;
static void on_segv(int s) { (void)s; caught++; siglongjmp(out, 1); }
static void *writer(void *a) { while (!stop) { if (!sigsetjmp(out, 1)) for (;;) { if (stop) break; (*page)++; } else while (!stop && caught) ; } return a; }

/* Pages given back are never read again: each round fills fresh memory with its own number. */
static _Atomic(int *) shown; static atomic_long wrong; static atomic_int turn;
static void *reader(void *a) {
    while (!stop) {
        int k = turn; int *p = shown;
        if (!p || sigsetjmp(out, 1)) continue;
        int bad = 0; for (int i = 0; i < 1024; i++) bad |= ((volatile int *)p)[i] != k;
        if (bad && shown == p && turn == k) wrong++;         /* it was there all along, with another number in it */
    }
    return a;
}

static volatile int got; static void on_usr(int s) { got = s; }
static void *spin(void *a) { while (!got) ; return a; }
static pid_t child(void (*f)(void)) { fflush(stdout); pid_t p = fork(); if (!p) { alarm(20); f(); _exit(fails); } return p; }
static int ended(pid_t p) { int st = -1; waitpid(p, &st, 0); return st; }
static void *forever(void *a) { for (volatile long i = 0;; i++) ; return a; }
static void spin_two(void) { pthread_t t; pthread_create(&t, 0, forever, 0); forever(0); }
static void spin_then_exit(void) { pthread_t t[3]; for (int i = 0; i < 3; i++) pthread_create(t + i, 0, forever, 0); usleep(30000); _exit(7); }

int main(void) {
    int cpus = sysconf(_SC_NPROCESSORS_ONLN);
    double t = now(); long n = 1000000; sink = work(n); t = now() - t; one_ms = (long)(n / (t * 1000)); if (one_ms < 1) one_ms = 1;
    pthread_t th[8]; void *r;
    t = now(); for (int i = 0; i < 3; i++) burn((void *)100); double alone = now() - t;
    double best = 1e9;
    for (int k = 0; k < 3; k++) { t = now(); for (long i = 0; i < 3; i++) pthread_create(th + i, 0, burn, (void *)100); for (int i = 0; i < 3; i++) pthread_join(th[i], 0); double d = now() - t; if (d < best) best = d; }
    printf("%d processors; the work of 300 ms: %.0f ms one after the other, %.0f ms side by side\n", cpus, alone * 1000, best * 1000);
    CHECK(cpus < 3 || best < alone / 2);

    t = now(); for (long i = 0; i < 4; i++) pthread_create(th + i, 0, count, 0); for (int i = 0; i < 4; i++) pthread_join(th[i], 0);
    printf("400000 turns of a lock: %.0f ms\n", (now() - t) * 1000); CHECK(counter == 400000 && at == 400000);
    for (long i = 0; i < 6; i++) pthread_create(th + i, 0, floats, (void *)(i + 3));
    for (int i = 0; i < 6; i++) { pthread_join(th[i], &r); CHECK(!r); }

    struct sigaction sa = { .sa_handler = on_segv }; sigaction(SIGSEGV, &sa, 0);
    page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    pthread_create(th, 0, writer, 0); int late = 0;
    for (int i = 0; i < 200; i++) {
        caught = 0; usleep(200); mprotect((void *)page, 4096, PROT_READ);
        int v = *page; for (int j = 0; j < 20000; j++) if (*page != v) { late++; break; }
        double e = now() + 1; while (!caught && now() < e) ; if (!caught) { CHECK(caught); break; }
        mprotect((void *)page, 4096, PROT_READ | PROT_WRITE); caught = 0;
    }
    printf("writes after the page was read-only: %d\n", late); CHECK(!late);
    stop = 1; pthread_join(th[0], 0); stop = 0;

    for (int i = 0; i < 2; i++) pthread_create(th + i, 0, reader, 0);
    for (int i = 1; i < 1500; i++) {
        int *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (int j = 0; j < 1024; j++) p[j] = i;
        turn = i; shown = p; for (volatile int k = 0; k < 3000; k++) ; shown = 0; munmap(p, 4096);
    }
    stop = 1; for (int i = 0; i < 2; i++) pthread_join(th[i], 0); CHECK(!wrong);

    /* fork takes one moment's memory, though another thread goes on writing. */
    static volatile long pair[2048]; stop = 0;
    for (int i = 0; i < 30; i++) {
        pthread_t w; void *wr(void *a) { for (long k = 1; !stop; k++) { pair[0] = k; atomic_thread_fence(memory_order_seq_cst); pair[1024] = k; } return a; }
        stop = 0; pthread_create(&w, 0, wr, 0); usleep(300); fflush(stdout);
        pid_t p = fork(); if (!p) { long a = pair[0], b = pair[1024]; usleep(2000); _exit(!((a == b || a == b + 1) && pair[0] == a && pair[1024] == b)); }
        int st = ended(p); stop = 1; pthread_join(w, 0); if (st) { CHECK(st == 0); break; }
    }

    signal(SIGUSR1, on_usr); pthread_create(th, 0, spin, 0); usleep(20000); t = now(); pthread_kill(th[0], SIGUSR1); pthread_join(th[0], 0);
    printf("a signal reached a busy thread after %.1f ms\n", (now() - t) * 1000); CHECK(now() - t < 0.2 && got == SIGUSR1);
    pid_t p = child(spin_two); usleep(30000); t = now(); kill(p, SIGKILL); int st = ended(p); CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL && now() - t < 0.5);
    st = ended(child(spin_then_exit)); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 7);
    unsigned c = 99, nd = 99; CHECK(!getcpu(&c, &nd) && (int)c < cpus && !nd && sched_getcpu() >= 0 && sched_getcpu() < cpus);
    puts(fails ? "cores_test: bad" : "cores_test: ok");
    return fails != 0;
}
