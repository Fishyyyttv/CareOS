#include "care.h"
/* Leaks 10 open fds, then crashes. The kernel must reclaim them. */
int main(void) {
    for (int i = 0; i < 10; i++) if (care_open("/System/apps/hello", CARE_READ) < 0) return 1;
    *(volatile int *)0 = 1;
    return 0;
}
