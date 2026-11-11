/* kernel/timeline_core.h -- Activity Timeline model (pure; host-tested).
 *
 * A bounded log of what happened on this computer: apps opened, files edited,
 * system events. Privacy first: recording is OFF until the user turns it on,
 * file events keep only the file name (not the folder) unless asked, any app
 * or folder can be excluded, and everything can be paused or wiped. */
#ifndef CAREOS_TIMELINE_CORE_H
#define CAREOS_TIMELINE_CORE_H
#include "pure.h"

#define TL_MAX       400
#define TL_EXCL_MAX  8
#define TL_APP_LEN   20
#define TL_TEXT_LEN  72
#define TL_EXCL_LEN  48

typedef enum { TL_APP = 0, TL_FILE = 1, TL_SYSTEM = 2, TL_KIND_COUNT = 3 } tl_kind_t;
#define TL_MASK_ALL 0x7u

typedef struct {
    u32  ts;                 /* seconds since 2000-01-01 (local clock) */
    u8   kind;
    char app[TL_APP_LEN];
    char text[TL_TEXT_LEN];
} tl_event_t;

typedef struct {
    bool recording;          /* master switch; default false (opt-in) */
    bool paused;             /* temporary pause, keeps the other settings */
    bool log_paths;          /* keep full folders for file events; default false */
    u32  retention_days;     /* 1, 7, 30 or 90 */
    u32  kind_mask;          /* which kinds are recorded */
    char excl[TL_EXCL_MAX][TL_EXCL_LEN];
    u32  nexcl;
} tl_cfg_t;

typedef struct {
    tl_cfg_t   cfg;
    tl_event_t ev[TL_MAX];   /* oldest first */
    u32        count;
} tl_t;

void tl_init(tl_t *t);                                   /* privacy-first defaults */
u32  tl_epoch(u32 year, u32 month, u32 day, u32 hour, u32 min, u32 sec);

/* True if a record would be kept right now (recording, not paused, kind on). */
bool tl_active(const tl_t *t, u32 kind);
/* Is this app name / path excluded? App names compare case-insensitively;
 * entries starting with '/' exclude that folder and everything below it. */
bool tl_excluded(const tl_t *t, const char *app, const char *path);

/* Record an event. For TL_FILE, `text` is the full path: it is excluded by
 * path, then reduced to its file name unless cfg.log_paths. Repeats of the
 * same event within 60 s collapse. Returns true if stored. */
bool tl_record(tl_t *t, u32 now, u32 kind, const char *app, const char *text);

u32  tl_prune(tl_t *t, u32 now);                          /* drop past retention; returns removed */
void tl_clear(tl_t *t);                                   /* wipe events (settings stay) */

/* Newest-first search. Every space-separated word of `query` must appear
 * (case-insensitive) in the app or text. Fills out[] with event indexes. */
u32  tl_search(const tl_t *t, const char *query, u32 kind_mask, u32 *out, u32 max);

bool tl_add_exclusion(tl_t *t, const char *pattern);      /* false: full / duplicate / empty */
bool tl_remove_exclusion(tl_t *t, u32 idx);
/* Cycle retention through 1 -> 7 -> 30 -> 90 -> 1. */
void tl_cycle_retention(tl_t *t);

void tl_format_age(u32 now, u32 ts, char *out, u32 cap);  /* "just now", "5 min ago", "2 h ago", "3 d ago" */

/* Text persistence. serialize returns bytes written (NUL-terminated, <= cap-1). */
u32  tl_serialize(const tl_t *t, char *buf, u32 cap);
bool tl_parse(tl_t *t, const char *text, u32 len);        /* false: not a timeline file (t left at defaults) */

#endif
