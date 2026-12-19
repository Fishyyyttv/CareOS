/* gui/shellguard.h -- when CareShell may start again after it died (pure,
 * host-tested): at once, unless it keeps dying, then after a pause that grows. */
#ifndef CAREOS_SHELLGUARD_H
#define CAREOS_SHELLGUARD_H
#include "pure.h"

#define SHELLGUARD_WINDOW_MS 20000u    /* deaths closer together than this count as one series */
#define SHELLGUARD_FREE      2u        /* so many of a series restart at once */
#define SHELLGUARD_WAIT_MS   5000u     /* the first pause; then twice as long each time */
#define SHELLGUARD_MAX_MS    60000u

typedef struct { u32 deaths, total, last_ms, at_ms; } shellguard_t;

void shellguard_died(shellguard_t *g, u32 now);
bool shellguard_may_start(const shellguard_t *g, u32 now);
u32  shellguard_wait(const shellguard_t *g, u32 now);      /* milliseconds still to wait */
#endif
