/* A glibc static-pie program: stdio, malloc, time, ids, uname, stdin. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/utsname.h>
int main(void) {
    printf("hello glibc %d\n", 42);
    char *big = malloc(10 << 20);
    if (!big) { puts("FAIL malloc"); return 1; }
    memset(big, 7, 10 << 20);
    if (big[(10 << 20) - 1] != 7) { puts("FAIL memset"); return 1; }
    free(big);
    if (time(NULL) <= 1700000000) { printf("FAIL time %ld\n", (long)time(NULL)); return 1; }
    if (getpid() <= 0) { puts("FAIL getpid"); return 1; }
    struct utsname u;
    if (uname(&u) != 0 || strcmp(u.sysname, "Linux") != 0) { puts("FAIL uname"); return 1; }
    char line[64];
    if (!fgets(line, sizeof line, stdin)) { puts("FAIL fgets"); return 1; }
    printf("got: %s", line);
    puts("PASS");
    return 0;
}
