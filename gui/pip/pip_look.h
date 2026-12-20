/* gui/pip/pip_look.h -- what Pip makes of "make it darker and calmer" (pure, host-tested).
 *
 * A phrase becomes a short list of changes. Each is a token and a value inside the
 * token's limits (gui/look.c), or one of two settings that are not tokens: "mode"
 * (dark | light) and "accent" (a background colour's name). Nothing is changed here:
 * the action "look.set" carries each change to theme_set(), which checks it again.
 * No network, no model: words only. */
#ifndef CAREOS_PIP_LOOK_H
#define CAREOS_PIP_LOOK_H
#include "pure.h"
#include "../look.h"

#define PIP_LOOK_MAX 10

typedef struct { char token[24]; char value[24]; } pip_look_change_t;
typedef struct {
    u32  n;
    pip_look_change_t c[PIP_LOOK_MAX];
    int  preset;                    /* a built-in Look (gui/looks.h), or -1 */
    bool reset;                     /* back to the design */
    char say[160];                  /* what Pip answers */
} pip_look_plan_t;
typedef struct { bool dark; i32 num[LK_COUNT]; } pip_look_now_t;   /* what is in force: look_num values */

/* False: the phrase is not about how CareOS looks. */
bool pip_look_plan(const char *phrase, const pip_look_now_t *now, pip_look_plan_t *out);
#endif
