#include "care.h"
/* As kfault0 but with a page fault (unmapped address) instead of #GP. */
int main(void) { care_call(SYS_CRASH_TEST, 1, 0, 0); return 0; }
