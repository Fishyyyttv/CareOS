/* gui/flowsave.h -- the text formats that make Flows remember. Pure, host-tested.
 *
 * ~/.session (written by gui/wm_session.c): every open window, bottom of the
 * stack first, so reopening in file order rebuilds the stacking.
 *
 *     careos-session 2 <current flow>
 *     view <flow> <x> <y> <zoom>
 *     <app> <flow> <x> <y> <w> <h> <flags> <snap>[ <more ints>]\t<title>\t<doc>
 *
 * x/y/w/h is the window's floating rectangle (what it returns to from a fill or
 * a snap). flags: 1 minimized, 2 maximized, 4 focused. snap: SNAPM_* zone, 0
 * floating. A view is where the Flow's camera was: the point in the middle of the
 * screen and the zoom (65536: one to one). Integers after snap are ignored (room for later versions), and so
 * are lines that do not parse. Version 1 files ("careos-session 1", title after
 * a space, no snap) still load.
 *
 * ~/.layouts: Flow layouts the user saved, by Flow name.
 *
 *     careos-layouts 1
 *     [Programming]
 *     <window line as above; the flow field is 0>
 *
 * The parsers never trust the file: unknown app ids are kept for the caller to
 * skip (an app that is no longer installed), sizes are bounded, and anything
 * odd drops that line only. */
#ifndef CAREOS_FLOWSAVE_H
#define CAREOS_FLOWSAVE_H
#include "pure.h"

#define FSV_WIN_MAX     48              /* MAX_WINDOWS */
#define FSV_TITLE_MAX   32
#define FSV_DOC_MAX     256             /* FS_PATH_MAX */
#define FSV_NAME_MAX    24              /* DESK_NAME_MAX */
#define FSV_LAYOUT_WIN  12
#define FSV_LAYOUT_MAX  8
#define FSV_FLOWS       8               /* DESK_MAX */
#define FSV_FAR         1000000         /* nothing on a canvas is further away (CAMERA_LIMIT) */

#define FSV_MIN   1u
#define FSV_MAX   2u
#define FSV_FOCUS 4u

typedef struct {
    u16  app;
    u8   flow;
    u8   flags;                         /* FSV_* */
    u8   snap;                          /* SNAPM_* (0 = floating) */
    i32  x, y, w, h;                    /* floating rectangle */
    char title[FSV_TITLE_MAX];
    char doc[FSV_DOC_MAX];
} fsv_win_t;

typedef struct { bool set; i32 x, y; u32 zoom; } fsv_view_t;

typedef struct {
    fsv_view_t view[FSV_FLOWS];
    u32       cur;                      /* Flow in front */
    u32       n;
    fsv_win_t win[FSV_WIN_MAX];
} fsv_session_t;

typedef struct {
    char      name[FSV_NAME_MAX];
    u32       n;
    fsv_win_t win[FSV_LAYOUT_WIN];
} fsv_layout_t;

typedef struct {
    u32          n;
    fsv_layout_t l[FSV_LAYOUT_MAX];
} fsv_layouts_t;

/* One window line (no newline). Returns its length; 0 if it does not fit. */
u32  fsv_win_format(const fsv_win_t *w, char *out, u32 cap);
/* Parses one window line (len bytes, no newline). v1 = the old layout. */
bool fsv_win_parse(fsv_win_t *w, const char *line, u32 len, bool v1);

u32  fsv_session_format(const fsv_session_t *s, char *out, u32 cap);
bool fsv_session_parse(fsv_session_t *s, const char *text, u32 len);   /* false: not a session file */

u32  fsv_layouts_format(const fsv_layouts_t *L, char *out, u32 cap);
void fsv_layouts_parse(fsv_layouts_t *L, const char *text, u32 len);  /* bad input: no layouts */
fsv_layout_t *fsv_layout_find(fsv_layouts_t *L, const char *name);
/* The layout called name, emptied, new if needed (the oldest goes when full). */
fsv_layout_t *fsv_layout_put(fsv_layouts_t *L, const char *name);
bool fsv_layout_remove(fsv_layouts_t *L, const char *name);
bool fsv_layout_rename(fsv_layouts_t *L, const char *from, const char *to);

/* Restoring a layout over the windows a Flow already has: for each layout
 * window i, assign[i] is the index in have[] (app ids of the open windows) of
 * the window that takes that place, or -1 to open a new one. Each open window
 * is used once, matching by app, and by document first when both have one. */
void fsv_match(const fsv_layout_t *l, const u16 *have, const char *const *have_doc, u32 nhave, int *assign);

#define FSV_LINE_MAX    (FSV_TITLE_MAX + FSV_DOC_MAX + 96)
#define FSV_SESSION_CAP (FSV_WIN_MAX * FSV_LINE_MAX + FSV_FLOWS * 48 + 64)
#define FSV_LAYOUTS_CAP (FSV_LAYOUT_MAX * (FSV_LAYOUT_WIN * FSV_LINE_MAX + FSV_NAME_MAX + 8) + 32)

#endif
