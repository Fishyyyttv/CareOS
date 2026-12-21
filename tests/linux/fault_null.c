// nostdlib
#include "lxt.h"
LXT_START(lxt_puts("about to fault\n"); *(volatile int *)0 = 1)
