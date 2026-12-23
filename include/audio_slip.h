/* include/audio_slip.h -- how much sound has piled up behind the card?
 *
 * In VirtualBox the machine's own time, and the card with it, now and then
 * stands still and then hurries to catch up. The PC's speakers do not wait:
 * once the reserve kept behind the card (SLIP_RESERVE_MS) is used up there is
 * a gap, and what the card hands over while catching up stays queued for good:
 * every sound is that much later from then on, up to a second. The processor's
 * counter does not stand still, so the card's lag, and the pile, can be worked
 * out: programs are told, and a video waits for its sound. While sound plays the
 * pile stays (it also bridges the next stop); once it is quiet the card is held
 * for as long, and the next sound comes at once. No kernel calls in here: tests/host/test_audio_slip.c. */
#ifndef CAREOS_AUDIO_SLIP_H
#define CAREOS_AUDIO_SLIP_H
#include "kernel.h"

#define SLIP_RESERVE_MS 180              /* measured: qa/linux/chirp.ps1 */
#define SLIP_BEYOND_MS  170              /* and in the PC's own sound system, always (likewise) */
#define SLIP_WORTH_MS   40               /* a smaller pile is let be */
#define SLIP_WINDOW_MS  20000

typedef struct {
    bool on, holding;
    u64  t0, last, frames;               /* counter at the start and last time; frames played since */
    u64  q;                              /* the counter's steps in a millisecond of the card's, x 256 */
    i64  real_ns, held_from;             /* by the counter */
    i64  low, low_before; u64 window;    /* the least lag lately is no lag at all */
    i32  lag, most;                      /* ms: now, and the most since the pile was last played off */
} slip_t;

/* One look: the counter, and the frames played since the last. True: the card should be held. */
static inline bool slip_step(slip_t *s, u64 tsc, u32 played, bool quiet) {
    if (!s->on) { s->on = true; s->t0 = s->last = tsc; return false; }
    u64 dt = tsc - s->last; s->last = tsc;
    if (!s->holding) s->frames += played;
    u64 ms = s->frames / 48;
    if (ms < 1000) return false;
    if (!s->q) { s->q = ((tsc - s->t0) << 8) / ms; s->real_ns = (i64)(ms * 1000000u); s->low = s->low_before = 0; s->window = ms; return false; }
    if (dt > s->q * 20) dt = s->q * 20;                      /* over 5 s: the PC slept */
    s->real_ns += (i64)(dt * 1000000u / (s->q >> 8));
    if (s->holding) {
        if (s->real_ns - s->held_from < (i64)(s->most - SLIP_RESERVE_MS) * 1000000) return true;
        s->t0 += tsc - (s->t0 + (s->frames / 48) * s->q / 256);  /* the time held is not the card's */
        s->real_ns = (i64)(ms * 1000000u); s->low = s->low_before = 0; s->window = ms;
        s->holding = false; s->lag = s->most = 0; return false;
    }
    if (ms % 1000 < 5) s->q = ((tsc - s->t0) << 8) / ms;
    i64 raw = s->real_ns - (i64)(s->frames * 62500u / 3u);
    if (raw < s->low) s->low = raw;
    if (ms - s->window >= SLIP_WINDOW_MS) { s->low_before = s->low; s->low = raw; s->window = ms; }
    i64 base = s->low < s->low_before ? s->low : s->low_before;
    s->lag = (i32)((raw - base) / 1000000);
    if (s->lag > s->most) s->most = s->lag;
    if (quiet && ms > 4000 && s->most - SLIP_RESERVE_MS >= SLIP_WORTH_MS && s->lag < 15) { s->holding = true; s->held_from = s->real_ns; return true; }
    return false;
}
/* What the card has handed over and nobody has heard yet, ms. */
static inline u32 slip_behind(const slip_t *s) {
    i32 pile = s->most > SLIP_RESERVE_MS ? s->most - SLIP_RESERVE_MS : 0, b = SLIP_RESERVE_MS + pile - s->lag;
    return SLIP_BEYOND_MS + (b > 0 ? (u32)b : 0);
}
#endif
