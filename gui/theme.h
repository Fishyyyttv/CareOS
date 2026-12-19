/* gui/theme.h -- the theme service: every look value by name, one live theme.
 *
 * Reading is just reading memory: colours through g_theme, corner sizes through
 * the TK_R_* names, the rest through theme_num(). theme_set() and the pack
 * functions are for Settings, the Terminal and Theme Studio; programs outside
 * the kernel have no way to call them. Tokens are listed in gui/look.c. */
#ifndef CAREOS_THEME_H
#define CAREOS_THEME_H
#include "gui.h"
#include "look.h"
#include "palette.h"

typedef struct { u8 type; i32 num; const char *text; } theme_value_t;    /* type: look_type_t */

bool theme_get(const char *name, theme_value_t *out);      /* what is in force now; false: no such token */
bool theme_set(const char *name, const char *value);       /* kept in ~/.look; false: refused */
bool theme_unset(const char *name);                        /* back to the design; "all" for every token */
bool theme_changed(const char *name);                      /* the user set it */
bool theme_load(const char *pack, u32 len);                /* all of it or nothing */
u32  theme_save(char *buf, u32 cap);                       /* bytes; 0: did not fit */
bool theme_subscribe(void (*changed)(void));               /* called after every change */
i32  theme_num(int id);                                    /* LK_*: for code that uses a token all the time */
const char *theme_text(int id);

void theme_look_login(void);                               /* this user's ~/.look */
void theme_refresh(void);                                  /* something the theme is made of changed */
void theme_wallpaper_changed(void);
u32  theme_generation(void);                               /* a new number after every change */

/* Colours from the wallpaper: the spatial desktop with a photo, unless switched off. */
const palette_t *theme_palette(void);                      /* NULL: the designed colours are in use */
u32  theme_palette_us(void);                               /* what working them out took */
/* Dark or light when the mode is Auto: by the wallpaper, or else by the clock. */
bool theme_auto_dark(void);

#endif
