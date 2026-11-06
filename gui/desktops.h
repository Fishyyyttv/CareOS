/* gui/desktops.h -- the virtual desktop list: how many, what they are called, how they look.
 * Pure, host-tested. Windows live in wm.c (window_t.desktop is an index into this list). */
#ifndef CAREOS_DESKTOPS_H
#define CAREOS_DESKTOPS_H
#include "pure.h"

#define DESK_MAX       8
#define DESK_NAME_MAX  24            /* including the terminating NUL */

typedef struct {
    u8   count;                      /* 1..DESK_MAX */
    char names[DESK_MAX][DESK_NAME_MAX];
} desks_t;

void desks_init(desks_t *d);                         /* one desktop, "Desktop 1" */
int  desks_add(desks_t *d);                          /* index of the new desktop, -1 if full */
bool desks_remove(desks_t *d, u32 i);                /* later desktops shift down; never the last one */
bool desks_rename(desks_t *d, u32 i, const char *s); /* trims; blank restores "Desktop N" */
const char *desks_name(const desks_t *d, u32 i);
u32  desks_step(const desks_t *d, u32 cur, int dir); /* neighbour in dir (+1/-1), clamped (no wrap) */
u32  desks_hue(u32 i);                               /* wallpaper hue rotation, degrees (0 for the first) */

/* ~/.desktops: one name per line. */
u32  desks_serialize(const desks_t *d, char *out, u32 cap);
void desks_parse(desks_t *d, const char *text, u32 len);   /* bad or empty input leaves one default desktop */

#endif
