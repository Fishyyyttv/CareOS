/* gui/userprefs.h -- per-user ~/.prefs (see userprefs.c). */
#ifndef CAREOS_USERPREFS_H
#define CAREOS_USERPREFS_H
#include "prefs_codec.h"

void userprefs_login(void);                 /* read ~/.prefs and apply it (sign-in) */
void userprefs_save(void);                  /* capture the live values; write if changed */
void userprefs_tick(void);                  /* GUI loop: userprefs_save at most once a second */
void userprefs_apply(const uprefs_t *p);

#endif
