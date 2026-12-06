/* apps/notif_prefs.h -- Notification Center policy (pure, host-tested).
 *
 * What the user chose (Do Not Disturb, apps muted) and what that means for one
 * arriving notification: a banner and a sound, held for later (Focus, another
 * Flow), or kept quietly in the list. Also the Center's grouping: by app, the
 * app with the newest notification first, newest first inside each app.
 *
 * Kept per user in ~/.shell (gui/shellprefs.c) as
 *   notif dnd 1
 *   notif mute Theme Studio
 */
#ifndef CAREOS_NOTIF_PREFS_H
#define CAREOS_NOTIF_PREFS_H
#include "pure.h"

#define NP_MUTE_MAX 16
#define NP_NAME_MAX 20

typedef struct {
    bool dnd;
    u32  nmute;
    char mute[NP_MUTE_MAX][NP_NAME_MAX];
} notif_prefs_t;

void np_init(notif_prefs_t *p);
bool np_muted(const notif_prefs_t *p, const char *app);          /* case-insensitive */
bool np_set_muted(notif_prefs_t *p, const char *app, bool on);  /* false: list full or bad name */

/* One ~/.shell line without its newline. True if it was a notif line it took. */
bool np_parse_line(notif_prefs_t *p, const char *line, u32 len);
/* Appends the notif lines (each ending in '\n'); returns bytes written. */
u32  np_serialize(const notif_prefs_t *p, char *out, u32 cap);

typedef struct {
    bool toast;      /* show a banner now        */
    bool sound;      /* play the notification sound */
    bool held;       /* wait in Later (Focus / another Flow), then arrive as a banner */
    bool quiet;      /* kept in the list only (Do Not Disturb or the app is muted) */
} np_route_t;
np_route_t np_route(const notif_prefs_t *p, const char *app, bool focus_hold, bool other_flow);

/* Grouping for the Center. items[i] = { app label, sequence (higher = newer) }.
 * Writes item indices to order[0..n) grouped, and the start of each group to
 * gstart[]; returns the number of groups (at most maxg; further apps are left
 * out of order[] and *shown says how many indices were written). */
typedef struct { const char *app; u32 seq; } np_key_t;
u32 np_group(const np_key_t *items, u32 n, u32 *order, u32 *gstart, u32 maxg, u32 *shown);

#endif
