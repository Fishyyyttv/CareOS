/* apps/applife.c -- application lifecycle state machine. See applife.h. */
#include "applife.h"

typedef struct {
    bool  used;
    char  id[AL_ID_MAX];
    char  exec[AL_EXEC_MAX];
    bool  background_ok, single_instance;
    al_state_t state;
    int   handle;
    int   last_exit;
    bool  forced;                    /* STOPPING and already killed */
    u32   stop_deadline;
    u32   crash_t[AL_MAX_CRASHES + 1];
    u32   n_crash;
    bool  prompt, loop;
} slot_t;

static al_ops_t ops;
static slot_t   apps[AL_MAX_APPS];
static int      fg = -1;

static bool seq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void scopy(char *d, u32 max, const char *s) {
    u32 i = 0;
    while (s && s[i] && i + 1 < max) { d[i] = s[i]; i++; }
    d[i] = '\0';
}
static u32 now(void) { return ops.now_ms ? ops.now_ms(ops.ctx) : 0; }
static void emit(al_event_t e, const slot_t *s, int arg) {
    if (ops.event) ops.event(e, s->id, arg, ops.ctx);
}
static int find(const char *id) {
    if (!id) return -1;
    for (int i = 0; i < AL_MAX_APPS; i++) if (apps[i].used && seq(apps[i].id, id)) return i;
    return -1;
}
static bool live(const slot_t *s) {
    return s->state == AL_RUNNING || s->state == AL_BACKGROUND || s->state == AL_PAUSED;
}

void al_init(const al_ops_t *o) {
    ops = *o;
    for (int i = 0; i < AL_MAX_APPS; i++) apps[i].used = false;
    fg = -1;
}

int al_register(const char *id, const char *exec, bool background_ok, bool single) {
    if (!id || !*id || !exec) return -1;
    int i = find(id);
    if (i < 0) {
        for (i = 0; i < AL_MAX_APPS && apps[i].used; i++) {}
        if (i == AL_MAX_APPS) return -1;
        slot_t *s = &apps[i];
        s->used = true;
        scopy(s->id, AL_ID_MAX, id);
        s->state = AL_STOPPED; s->handle = -1; s->last_exit = 0; s->forced = false;
        s->n_crash = 0; s->prompt = s->loop = false;
    }
    scopy(apps[i].exec, AL_EXEC_MAX, exec);
    apps[i].background_ok = background_ok;
    apps[i].single_instance = single;
    return 0;
}

static void drop_fg_if(int i) { if (fg == i) fg = -1; }

void al_unregister(const char *id) {
    int i = find(id);
    if (i < 0) return;
    slot_t *s = &apps[i];
    if (live(s) || s->state == AL_STOPPING) { if (ops.kill) ops.kill(s->handle, ops.ctx); }
    drop_fg_if(i);
    s->used = false;
}

/* Blur the current foreground app (if any, and not `except`). */
static void blur_fg(int except) {
    if (fg < 0 || fg == except) return;
    slot_t *o = &apps[fg];
    if (o->state == AL_RUNNING) {
        if (o->background_ok) { o->state = AL_BACKGROUND; emit(AL_EV_BACKGROUNDED, o, 0); }
        else {
            if (ops.suspend) ops.suspend(o->handle, true, ops.ctx);
            o->state = AL_PAUSED; emit(AL_EV_PAUSED, o, 0);
        }
    }
    fg = -1;
}

al_result_t al_focus(const char *id) {
    int i = find(id);
    if (i < 0) return AL_ERR_UNKNOWN;
    slot_t *s = &apps[i];
    if (!live(s)) return AL_ERR_BAD_STATE;
    if (fg == i && s->state == AL_RUNNING) return AL_OK;
    blur_fg(i);
    if (s->state == AL_PAUSED) {
        if (ops.suspend) ops.suspend(s->handle, false, ops.ctx);
        emit(AL_EV_RESUMED, s, 0);
    }
    s->state = AL_RUNNING;
    fg = i;
    emit(AL_EV_FOCUSED, s, 0);
    return AL_OK;
}

static al_result_t start(int i) {
    slot_t *s = &apps[i];
    int h = ops.spawn ? ops.spawn(s->id, s->exec, ops.ctx) : -1;
    if (h < 0) { s->state = AL_STOPPED; return AL_ERR_SPAWN; }
    blur_fg(i);
    s->handle = h; s->state = AL_RUNNING; s->forced = false; s->prompt = false;
    fg = i;
    emit(AL_EV_STARTED, s, 0);
    return AL_OK;
}

