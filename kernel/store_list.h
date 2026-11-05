/* kernel/store_list.h -- text helpers for the app store (pure; host-tested).
 *
 * Installed-list: one "name path" line per package, kept in ~/.store so installs
 * survive a reboot (/apps lives in memory; only /home is persisted). The path is
 * the .care file the package came from, so it can be installed again at login.
 *
 * Catalog bundle: the OS image embeds every .care file in store/ back to back. A
 * package starts at a "CARE 1.0" line and ends at its "---END---" line. */
#ifndef STORE_LIST_H
#define STORE_LIST_H
#include "pure.h"

#define STORE_NAME_MAX 32
#define STORE_PATH_MAX 256

/* Next "name path" line at *pos. false at the end of the text. Malformed lines are skipped. */
bool store_list_next(const char *text, u32 len, u32 *pos, char *name, u32 nmax, char *path, u32 pmax);
bool store_list_find(const char *text, u32 len, const char *name, char *path, u32 pmax);
/* Replace or append name's line. Returns the new length, or len unchanged if cap is too small
 * or the name/path are not storable (empty, contain space/newline). */
u32  store_list_set(char *buf, u32 len, u32 cap, const char *name, const char *path);
u32  store_list_drop(char *buf, u32 len, const char *name);   /* returns the new length */

/* Next package in the bundle: [*start, *start+*len) is its text; name receives its name= value.
 * false when no more packages. */
bool store_bundle_next(const char *b, u32 n, u32 *pos, u32 *start, u32 *len, char *name, u32 name_max);
#endif
