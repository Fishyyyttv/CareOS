/* gui/careflow/careflow_runner.h -- CareFlow's runner service (kernel side).
 * Owns the loaded rule set, watches folders / the clock / launched apps once
 * every couple of seconds, and executes matching rules through the VFS and
 * the desktop. The rule model and matching are in careflow.c (host-tested). */
#ifndef CAREOS_CAREFLOW_RUNNER_H
#define CAREOS_CAREFLOW_RUNNER_H
#include "kernel.h"
#include "careflow.h"

cf_set_t *careflow_rules(void);
void      careflow_session_start(void);          /* after sign-in: load ~/.careflow */
void      careflow_session_end(void);
void      careflow_tick(void);                   /* every frame; self-throttled */
void      careflow_save(void);                   /* write ~/.careflow */
void      careflow_rule_changed(u32 idx);        /* the editor edited rule idx: forget its folder snapshot */
bool      careflow_running(void);                /* master switch */
void      careflow_set_running(bool on);
/* Runs rule idx right now (for a file rule: on every file already in the folder).
 * Returns the number of actions that succeeded; `report` gets a one-line summary. */
u32       careflow_run_now(u32 idx, char *report, u32 cap);
void      careflow_downloads_path(char *out);    /* ~/Downloads */
const char *careflow_last_log(void);             /* last thing the runner did, "" if nothing */

/* Opens/focuses an app window by display name ("Notes", "CareFlow"); never games. */
bool       cf_open_app_named(const char *name);
/* mkdir -p on the VFS. Returns the leaf directory or NULL. */
fs_node_t *cf_vfs_mkdirp(const char *path);
/* Appends text to a file (created on demand, with parent dirs); keeps only the last ~8 KB. */
bool       cf_vfs_append_tail(const char *path, const char *text);

#endif
