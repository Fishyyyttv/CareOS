/* apps/media_int.h -- state shared by the two halves of the player:
 * apps/media_play.c (requests, WAV/FLAC/MP3) and apps/av_play.c (FFmpeg:
 * video, AAC, Opus, Vorbis). Not for the GUI: it uses media_play.h. */
#ifndef CAREOS_MEDIA_INT_H
#define CAREOS_MEDIA_INT_H
#include "media_play.h"

extern volatile bool mp_stop, mp_pause, mp_req;
extern volatile bool mp_muted;          /* the page asked for no sound (autoplay muted) */
extern volatile i32  mp_seek_ms;        /* a seek the GUI asked for, -1 none */
extern media_status_t mp_st;
extern int mp_task;
extern volatile u8 mp_volume;          /* 0..100, the page's video.volume */
extern volatile u32 mp_dropped, mp_shown;   /* pictures dropped late / shown */

void mp_set_error(const char *msg, const char *title);
#ifdef HOST_TEST
static inline u64 mp_irq_off(void) { return 0; }
static inline void mp_irq_on(u64 f) { (void)f; }
#else
static inline u64 mp_irq_off(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void mp_irq_on(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }
#endif

/* apps/av_play.c. Both run in the player task and return when playback ends,
 * fails (mp_set_error) or is stopped / replaced. */
void av_play_url(const char *url, const char *title);
void av_play_mem(const u8 *data, u32 len, const char *title);
/* A page's Media Source session (web_mse_*), from start_ms. */
void av_play_mse(int session, const char *title, u32 start_ms);

#endif
