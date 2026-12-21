// dynamic
/* A dynamically linked glibc program: ld-linux, libc and libm are loaded. */
#include <stdio.h>
#include <math.h>
#include <sys/auxv.h>
#include <gnu/libc-version.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(int argc, char **argv) {
    volatile double two = argc + 1.0;            /* not folded at compile time: libm must answer */
    printf("hello dynamic %s\n", gnu_get_libc_version());
    CHECK(getauxval(AT_BASE) != 0);
    CHECK(sqrt(two) > 1.41 && sqrt(two) < 1.42);
    (void)argv;
    if (!fails) puts("PASS");
    return fails ? 1 : 0;
}