al_result_t al_launch(const char *id) {
    int i = find(id);
    if (i < 0) return AL_ERR_UNKNOWN;
    slot_t *s = &apps[i];
    if (live(s)) { al_focus(id); return AL_FOCUSED_EXISTING; }
    if (s->state == AL_STOPPING) return AL_ERR_BAD_STATE;
    if (s->state == AL_CRASHED && s->prompt) return AL_ERR_BAD_STATE;   /* answer the prompt */
    return start(i);
}

al_result_t al_quit(const char *id, bool force) {
    int i = find(id);
    if (i < 0) return AL_ERR_UNKNOWN;
    slot_t *s = &apps[i];
    if (s->state == AL_CRASHED) { s->state = AL_STOPPED; s->prompt = false; return AL_OK; }
    if (!live(s) && s->state != AL_STOPPING) return AL_ERR_BAD_STATE;
    if (s->state == AL_PAUSED && ops.suspend) ops.suspend(s->handle, false, ops.ctx);  /* must run to exit */
    drop_fg_if(i);
    if (s->state != AL_STOPPING) { s->state = AL_STOPPING; s->forced = false; s->stop_deadline = now() + AL_QUIT_GRACE_MS; }
    if (force) { if (ops.kill) ops.kill(s->handle, ops.ctx); s->forced = true; }
    else if (!s->forced && ops.request_quit) ops.request_quit(s->handle, ops.ctx);
    return AL_OK;
}

static void proc_exited(int i, int code) {
    slot_t *s = &apps[i];
    bool stopping = s->state == AL_STOPPING;
    s->last_exit = code;
    s->handle = -1;
    drop_fg_if(i);
    if (stopping || code == 0) {
        s->state = AL_STOPPED;
        emit(AL_EV_QUIT, s, code);
        return;
    }
    s->state = AL_CRASHED;
    u32 t = now();
    /* keep only crashes inside the window, then add this one */
    u32 k = 0;
    for (u32 j = 0; j < s->n_crash; j++)
        if ((u32)(t - s->crash_t[j]) < AL_CRASH_WINDOW_MS) s->crash_t[k++] = s->crash_t[j];
    s->n_crash = k;
    if (s->n_crash > AL_MAX_CRASHES) s->n_crash = AL_MAX_CRASHES;   /* ring: drop oldest */
    if (s->n_crash == AL_MAX_CRASHES) {
        for (u32 j = 1; j < s->n_crash; j++) s->crash_t[j - 1] = s->crash_t[j];
        s->n_crash--;
    }
    s->crash_t[s->n_crash++] = t;
    emit(AL_EV_CRASHED, s, code);
    s->loop = (int)s->n_crash >= AL_MAX_CRASHES;
    if (s->loop) { s->prompt = false; emit(AL_EV_GAVE_UP, s, (int)s->n_crash); }
    else { s->prompt = true; emit(AL_EV_RESTART_PROMPT, s, (int)s->n_crash); }
}

void al_tick(void) {
    for (int i = 0; i < AL_MAX_APPS; i++) {
        slot_t *s = &apps[i];
        if (!s->used || s->handle < 0) continue;
        if (!(live(s) || s->state == AL_STOPPING)) continue;
        int code = 0;
        if (ops.poll && ops.poll(s->handle, &code, ops.ctx)) { proc_exited(i, code); continue; }
        if (s->state == AL_STOPPING && !s->forced && (i32)(now() - s->stop_deadline) >= 0) {
            if (ops.kill) ops.kill(s->handle, ops.ctx);
            s->forced = true;
            if (ops.poll && ops.poll(s->handle, &code, ops.ctx)) proc_exited(i, code);
        }
    }
}

al_result_t al_restart_answer(const char *id, bool yes) {
    int i = find(id);
    if (i < 0) return AL_ERR_UNKNOWN;
    slot_t *s = &apps[i];
    if (s->state != AL_CRASHED || !s->prompt) return AL_ERR_BAD_STATE;
    s->prompt = false;
    if (!yes) { s->state = AL_STOPPED; return AL_OK; }
    return start(i);
}

al_state_t al_state(const char *id) { int i = find(id); return i < 0 ? AL_STOPPED : apps[i].state; }
const char *al_foreground(void) { return fg >= 0 ? apps[fg].id : 0; }
bool al_restart_pending(const char *id) { int i = find(id); return i >= 0 && apps[i].prompt; }
bool al_crash_loop(const char *id) { int i = find(id); return i >= 0 && apps[i].loop; }
int  al_crash_count(const char *id) { int i = find(id); return i < 0 ? 0 : (int)apps[i].n_crash; }
int  al_last_exit(const char *id) { int i = find(id); return i < 0 ? 0 : apps[i].last_exit; }
const char *al_state_name(al_state_t s) {
    static const char *const n[] = { "stopped", "running", "background", "paused", "stopping", "crashed" };
    return (u32)s <= AL_CRASHED ? n[s] : "?";
}
