/* Threads: a contended mutex, a condvar ring, join values and TLS, create/join
 * stress, detached threads with a semaphore, exit_group while threads block. */
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <semaphore.h>
#include <sched.h>
#include <unistd.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static void *inc(void *a) { (void)a; for (int i = 0; i < 100000; i++) { pthread_mutex_lock(&mu); counter++; pthread_mutex_unlock(&mu); } return 0; }

#define RING 16
static int ring[RING], head, tail, count;
static long consumed_sum;
static pthread_cond_t not_full = PTHREAD_COND_INITIALIZER, not_empty = PTHREAD_COND_INITIALIZER;
static void *producer(void *a) {
    (void)a;
    for (int i = 0; i < 10000; i++) {
        pthread_mutex_lock(&mu);
        while (count == RING) pthread_cond_wait(&not_full, &mu);
        ring[head] = i; head = (head + 1) % RING; count++;
        pthread_cond_signal(&not_empty);
        pthread_mutex_unlock(&mu);
    }
    return 0;
}
static void *consumer(void *a) {
    (void)a;
    for (int i = 0; i < 10000; i++) {
        pthread_mutex_lock(&mu);
        while (count == 0) pthread_cond_wait(&not_empty, &mu);
        consumed_sum += ring[tail]; tail = (tail + 1) % RING; count--;
        pthread_cond_signal(&not_full);
        pthread_mutex_unlock(&mu);
    }
    return 0;
}

static __thread int tls_val = 5;
static void *tls_fn(void *a) { (void)a; int ok = tls_val == 5; tls_val = 9; return (void *)(long)(ok ? 42 : 0); }
static void *nop(void *a) { return a; }

static sem_t done_sem;
static void *detached(void *a) { (void)a; sched_yield(); sem_post(&done_sem); return 0; }

static pthread_cond_t never = PTHREAD_COND_INITIALIZER;
static void *cond_waiter(void *a) { (void)a; pthread_mutex_lock(&mu); for (;;) pthread_cond_wait(&never, &mu); return 0; }

int main(void) {
    pthread_t t[16];
    for (int i = 0; i < 8; i++) CHECK(pthread_create(&t[i], 0, inc, 0) == 0);
    for (int i = 0; i < 8; i++) pthread_join(t[i], 0);
    CHECK(counter == 800000);

    pthread_create(&t[0], 0, producer, 0); pthread_create(&t[1], 0, consumer, 0);
    pthread_join(t[0], 0); pthread_join(t[1], 0);
    CHECK(consumed_sum == 49995000);

    void *ret = 0;
    CHECK(pthread_create(&t[0], 0, tls_fn, 0) == 0 && pthread_join(t[0], &ret) == 0);
    CHECK(ret == (void *)42 && tls_val == 5);

    int cycles = 0;
    for (int i = 0; i < 500; i++) {
        void *r = 0;
        if (pthread_create(&t[0], 0, nop, (void *)(long)i) == 0 && pthread_join(t[0], &r) == 0 && r == (void *)(long)i) cycles++;
    }
    CHECK(cycles == 500);

    sem_init(&done_sem, 0, 0);
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    for (int i = 0; i < 16; i++) CHECK(pthread_create(&t[i], &at, detached, 0) == 0);
    int done = 0;
    for (int i = 0; i < 16; i++) if (sem_wait(&done_sem) == 0) done++;
    CHECK(done == 16);

    fflush(stdout);
    pid_t c = fork();
    if (!c) {
        pthread_t w[4];
        for (int i = 0; i < 4; i++) pthread_create(&w[i], 0, cond_waiter, 0);
        for (int i = 0; i < 100; i++) sched_yield();
        exit(3);
    }
    int st = 0;
    CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 3);

    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
