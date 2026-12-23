/* =============================================================================
 * CareOS - include/audio_mixer.h
 * Audio output: mixer interface (consumed by volume/mixer UI) + stream API.
 *
 * Output device format is fixed: 48000 Hz, stereo, signed 16-bit.
 * Streams may be opened with any rate (4000..192000), 1/2 channels, 8/16 bit;
 * the kernel converts on write.  Volumes are integer percent 0..100.
 * Backends: Intel HDA (QEMU intel-hda+hda-output) and ICH AC'97 (QEMU AC97,
 * VirtualBox default).  If neither is present, audio_available() is false and
 * the system is silent.
 * ============================================================================= */
#ifndef CAREOS_AUDIO_MIXER_H
#define CAREOS_AUDIO_MIXER_H
#include "kernel.h"

#define AUDIO_RATE          48000
#define AUDIO_MAX_STREAMS   16
#define AUDIO_NAME_MAX      16

typedef enum { AUDIO_BACKEND_NONE = 0, AUDIO_BACKEND_HDA, AUDIO_BACKEND_AC97 } audio_backend_t;

/* stream kinds (for UI grouping / icons) */
#define AUDIO_KIND_APP      0
#define AUDIO_KIND_SYSTEM   1   /* chime, notification beeps */
#define AUDIO_KIND_MEDIA    2   /* wav player */

typedef struct {
    u32  id;                      /* handle (0..AUDIO_MAX_STREAMS-1) */
    bool active;                  /* slot in use */
    u8   kind;
    u8   volume;                  /* 0..100 */
    bool muted;
    u8   level;                   /* recent peak 0..100, for VU meters */
    u32  rate; u8 channels, bits; /* source format */
    char name[AUDIO_NAME_MAX];
} audio_stream_info_t;

/* ---- lifecycle ---------------------------------------------------------- */
void  audio_init(void);                 /* PCI probe + start DMA; call after pci_init() */
bool  audio_available(void);
audio_backend_t audio_backend(void);
const char *audio_backend_name(void);
void  audio_pump(void);                 /* top up DMA ring; called from the timer tick */

/* ---- master mixer ------------------------------------------------------- */
u8    audio_master_get(void);           /* 0..100 */
void  audio_master_set(u8 percent);
bool  audio_master_muted(void);
void  audio_master_set_muted(bool m);
bool  audio_tap(i16 *mono, u32 n);      /* what plays now; false: silence */
u8    audio_master_level(void);         /* output peak 0..100 */

/* ---- per-stream mixer --------------------------------------------------- */
u32   audio_stream_count(void);         /* AUDIO_MAX_STREAMS (slot count) */
bool  audio_stream_info(u32 slot, audio_stream_info_t *out);
int   audio_stream_set_volume(u32 id, u8 percent);
int   audio_stream_set_muted(u32 id, bool m);

/* ---- stream API (kernel + syscalls) ------------------------------------- */
/* returns handle >=0 or negative errno */
int   audio_stream_open(const char *name, u32 rate, u8 channels, u8 bits, u8 kind, int owner_tid);
/* queue PCM; returns bytes consumed (may be < len when the ring is full) */
int   audio_stream_write(u32 id, const void *pcm, u32 len);
/* blocking write (yields); gives up after ~timeout_ms of no progress */
int   audio_stream_write_all(u32 id, const void *pcm, u32 len, u32 timeout_ms);
u32   audio_stream_free_bytes(u32 id);  /* room in source-format bytes (approx) */
bool  audio_stream_drained(u32 id);
u32   audio_stream_queued_ms(u32 id);   /* waiting in the stream */
const char *audio_slip_says(void);      /* QA: what audio_slip.h has worked out */
u32   audio_lead_ms(void);              /* mixed already, not heard yet */
int   audio_stream_close(u32 id, bool drain);   /* drain=true: free when finished playing */
void  audio_stream_stop(u32 id);        /* drop queued audio */
void  audio_release_task(int tid);      /* close all streams owned by a task */

/* Play a caller-owned PCM buffer asynchronously (buffer must stay valid until
 * audio_stream_drained()).  Auto-closes when done.  Returns handle or <0. */
int   audio_play_buffer(const char *name, const void *pcm, u32 len,
                        u32 rate, u8 channels, u8 bits, u8 kind);

/* ---- WAV ---------------------------------------------------------------- */
typedef struct { u32 rate; u8 channels, bits; const u8 *data; u32 len; } wav_info_t;
int   wav_parse(const u8 *file, u32 size, wav_info_t *out);   /* 0 ok */
/* load /path via VFS and start playing; returns handle or <0 */
int   audio_play_wav_file(const char *path);

/* ---- system sounds ------------------------------------------------------ */
/* Only the recorded sounds from AUDIOS/ (assets/sounds); silent without a device. */
#define SND_STARTUP     0
#define SND_NOTIFY      1
#define SND_ERROR       2
#define SND_SCREENSHOT  3
#define SND_TICK        4   /* volume change */
#define SND_LOW_BATTERY 5
#define SND_COUNT       6
void  audio_sound(int which);           /* one shared system voice; see kernel/audio.c */
void  audio_startup_chime(void);        /* = audio_sound(SND_STARTUP) */
void  audio_notify_beep(void);          /* = audio_sound(SND_NOTIFY)  */

/* ---- syscall numbers (INT 0x80, rax=nr, rbx,rcx,rdx,rsi,rdi = args) ----- */
#define SYS_AUDIO_OPEN    22  /* (rate, channels, bits)          -> handle  */
#define SYS_AUDIO_WRITE   23  /* (handle, buf, len)              -> bytes   */
#define SYS_AUDIO_CLOSE   24  /* (handle)                        -> 0       */
#define SYS_AUDIO_VOLUME  25  /* (handle|AUDIO_H_MASTER, percent)-> 0       */
#define SYS_AUDIO_CTL     26  /* (op, a, b)  see AUDIO_CTL_*                */
#define AUDIO_H_MASTER    0xFFFFu
#define AUDIO_CTL_GET_MASTER  0   /* -> percent                            */
#define AUDIO_CTL_SET_MUTE    1   /* (1,a=0/1)  master mute                */
#define AUDIO_CTL_GET_MUTE    2
#define AUDIO_CTL_BACKEND     3   /* -> audio_backend_t                    */
#define AUDIO_CTL_DRAIN       4   /* (4,a=handle) -> 1 if drained          */

/* Internal: hardware backend interface (drivers/audio_hw.c) */
#define AUDIO_RING_FRAMES  16384
bool  audio_hw_init(i16 *ring /* AUDIO_RING_FRAMES*2 samples */);
u32   audio_hw_position(void);          /* play cursor in frames within ring */
audio_backend_t audio_hw_kind(void);
void  audio_hw_hold(bool on);           /* AC97: the card stops after the piece it is at, and goes on where it was */
void  audio_hw_quiesce(void);           /* stop DMA before power-off / reboot */

#endif
