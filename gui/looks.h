/* gui/looks.h -- Looks: whole designs in one choice, and look packs (pure, host-tested).
 *
 * A Look is a mode, a background, an accent, some token values, a set of widgets and
 * a layout. The built-in ones are listed here; gui/looks_apply.c puts one in force.
 *
 * A look pack (.carelook) carries a Look between computers: the same settings, the
 * user's ~/.look, and the files it needs (one picture, .cwidget files). It is text
 * with files inside, so it can be read and checked without anything else:
 *
 *   CARELOOK 1
 *   name=Evening
 *   mode=dark                  dark | light
 *   wallpaper=15               a built-in background (0 Arc ... 17 Fireflies)
 *   picture=sea.jpg            or one of the files below
 *   accent=Teal                a background colour's name; none: the Flow's own
 *   layout=spatial             spatial | classic
 *   widgets=clock stats
 *   look=42                    the size of ~/.look, which follows on the next line
 *   ...
 *   file=sea.jpg 120334        a file's name and size; its bytes follow
 *   ...
 *   end
 *
 * Unknown keys are skipped, so newer packs open in older CareOS. Anything that does
 * not add up (a size past the end, a name with a slash, a kind of file that is not
 * allowed, too many or too large files) refuses the whole pack. */
#ifndef CAREOS_LOOKS_H
#define CAREOS_LOOKS_H
#include "pure.h"

#define LOOKS_WALLS       18u        /* built-in backgrounds, CARE_WALL_COUNT */
#define LOOKPACK_FILES    12u
#define LOOKPACK_NAME     40u
#define LOOKPACK_FILE_MAX (12u << 20)
#define LOOKPACK_MAX      (24u << 20)

typedef struct {
    const char *name, *blurb;
    u8   dark;                       /* 1 dark, 0 light */
    u8   wall;                       /* built-in background */
    const char *accent;              /* a background colour's name; "" the Flow's own */
    const char *tokens;              /* "radius.window=16 blur.strength=0.5" */
    const char *widgets;             /* "clock stats" */
    bool spatial;
} look_preset_t;

u32 looks_count(void);
const look_preset_t *looks_at(u32 i);
int looks_find(const char *name);                       /* -1; case does not matter */
/* The next "name=value" of a token list: false at the end. */
bool looks_next_token(const char **list, char *name, u32 ncap, char *value, u32 vcap);
/* The next word of a widget list. */
bool looks_next_word(const char **list, char *word, u32 cap);

typedef struct { char name[LOOKPACK_NAME + 1]; const u8 *data; u32 len; } lookpack_file_t;
typedef struct {
    char name[LOOKPACK_NAME + 1];
    bool dark, spatial;
    int  wall;                       /* -1: the picture below */
    char picture[LOOKPACK_NAME + 1]; /* "" when wall >= 0 */
    char accent[16];
    char widgets[160];
    const char *look; u32 look_len; /* ~/.look as text */
    lookpack_file_t file[LOOKPACK_FILES];
    u32 nfile;
} lookpack_t;

bool lookpack_file_ok(const char *name);                /* a name and a kind a pack may carry */
u32  lookpack_size(const lookpack_t *p);                 /* what lookpack_write needs */
u32  lookpack_write(const lookpack_t *p, u8 *buf, u32 cap);          /* bytes; 0: did not fit or not valid */
/* Pointers in out lead into buf, which must stay. why: what was wrong, for the user. */
bool lookpack_read(const u8 *buf, u32 len, lookpack_t *out, const char **why);
#endif
