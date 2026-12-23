/* gui/flows.h -- Flows: desktops of their own with a name, a colour and a memory.
 *
 * A Flow is a desktop (gui/desktops.h) plus an accent and a Focus switch: its own
 * canvas with its own windows, which stays as it was left. Three ship by default
 * (Development, Study, Personal); the user can make up to six. Pure,
 * host-tested. Windows live in wm.c (window_t.desktop indexes this list). */
#ifndef CAREOS_FLOWS_H
#define CAREOS_FLOWS_H
#include "pure.h"
#include "desktops.h"
#include "tokens.h"

#define FLOW_MAX TK_FLOW_MAX

typedef struct {
    desks_t desks;                 /* names and count                          */
    u8      accent[DESK_MAX];      /* TK_AC_* per Flow                         */
    u8      focus[DESK_MAX];       /* 1 = hold every notification in this Flow */
    bool    follow;                /* "Accent follows the Flow" (default on)   */
    /* Shell preferences kept with the Flows, per user. */
    bool    reduce_motion;         /* Accessibility: transitions land at once  */
    bool    ui_sounds;             /* interface sounds (default on)            */
    u8      care_key;              /* 0 Super, 1 Ctrl Space: which one hints show */
    u8      ver;                   /* 1: a list from when they were called Develop, Study, Create */
} flows_t;

void flows_init(flows_t *f);                    /* Development, Study, Personal */
bool flows_upgrade(flows_t *f);                 /* an older list gets the names of today, where the user kept the old ones; true: save it */
int  flows_add(flows_t *f);                     /* index of the new Flow ("Flow N"), -1 at FLOW_MAX */
bool flows_remove(flows_t *f, u32 i);           /* later Flows shift down; never the last one */
u32  flows_default_accent(u32 i);               /* accent a new Flow at index i starts with */

/* ~/.flows: "ver=2", "follow=", "motion=", "sounds=" and "carekey=" lines (0|1), then
 * one "accent focus name" line per Flow. */
u32  flows_serialize(const flows_t *f, char *out, u32 cap);
void flows_parse(flows_t *f, const char *text, u32 len);   /* bad or empty input leaves the defaults */
bool wm_flows_peek(const char *user, flows_t *out);        /* gui/wm.c: someone's list before they sign in; false: none kept */
#define FLOWS_FILE_MAX (DESK_MAX * (DESK_NAME_MAX + 8) + 64)

#endif
