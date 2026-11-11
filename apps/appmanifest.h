/* apps/appmanifest.h -- TOML-style application manifest (app.toml).
 *
 * Pure logic (no VFS, no kernel services) so it builds in the kernel and in
 * host tests. Supported TOML subset:
 *   - '#' comments, blank lines, [table] headers, dotted keys (fs.read = true)
 *   - values: "basic string" (\" \\ \n \t escapes), 'literal string',
 *             integers, true/false, arrays of strings (may span lines)
 *
 *   id = "notes2"
 *   name = "Notes 2"
 *   version = "1.2.0"
 *   executable = "main"            # relative to the package directory
 *   icon = "icon.cri"
 *   file_types = ["txt", "md"]     # extensions this app can open
 *   [permissions]
 *   gui = true
 *   fs.read = true                 # or: allow = ["gui", "fs.read"]
 *   [window]
 *   title = "Notes"
 *   width = 640
 *   height = 480
 *   min_width = 320
 *   min_height = 200
 *   resizable = true
 *   single_instance = true
 *   background = false             # may keep running when not focused
 */
#ifndef CAREOS_APPMANIFEST_H
#define CAREOS_APPMANIFEST_H
#include "pure.h"

#define AM_ID_MAX      32
#define AM_NAME_MAX    48
#define AM_VER_MAX     16
#define AM_EXEC_MAX    96
#define AM_ICON_MAX    64
#define AM_DESC_MAX    96
#define AM_MAX_TYPES   8
#define AM_TYPE_MAX    12
#define AM_ERR_MAX     80

/* Permission bits (order == am_perm_name()). */
enum {
    AM_PERM_GUI = 1u << 0, AM_PERM_NET = 1u << 1, AM_PERM_FS_READ = 1u << 2,
    AM_PERM_FS_WRITE = 1u << 3, AM_PERM_FS_HOME = 1u << 4, AM_PERM_AUDIO = 1u << 5,
    AM_PERM_CLIPBOARD = 1u << 6, AM_PERM_NOTIFY = 1u << 7, AM_PERM_BACKGROUND = 1u << 8,
    AM_PERM_COUNT = 9
};

typedef struct {
    char id[AM_ID_MAX];
    char name[AM_NAME_MAX];
    char version[AM_VER_MAX];
    char executable[AM_EXEC_MAX];
    char icon[AM_ICON_MAX];
    char description[AM_DESC_MAX];
    char category[24];
    char author[32];
    char file_types[AM_MAX_TYPES][AM_TYPE_MAX];   /* lowercase, no dot */
    u32  n_file_types;
    u32  permissions;                             /* AM_PERM_* mask */
    struct {
        char title[AM_NAME_MAX];
        i32  width, height, min_width, min_height;
        bool resizable;
        bool single_instance;
    } window;
} app_manifest_t;

typedef struct { u32 line; char msg[AM_ERR_MAX]; } am_error_t;

/* Parse and validate. True on success. On failure err (may be NULL) has the
 * 1-based line (0 = a whole-document problem) and a message. m is always
 * filled with defaults first. Required: id, executable (name defaults to id,
 * version to "0.0.0", window to 640x480 resizable single-instance). */
bool am_parse(const char *text, u32 len, app_manifest_t *m, am_error_t *err);

/* "gui,fs.read" form used by appdb's permissions field. Returns length. */
u32 am_perms_string(u32 mask, char *out, u32 max);
const char *am_perm_name(u32 bit_index);
/* Name -> bit mask, 0 when unknown. */
u32 am_perm_from_name(const char *name);

/* True when ext (with or without a leading '.', any case) is in file_types. */
bool am_handles_ext(const app_manifest_t *m, const char *ext);
/* Extension of a file name without the dot ("a.TXT" -> "TXT"), "" if none. */
const char *am_ext_of(const char *filename);

#endif
