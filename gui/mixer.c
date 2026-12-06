/* CareOS gui/mixer.c -- sound mixer core (see include/mixer.h).
 *
 * Policy only: master volume/mute, a small per-app stream table, and the gain
 * maths. No audio driver is required; an optional backend is notified of changes.
 * Volumes are session state (not persisted yet). */
#include "kernel.h"
#include "gui.h"
#include "mixer.h"
#include "audio_mixer.h"

typedef struct {
    bool used;
    char name[MIXER_NAME_MAX];
    int  volume;
    bool muted;
    int  level;
} mstream_t;

static mstream_t s_streams[MIXER_MAX_STREAMS];
static int  s_master = 80;
static bool s_master_muted = false;
static const mixer_backend_t *s_be = NULL;
static bool s_inited = false;

static int clamp_pct(int v) { return v < 0 ? 0 : (v > 100 ? 100 : v); }

static void mixer_init_once(void) {
    if (s_inited) return;
    s_inited = true;
    s_master_muted = speaker_muted();
    s_streams[MIXER_SYSTEM_STREAM].used = true;
    kstrcpy(s_streams[MIXER_SYSTEM_STREAM].name, "System sounds");
    s_streams[MIXER_SYSTEM_STREAM].volume = 100;
}

static void push_master(void) {
    if (s_be && s_be->apply_master) s_be->apply_master(s_master, s_master_muted);
}

void mixer_register_backend(const mixer_backend_t *be) {
    mixer_init_once();
    s_be = be;
    if (be && be->read_master) {
        int v = be->read_master();
        if (v >= 0) s_master = clamp_pct(v);
    }
    push_master();
}
bool mixer_has_backend(void) { return s_be != NULL; }
const char *mixer_backend_name(void) {
    return (s_be && s_be->name) ? s_be->name : "stub (PC speaker, mute only)";
}

int  mixer_master_volume(void) { mixer_init_once(); return s_master; }
void mixer_set_master_volume(int pct) {
    mixer_init_once();
    int v = clamp_pct(pct);
    bool changed = v != s_master;
    s_master = v; push_master();
    /* A tick at the new level. While a slider is dragged, at most one every
     * 90 ms, so it ticks rather than buzzes. */
    static u32 last_tick;
    u32 now = timer_ms();
    if (changed && !s_master_muted && wm_pref_ui_sounds() && (u32)(now - last_tick) >= 90) {
        last_tick = now;
        audio_sound(SND_TICK);
    }
}
bool mixer_master_muted(void) {
    mixer_init_once();
    if (!s_be) s_master_muted = speaker_muted();   /* the top bar may have toggled it directly */
    return s_master_muted;
}
void mixer_set_master_muted(bool m) {
    mixer_init_once();
    s_master_muted = m;
    speaker_set_muted(m);       /* the one real output until an audio driver lands */
    push_master();
}

int mixer_stream_open(const char *app_name) {
    mixer_init_once();
    if (!app_name || !app_name[0]) app_name = "App";
    for (int i = 0; i < MIXER_MAX_STREAMS; i++)
        if (s_streams[i].used && !kstrncmp(s_streams[i].name, app_name, MIXER_NAME_MAX - 1)) return i;
    for (int i = 1; i < MIXER_MAX_STREAMS; i++) {
        if (s_streams[i].used) continue;
        kmemset(&s_streams[i], 0, sizeof s_streams[i]);
        s_streams[i].used = true;
        s_streams[i].volume = 100;
        u32 n = 0;
        while (app_name[n] && n < MIXER_NAME_MAX - 1) { s_streams[i].name[n] = app_name[n]; n++; }
        return i;
    }
    return -1;
}
void mixer_stream_close(int id) {
    if (id <= MIXER_SYSTEM_STREAM || id >= MIXER_MAX_STREAMS) return;
    kmemset(&s_streams[id], 0, sizeof s_streams[id]);
}
static bool valid(int id) { mixer_init_once(); return id >= 0 && id < MIXER_MAX_STREAMS && s_streams[id].used; }

u32 mixer_stream_count(void) {
    mixer_init_once();
    u32 c = 0;
    for (int i = 0; i < MIXER_MAX_STREAMS; i++) if (s_streams[i].used) c++;
    return c;
}
static void fill(int id, mixer_stream_info_t *o) {
    o->id = id;
    kstrcpy(o->name, s_streams[id].name);
    o->volume = s_streams[id].volume;
    o->muted = s_streams[id].muted;
    o->level = s_streams[id].level;
}
bool mixer_stream_at(u32 index, mixer_stream_info_t *out) {
    mixer_init_once();
    u32 c = 0;
    for (int i = 0; i < MIXER_MAX_STREAMS; i++) {
        if (!s_streams[i].used) continue;
        if (c++ == index) { if (out) fill(i, out); return true; }
    }
    return false;
}
bool mixer_stream_get(int id, mixer_stream_info_t *out) {
    if (!valid(id)) return false;
    if (out) fill(id, out);
    return true;
}
static void notify_be(int id) {
    if (s_be && s_be->stream_changed) s_be->stream_changed(id, s_streams[id].volume, s_streams[id].muted);
}
void mixer_stream_set_volume(int id, int pct) { if (!valid(id)) return; s_streams[id].volume = clamp_pct(pct); notify_be(id); }
void mixer_stream_set_muted(int id, bool m) { if (!valid(id)) return; s_streams[id].muted = m; notify_be(id); }
void mixer_stream_set_level(int id, int lvl) { if (valid(id)) s_streams[id].level = clamp_pct(lvl); }

int mixer_stream_gain_nomaster(int id) {
    if (!valid(id) || s_streams[id].muted) return 0;
    return s_streams[id].volume * MIXER_UNITY / 100;
}
int mixer_stream_gain(int id) {
    if (mixer_master_muted()) return 0;
    return mixer_stream_gain_nomaster(id) * s_master / 100;
}
