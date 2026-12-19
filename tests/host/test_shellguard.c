#include "pure.h"
#include "shellguard.h"
#include <assert.h>

int main(void) {
    shellguard_t g; memset(&g, 0, sizeof g);
    assert(shellguard_may_start(&g, 0) && shellguard_wait(&g, 0) == 0);
    shellguard_died(&g, 1000); assert(shellguard_may_start(&g, 1000));
    shellguard_died(&g, 1200); assert(shellguard_may_start(&g, 1200));
    /* The third in a row waits, each further one longer, up to a minute. */
    shellguard_died(&g, 1400);
    assert(!shellguard_may_start(&g, 1400) && shellguard_wait(&g, 1400) == SHELLGUARD_WAIT_MS);
    assert(!shellguard_may_start(&g, 1400 + SHELLGUARD_WAIT_MS - 1) && shellguard_may_start(&g, 1400 + SHELLGUARD_WAIT_MS));
    u32 t = 1400 + SHELLGUARD_WAIT_MS;
    shellguard_died(&g, t); assert(shellguard_wait(&g, t) == 2 * SHELLGUARD_WAIT_MS);
    for (int i = 0; i < 12; i++) { t += shellguard_wait(&g, t); shellguard_died(&g, t); }
    assert(shellguard_wait(&g, t) == SHELLGUARD_MAX_MS);
    assert(g.total == 16);
    /* A good while without trouble: the next one restarts at once again. */
    t += SHELLGUARD_MAX_MS + SHELLGUARD_WINDOW_MS + 1;
    shellguard_died(&g, t); assert(shellguard_may_start(&g, t));
    /* The clock wrapping round does not lock it out. */
    memset(&g, 0, sizeof g);
    shellguard_died(&g, 0xFFFFFF00u); shellguard_died(&g, 0xFFFFFF10u); shellguard_died(&g, 0xFFFFFF20u);
    assert(!shellguard_may_start(&g, 0xFFFFFF20u) && shellguard_may_start(&g, 0xFFFFFF20u + SHELLGUARD_WAIT_MS));
    puts("shellguard OK");
    return 0;
}
