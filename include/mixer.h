/* CareOS include/mixer.h -- system sound mixer interface.
 *
 * Two halves:
 *   1. The mixer CORE (gui/mixer.c): always present. Owns master volume/mute and
 *      the per-app stream table, and turns them into a gain the audio layer can
 *      apply. Works with no audio driver at all (stub: the only audible output
 *      is the PC speaker, which only has mute, so master mute drives it).
 *   2. An optional BACKEND (struct mixer_backend): the audio driver implements
 *      this and calls mixer_register_backend() from its init. Every field is
 *      optional (NULL = not supported / use the core's value).
 *
 * --- For the audio-driver author ---------------------------------------------
 *   - Call mixer_register_backend(&my_ops) once the device is up. The mixer
 *     immediately pushes the current master volume/mute with ops->apply_master.
 *   - When an app opens an audio stream, call mixer_stream_open("AppName"); keep
 *     the returned id. Close with mixer_stream_close(id).
 *   - While mixing, scale each stream by mixer_stream_gain(id) (fixed point,
 *     MIXER_UNITY = 1.0) -- it already includes master volume and both mutes. If
 *     your hardware has a master attenuator, implement apply_master and mix with
 *     mixer_stream_gain_nomaster(id) instead.
 *   - Report playback level (0..100) with mixer_stream_set_level(id, lvl) to
 *     animate the meters in the Sound popover (optional).
 *   - All functions are callable from the GUI task and from syscall context;
 *     they never block or allocate.
 */
#ifndef CAREOS_MIXER_H
#define CAREOS_MIXER_H
#include "kernel.h"

#define MIXER_MAX_STREAMS 12
#define MIXER_NAME_MAX    24
#define MIXER_UNITY       256          /* gain fixed point: 256 == 1.0 */
#define MIXER_SYSTEM_STREAM 0          /* always-present "System sounds" stream */

typedef struct {
    int  id;                           /* stable while the stream is open */
    char name[MIXER_NAME_MAX];
    int  volume;                       /* 0..100 */
    bool muted;
    int  level;                        /* 0..100 recent playback level, 0 if unknown */
} mixer_stream_info_t;

typedef struct mixer_backend {
    const char *name;                                     /* e.g. "AC97", "HDA" */
    void (*apply_master)(int volume_pct, bool muted);     /* program the hardware */
    int  (*read_master)(void);                            /* hardware volume 0..100, or <0 unknown */
    void (*stream_changed)(int id, int volume_pct, bool muted);   /* optional notification */
} mixer_backend_t;

/* ---- Backend registration -------------------------------------------------- */
void        mixer_register_backend(const mixer_backend_t *be);
const char *mixer_backend_name(void);          /* "stub (PC speaker)" when none registered */
bool        mixer_has_backend(void);

/* ---- Master ------------------------------------------------------------------ */
int   mixer_master_volume(void);               /* 0..100 */
void  mixer_set_master_volume(int pct);
bool  mixer_master_muted(void);
void  mixer_set_master_muted(bool muted);      /* also silences the PC speaker */

/* ---- Streams ------------------------------------------------------------------ */
int   mixer_stream_open(const char *app_name); /* id >= 0, or -1 when the table is full;
                                                  same name twice returns the same id */
void  mixer_stream_close(int id);
u32   mixer_stream_count(void);
bool  mixer_stream_at(u32 index, mixer_stream_info_t *out);   /* enumerate open streams */
bool  mixer_stream_get(int id, mixer_stream_info_t *out);
void  mixer_stream_set_volume(int id, int pct);
void  mixer_stream_set_muted(int id, bool muted);
void  mixer_stream_set_level(int id, int level_pct);

/* ---- Gain for the mixing code ------------------------------------------------- */
int   mixer_stream_gain(int id);               /* master * stream * mutes, 0..MIXER_UNITY */
int   mixer_stream_gain_nomaster(int id);      /* stream * stream mute only */

/* ---- UI (gui/shellext.c) ------------------------------------------------------- */
void  mixer_ui_toggle(i32 anchor_x);           /* open/close the Sound popover */
bool  mixer_ui_open(void);
#endif
