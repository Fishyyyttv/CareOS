/* Runs until it is ended, with a child, a thread and a socket pair of its own. */
#include <pthread.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
static void *idle(void *p) { for (;;) pause(); return p; }
int main(void) {
    int sv[2]; pthread_t t; char b;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) || pthread_create(&t, 0, idle, 0)) return 1;
    printf("sleeper up\n"); fflush(stdout);
    if (!fork()) { read(sv[1], &b, 1); return 0; }
    for (;;) usleep(20000);
}
