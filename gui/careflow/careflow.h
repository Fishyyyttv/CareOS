/* gui/careflow/careflow.h -- CareFlow: visual automation rules (pure, host-tested).
 *
 * A rule is  WHEN <trigger>  [IF <condition> ...]  DO <action> ... .
 *   triggers:   a file appears in a folder, a time of day, an app is launched
 *   conditions: file name / extension / size tests (only meaningful for file
 *               triggers; ignored-as-true for time and app triggers)
 *   actions:    move the file to a folder, sort it into a type folder
 *               (Images/Documents/...), copy it, show a notification, open an app
 * This file holds the data model, the text storage format, the type classifier,
 * matching, and the runner core (new-file detection, daily-time dedupe, action
 * planning/execution through an ops table). The kernel glue (careflow_runner.c)
 * supplies ops that touch the VFS and the desktop.
 */
#ifndef CAREOS_CAREFLOW_H
#define CAREOS_CAREFLOW_H
#include "pure.h"

#define CF_MAX_RULES   16
#define CF_MAX_CONDS   2
#define CF_MAX_ACTIONS 3
#define CF_NAME        32
#define CF_ARG         96
#define CF_KNOWN_MAX   128

typedef enum { CFT_NONE = 0, CFT_FILE_APPEARS, CFT_TIME_DAILY, CFT_APP_LAUNCHED, CFT_COUNT } cf_trig_t;
typedef enum {
    CFC_NONE = 0, CFC_EXT_IS, CFC_NAME_CONTAINS, CFC_NAME_STARTS, CFC_SIZE_OVER_KB, CFC_SIZE_UNDER_KB,
    CFC_COUNT
} cf_cond_t;
typedef enum {
    CFA_NONE = 0, CFA_MOVE_TO, CFA_SORT_BY_TYPE, CFA_COPY_TO, CFA_NOTIFY, CFA_OPEN_APP, CFA_COUNT
} cf_act_t;

typedef struct { u8 kind; char arg[24]; u32 num; } cf_cond_item_t;
typedef struct { u8 kind; char arg[CF_ARG]; } cf_act_item_t;

typedef struct {
    char name[CF_NAME];
    bool enabled;
    u8   trig;                       /* cf_trig_t */
    char targ[CF_ARG];               /* folder path or app name */
    u8   hour, minute;               /* CFT_TIME_DAILY */
    cf_cond_item_t conds[CF_MAX_CONDS];
    cf_act_item_t  acts[CF_MAX_ACTIONS];
    /* runtime, never saved */
    u32  last_day;                   /* yyyymmdd the time trigger last fired */
    u32  fired;                      /* times it has run this session */
} cf_rule_t;

typedef struct { cf_rule_t rules[CF_MAX_RULES]; u32 n; } cf_set_t;

/* What happened, handed to the matcher. */
typedef struct {
    u8          trig;                /* cf_trig_t */
    const char *folder;              /* FILE: the watched folder */
    const char *file;                /* FILE: the new file's name */
    u32         size;                /* FILE: bytes */
    const char *app;                 /* APP: the launched app's name */
    u32         hour, minute, day;   /* TIME: now (day = yyyymmdd) */
} cf_event_t;

/* ---- helpers -------------------------------------------------------------- */
const char *cf_trig_name(u32 k);
const char *cf_cond_name(u32 k);
const char *cf_act_name(u32 k);
const char *cf_type_folder(const char *filename);        /* "Images", "Documents", ..., "Other" */
bool        cf_ieq(const char *a, const char *b);        /* case-insensitive equal */
bool        cf_icontains(const char *h, const char *needle);
bool        cf_ext_is(const char *filename, const char *exts);   /* exts: "png,jpg" */

/* ---- rules ---------------------------------------------------------------- */
void cf_rule_clear(cf_rule_t *r);
int  cf_set_add(cf_set_t *s, const cf_rule_t *r);         /* index or -1 */
void cf_set_remove(cf_set_t *s, u32 i);
void cf_template_sort_downloads(cf_rule_t *r, const char *downloads_path);
void cf_template_morning_notes(cf_rule_t *r);
void cf_template_big_files(cf_rule_t *r, const char *downloads_path);
void cf_describe(const cf_rule_t *r, char *out, u32 cap);   /* "When a file appears in ... do ..." */

/* ---- matching & storage --------------------------------------------------- */
bool cf_conds_match(const cf_rule_t *r, const char *file, u32 size);
bool cf_match(cf_rule_t *r, const cf_event_t *e);           /* TIME triggers also update last_day */
void cf_time_prime(cf_set_t *s, u32 hour, u32 minute, u32 day); /* don't catch up on times already past */

u32  cf_save(const cf_set_t *s, char *out, u32 cap);
bool cf_load(cf_set_t *s, const char *text, u32 len);

/* ---- runner core ---------------------------------------------------------- */
typedef struct {
    bool (*move_file)(const char *folder, const char *file, const char *dest_dir, void *ctx);
    bool (*copy_file)(const char *folder, const char *file, const char *dest_dir, void *ctx);
    void (*notify)(const char *text, void *ctx);
    bool (*open_app)(const char *name, void *ctx);
    void *ctx;
} cf_ops_t;

/* Runs the rule's actions for one event. Returns the number of actions that
 * succeeded. `home` resolves relative destinations ("Sorted" -> <home>/Sorted). */
u32 cf_execute(const cf_rule_t *r, const cf_event_t *e, const cf_ops_t *ops, const char *home);

/* Per-rule memory of the files already seen in the watched folder. */
typedef struct { u32 h[CF_KNOWN_MAX]; u32 n; bool primed; } cf_known_t;
u32  cf_hash(const char *s);
bool cf_known_new(cf_known_t *k, const char *name);       /* true the first time a name shows up */
void cf_known_reset(cf_known_t *k);

#endif
