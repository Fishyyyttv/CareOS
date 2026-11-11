/* tests/host/test_applife.c -- lifecycle state machine with a mock process table. */
#include "pure.h"
#include "applife.h"
#include <assert.h>

static u32 clock_ms;
typedef struct { bool alive; bool exited; int code; bool quit_req, killed, suspended; } proc_t;
static proc_t procs[8];
static int next_handle, fail_spawn;
static int ev_log[64][2]; static int n_ev;

static int m_spawn(const char *id, const char *exec, void *c) {
    (void)id; (void)exec; (void)c;
    if (fail_spawn) return -1;
    int h = next_handle++;
    procs[h] = (proc_t){ .alive = true };
    return h;
}
static int m_poll(int h, int *code, void *c) { (void)c; if (procs[h].exited) { *code = procs[h].code; return 1; } return 0; }
static void m_quit(int h, void *c) { (void)c; procs[h].quit_req = true; }
static void m_kill(int h, void *c) { (void)c; procs[h].killed = true; procs[h].exited = true; procs[h].code = 137; }
static void m_susp(int h, bool on, void *c) { (void)c; procs[h].suspended = on; }
static u32 m_now(void *c) { (void)c; return clock_ms; }
static void m_ev(al_event_t e, const char *id, int arg, void *c) {
    (void)c; (void)id;
    if (n_ev < 64) { ev_log[n_ev][0] = e; ev_log[n_ev][1] = arg; n_ev++; }
}
static bool saw(al_event_t e) { for (int i = 0; i < n_ev; i++) if (ev_log[i][0] == (int)e) return true; return false; }

static void reset(void) {
    al_ops_t o = { m_spawn, m_poll, m_quit, m_kill, m_susp, m_now, m_ev, 0 };
    al_init(&o);
    memset(procs, 0, sizeof procs); next_handle = 0; fail_spawn = 0; n_ev = 0; clock_ms = 1000;
}

int main(void) {
    reset();
    assert(al_register("a", "/apps/a/main", false, true) == 0);
    assert(al_register("b", "/apps/b/main", true, true) == 0);
    assert(al_launch("zzz") == AL_ERR_UNKNOWN);
    assert(al_state("a") == AL_STOPPED);

    /* launch a, then b: a is paused (no background permission), b runs */
    assert(al_launch("a") == AL_OK && al_state("a") == AL_RUNNING && !strcmp(al_foreground(), "a"));
    assert(al_launch("b") == AL_OK && al_state("a") == AL_PAUSED && procs[0].suspended && !strcmp(al_foreground(), "b"));
    /* focus a: b has background permission, so keeps running */
    assert(al_focus("a") == AL_OK && al_state("a") == AL_RUNNING && !procs[0].suspended && al_state("b") == AL_BACKGROUND);
    assert(saw(AL_EV_PAUSED) && saw(AL_EV_RESUMED) && saw(AL_EV_BACKGROUNDED));
    /* launching an already running app focuses it */
    assert(al_launch("b") == AL_FOCUSED_EXISTING && !strcmp(al_foreground(), "b") && al_state("a") == AL_PAUSED);

    /* graceful quit */
    assert(al_quit("b", false) == AL_OK && al_state("b") == AL_STOPPING && procs[1].quit_req && al_foreground() == NULL);
    al_tick();
    assert(al_state("b") == AL_STOPPING);
    procs[1].exited = true; procs[1].code = 0;
    al_tick();
    assert(al_state("b") == AL_STOPPED && al_last_exit("b") == 0 && saw(AL_EV_QUIT));

    /* quit of an unresponsive app is forced after the grace period */
    assert(al_quit("a", false) == AL_OK);            /* paused -> resumed to be able to exit */
    assert(!procs[0].suspended);
    clock_ms += AL_QUIT_GRACE_MS - 1; al_tick();
    assert(al_state("a") == AL_STOPPING && !procs[0].killed);
    clock_ms += 1; al_tick();
    assert(procs[0].killed && al_state("a") == AL_STOPPED);   /* kill status is a quit, not a crash */
    assert(al_quit("a", false) == AL_ERR_BAD_STATE);

    /* crash -> prompt -> restart */
    n_ev = 0;
    assert(al_launch("a") == AL_OK);
    int h = next_handle - 1;
    procs[h].exited = true; procs[h].code = 139;
    al_tick();
    assert(al_state("a") == AL_CRASHED && al_restart_pending("a") && al_crash_count("a") == 1 && al_last_exit("a") == 139);
    assert(saw(AL_EV_CRASHED) && saw(AL_EV_RESTART_PROMPT) && !saw(AL_EV_GAVE_UP));
    assert(al_launch("a") == AL_ERR_BAD_STATE);      /* must answer the prompt first */
    assert(al_restart_answer("a", true) == AL_OK && al_state("a") == AL_RUNNING && !al_restart_pending("a"));
    assert(al_restart_answer("a", true) == AL_ERR_BAD_STATE);

    /* crash -> decline */
    procs[next_handle - 1].exited = true; procs[next_handle - 1].code = 1;
    clock_ms += 1000; al_tick();
    assert(al_state("a") == AL_CRASHED && al_crash_count("a") == 2);
    assert(al_restart_answer("a", false) == AL_OK && al_state("a") == AL_STOPPED);

    /* third crash inside the window is a crash loop: no prompt */
    assert(al_launch("a") == AL_OK);
    procs[next_handle - 1].exited = true; procs[next_handle - 1].code = 1;
    clock_ms += 1000; al_tick();
    assert(al_state("a") == AL_CRASHED && al_crash_loop("a") && !al_restart_pending("a") && saw(AL_EV_GAVE_UP));
    assert(al_restart_answer("a", true) == AL_ERR_BAD_STATE);
    assert(al_quit("a", false) == AL_OK && al_state("a") == AL_STOPPED);   /* dismiss */

    /* crashes outside the window do not accumulate */
    clock_ms += AL_CRASH_WINDOW_MS + 1;
    assert(al_launch("a") == AL_OK);
    procs[next_handle - 1].exited = true; procs[next_handle - 1].code = 2;
    al_tick();
    assert(al_crash_count("a") == 1 && !al_crash_loop("a") && al_restart_pending("a"));
    assert(al_restart_answer("a", false) == AL_OK);

    /* spawn failure, forced quit, unregister */
    fail_spawn = 1;
    assert(al_launch("a") == AL_ERR_SPAWN && al_state("a") == AL_STOPPED);
    fail_spawn = 0;
    assert(al_launch("b") == AL_OK);
    assert(al_quit("b", true) == AL_OK && procs[next_handle - 1].killed);
    al_tick();
    assert(al_state("b") == AL_STOPPED);
    assert(al_launch("b") == AL_OK);
    al_unregister("b");
    assert(procs[next_handle - 1].killed && al_state("b") == AL_STOPPED && al_foreground() == NULL);
    assert(al_launch("b") == AL_ERR_UNKNOWN);

    /* table full */
    reset();
    char id[16];
    for (int i = 0; i < AL_MAX_APPS; i++) { sprintf(id, "x%d", i); assert(al_register(id, "/x", false, true) == 0); }
    assert(al_register("overflow", "/x", false, true) == -1);
    assert(al_register("x3", "/y", true, true) == 0);   /* update in place */
    puts("applife OK");
    return 0;
}
