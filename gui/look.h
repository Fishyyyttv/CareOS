/* gui/look.h -- the theme tokens by name: types, defaults, limits, and the file
 * a set of them is kept in. Pure, host-tested. gui/theme.c puts them to use.
 *
 *   CARELOOK 1
 *   color.accent=ff7a59
 *   radius.window=16
 *   blur.strength=0.6
 *
 * Only what the user changed is in the file; everything else stays as designed
 * (or follows the wallpaper). Names from a newer CareOS are skipped. */
#ifndef CAREOS_LOOK_H
#define CAREOS_LOOK_H
#include "pure.h"

enum {
    LK_ACCENT, LK_ON_ACCENT, LK_SURFACE, LK_SURFACE_VAR, LK_ON_SURFACE, LK_GLASS_TINT, LK_GLASS, LK_BORDER, LK_SHADOW,
    LK_SUCCESS, LK_WARNING, LK_ERROR, LK_R_WINDOW, LK_R_PANEL, LK_R_CONTROL, LK_BLUR, LK_SHADOW_SIZE, LK_SHADOW_OP,
    LK_FONT_UI, LK_FONT_MONO, LK_FONT_BASE, LK_FONT_TITLE, LK_SPACE, LK_SPEED, LK_OMEGA, LK_WALL_PATH, LK_WALL_MODE, LK_COUNT
};
typedef enum { LT_COLOR, LT_WHOLE, LT_RATIO, LT_WORD, LT_TEXT } look_type_t;   /* LT_RATIO counts in 1/1000 */

#define LOOK_TEXT_MAX 96u
#define LOOK_FILE_MAX 1024u

typedef struct {
    const char *name;
    u8  type;
    bool fixed;                  /* readable; not changeable yet */
    i32 def, lo, hi;             /* colours: the default comes from the theme itself */
    const char *words;           /* LT_WORD: "one two three"; LT_TEXT: the default */
    const char *what;            /* for people */
} look_def_t;

typedef struct {
    u32  n_set;
    bool set[LK_COUNT];
    i32  num[LK_COUNT];
    char font[LOOK_TEXT_MAX], path[LOOK_TEXT_MAX];
} look_t;

void look_init(look_t *k);
int  look_find(const char *name);                          /* -1: no such token */
const look_def_t *look_def(int id);
bool look_put(look_t *k, int id, const char *value);       /* false: not a value for it; nothing changed */
void look_clear(look_t *k, int id);
bool look_is_set(const look_t *k, int id);
i32  look_num(const look_t *k, int id);                    /* the user's value, else the default */
const char *look_text(const look_t *k, int id);
void look_show(int id, i32 num, const char *text, char *out, u32 cap);   /* as it is written in a file */
u32  look_serialize(const look_t *k, char *buf, u32 cap);  /* bytes, 0: did not fit (nothing usable) */
bool look_parse(const char *text, u32 len, look_t *out);   /* false: damaged; out is untouched */

#endif
