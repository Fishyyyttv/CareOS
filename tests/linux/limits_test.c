/* Limits: 300 threads alive at once, 900 open file descriptors. */
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/resource.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fflush(stdout); fails++; } } while (0)

#define NT 300
static pthread_barrier_t bar;
static void *at_barrier(void *a) { pthread_barrier_wait(&bar); return a; }

int main(void) {
    static pthread_t t[NT];
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 64 * 1024);
    CHECK(pthread_barrier_init(&bar, 0, NT + 1) == 0);
    int made = 0;
    int err = 0;
    for (int i = 0; i < NT; i++) { if ((err = pthread_create(&t[i], &at, at_barrier, (void *)(long)i)) != 0) break; made++; }
    if (made != NT) printf("made %d, error %d\n", made, err);
    CHECK(made == NT);
    if (made == NT) pthread_barrier_wait(&bar);
    int joined = 0;
    for (int i = 0; i < made; i++) { void *r; if (pthread_join(t[i], &r) == 0 && r == (void *)(long)i) joined++; }
    CHECK(joined == NT);

    int n = 0;
    while (n < 900 && dup(1) >= 0) n++;
    CHECK(n == 900);
    struct rlimit rl;
    CHECK(getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur == 1024);
    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
