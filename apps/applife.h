/* apps/applife.h -- application lifecycle layer (pure, host-tested).
 *
 * Tracks every launchable app through
 *
 *      STOPPED --launch--> RUNNING <--focus/blur--> BACKGROUND | PAUSED
 *                             |  quit            \
 *                             v                   '--(exit != 0)--> CRASHED
 *                          STOPPING --exit/kill--> STOPPED
 *
 * and owns the policy: one foreground app at a time, a blurred app keeps
 * running (BACKGROUND) only when its manifest allows it, otherwise it is
 * PAUSED; quit is graceful first, forced after a grace period; a crashed app
 * raises a restart prompt, and a crash loop (more than AL_MAX_CRASHES within
 * AL_CRASH_WINDOW_MS) stops offering restarts.
 *
 * All process control goes through al_ops_t, so the same logic drives native
 * ELF tasks in the kernel (apps/appman_glue.c) and mocks in tests. */
#ifndef CAREOS_APPLIFE_H
#define CAREOS_APPLIFE_H
#include "pure.h"

#define AL_MAX_APPS         24
#define AL_ID_MAX           32
#define AL_EXEC_MAX         128
#define AL_QUIT_GRACE_MS    2000u
#define AL_CRASH_WINDOW_MS  60000u
#define AL_MAX_CRASHES      3

typedef enum { AL_STOPPED = 0, AL_RUNNING, AL_BACKGROUND, AL_PAUSED, AL_STOPPING, AL_CRASHED } al_state_t;

typedef enum {
    AL_EV_STARTED, AL_EV_FOCUSED, AL_EV_BACKGROUNDED, AL_EV_PAUSED, AL_EV_RESUMED,
    AL_EV_QUIT,            /* clean exit (arg = exit code) */
    AL_EV_CRASHED,         /* arg = exit code */
    AL_EV_RESTART_PROMPT,  /* arg = crash count in the window; ask the user */
    AL_EV_GAVE_UP          /* crash loop: do not offer restart */
} al_event_t;

typedef enum {
    AL_OK = 0, AL_FOCUSED_EXISTING = 1, AL_ERR_UNKNOWN = -1, AL_ERR_SPAWN = -2,
    AL_ERR_BAD_STATE = -3, AL_ERR_FULL = -4
} al_result_t;

typedef struct {
    int  (*spawn)(const char *id, const char *exec, void *ctx);      /* handle >= 0, or < 0 */
    int  (*poll)(int handle, int *exit_code, void *ctx);             /* 1 once exited */
    void (*request_quit)(int handle, void *ctx);                     /* optional */
    void (*kill)(int handle, void *ctx);
    void (*suspend)(int handle, bool on, void *ctx);                 /* optional */
    u32  (*now_ms)(void *ctx);
    void (*event)(al_event_t ev, const char *id, int arg, void *ctx);/* optional */
    void *ctx;
} al_ops_t;

void al_init(const al_ops_t *ops);

/* Register (or update) an app. background_ok: may keep running when blurred. */
int  al_register(const char *id, const char *exec, bool background_ok, bool single_instance);
void al_unregister(const char *id);            /* kills it first if running */

al_result_t al_launch(const char *id);         /* start, or focus when already running */
al_result_t al_focus(const char *id);          /* make foreground; resumes if paused */
al_result_t al_quit(const char *id, bool force);
void        al_tick(void);                     /* poll exits, grace deadlines */

/* Answer a restart prompt. yes relaunches; no leaves the app STOPPED. */
al_result_t al_restart_answer(const char *id, bool yes);

al_state_t  al_state(const char *id);
const char *al_foreground(void);               /* id or NULL */
bool        al_restart_pending(const char *id);
bool        al_crash_loop(const char *id);
int         al_crash_count(const char *id);    /* crashes inside the window */
int         al_last_exit(const char *id);
const char *al_state_name(al_state_t s);

#endif
