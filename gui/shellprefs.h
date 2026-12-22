/* gui/shellprefs.h -- per-user shell choices kept in ~/.shell:
 * which letter each Care + letter shortcut uses, and which apps each Flow pins
 * to the Shelf. Guests have no home folder, so theirs last for the session. */
#ifndef CAREOS_SHELLPREFS_H
#define CAREOS_SHELLPREFS_H
#include "gui.h"

enum { KM_LOCK = 0, KM_TILE, KM_CLOSE, KM_CLIP, KM_OVERVIEW, KM_COUNT };
#define SP_PIN_MAX 6

void shellprefs_load(void);                    /* at sign-in; defaults when there is no file */

char        keymap_get(u32 act);               /* lower-case letter held with Super */
bool        keymap_set(u32 act, char c);       /* a-z; a letter already in use swaps with this one */
void        keymap_reset(void);
bool        keymap_is_default(void);
const char *keymap_name(u32 act);
void        keymap_label(u32 act, char *out);  /* "Super L"; out holds at least 14 bytes */

bool shellprefs_spatial(void);                 /* the canvas is this user's desktop */
void shellprefs_set_spatial(bool on);
const char *shellprefs_look(void);             /* the Look last chosen (gui/looks.h), "" when none */
void shellprefs_set_look(const char *name);
bool shellprefs_wheel_zooms(void);             /* the wheel over empty canvas zooms */
void shellprefs_set_wheel_zooms(bool on);
bool shellprefs_wall_colors(void);             /* on the canvas, colours come from a photo wallpaper */
void shellprefs_set_wall_colors(bool on);

bool shellprefs_own_browser(void);             /* the user prefers CareOS's browser to Firefox */
void shellprefs_set_own_browser(bool own);

u32  pins_get(u32 flow, app_id_t *out, u32 max);
bool pins_has(u32 flow, app_id_t app);
int  pins_toggle(u32 flow, app_id_t app);      /* 1 pinned, 0 unpinned, -1 the Flow's pins are full */
void pins_flow_added(u32 flow);                /* a new Flow starts with the default pins */
void pins_flow_removed(u32 flow);              /* later Flows shift down with their pins */

#endif
