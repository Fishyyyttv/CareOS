/* gui/wallpics.h -- the user's own pictures, to pick a background from: what is in
 * Downloads, Pictures and the home folder. */
#ifndef CAREOS_WALLPICS_H
#define CAREOS_WALLPICS_H
#include "gui.h"
#define WALLPICS_MAX 24

bool        wallpics_is_image(const char *name);     /* by its ending */
u32         wallpics_scan(void);                     /* how many there are; cheap, looks at most once a second */
const char *wallpics_path(u32 i);
const u32  *wallpics_thumb(u32 i, i32 w, i32 h);     /* NULL: not read yet, or not a picture after all (bad) */
bool        wallpics_bad(u32 i);
bool        wallpics_tick(void);                     /* each pass of the frame loop; true: there is a new one to show */
bool        wallpics_use(const char *path);          /* makes it this user's background once it is read; false: no such picture */
void        wallpics_none(void);                     /* back to a drawn background */
#endif
