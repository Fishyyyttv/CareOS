/* apps/files_places.h -- pinned folders and recent files for Files' sidebar. */
#ifndef CAREOS_FILES_PLACES_H
#define CAREOS_FILES_PLACES_H
#include "kernel.h"

u32  fplaces_pins(char (*out)[FS_PATH_MAX], u32 max);
bool fplaces_is_pinned(const char *path);
bool fplaces_pin(const char *path, bool on);        /* false if full / not found */
u32  fplaces_recent(char (*out)[FS_PATH_MAX], u32 max);   /* files that still exist */

#endif
