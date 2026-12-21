// dynamic
/* Threads in a dynamically linked program: 4 x 10000 mutex increments. */
#include <stdio.h>
#include <pthread.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static long n;
static void *inc(void *a) { (void)a; for (int i = 0; i < 10000; i++) { pthread_mutex_lock(&mu); n++; pthread_mutex_unlock(&mu); } return 0; }

int main(void) {
    pthread_t t[4];
    for (int i = 0; i < 4; i++) if (pthread_create(&t[i], 0, inc, 0)) { puts("FAIL create"); return 1; }
    for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
    if (n != 40000) { printf("FAIL n=%ld\n", n); return 1; }
    puts("PASS");
    return 0;
}
