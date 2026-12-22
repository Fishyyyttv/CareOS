/* CareOS kernel/linux/pulse.h -- the sound server Linux programs look for.
 * They speak PulseAudio's protocol to a socket; what they play goes to the
 * CareOS mixer. The protocol and nothing else: bytes in, bytes and voices out,
 * no kernel calls, so tests/host/test_pulse.c can run it on a PC, too. */
#ifndef CAREOS_PULSE_H
#define CAREOS_PULSE_H
#include "pure.h"

typedef struct {
    i64  (*send)(void *io, const u8 *b, u32 n);             /* bytes taken; 0: full; < 0: gone */
    int  (*open)(const char *name, u32 rate, u32 ch);       /* a voice for i16, 1 or 2 channels; < 0: none */
    u32  (*write)(int v, const i16 *pcm, u32 frames);       /* frames taken */
    u32  (*queued)(int v);                                  /* ms waiting in the voice */
    u32  (*behind)(int v);                                  /* ms until what is written now is heard */
    void (*stop)(int v);                                    /* forget what waits */
    void (*close)(int v);                                   /* after it has played what waits */
    void (*level)(int v, u32 pct, bool muted);
    u32  (*master)(bool *muted);                            /* 0..100 */
    u64  (*now)(void);                                      /* us since 1970 */
} pl_ops_t;

typedef struct pl_client pl_client_t;
void pl_init(const pl_ops_t *ops);
pl_client_t *pl_client_new(void *io);                       /* NULL: no memory */
void pl_client_free(pl_client_t *c);
void pl_client_input(pl_client_t *c, const u8 *b, u32 n);
void pl_client_run(pl_client_t *c);                         /* every few ms: play, ask for more, send */
bool pl_client_dead(const pl_client_t *c);
bool pl_client_playing(const pl_client_t *c);
/* one frame of any format it takes, as i16 left and right (mono: left) */
void pl_frame(u32 fmt, u32 ch, const u8 *p, i16 out[2]);
u32  pl_volume_pct(u32 v);                                  /* PulseAudio's volume as the mixer's percent */
#endif
