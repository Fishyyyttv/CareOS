#include "care.h"
/* Needs a kernel built with CRASH_TEST=1: faults in ring 0 inside a syscall.
 * The kernel must kill this task (SIGSEGV, status 139) and stay alive. */
int main(void) { care_call(SYS_CRASH_TEST, 0, 0, 0); return 0; }
