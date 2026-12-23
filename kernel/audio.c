/* =============================================================================
 * CareOS - kernel/audio.c
 * Software mixer, PCM streams, system sounds.  Hardware lives in
 * drivers/audio_hw.c.  The mixer is pumped from the timer tick (250 Hz) and keeps
 * the hardware DMA ring ~TARGET_FRAMES ahead of the play cursor.
 * Integer math only (kernel is built without SSE).
 *
 * Smoothness rules (2026-11-28):
 *  - ~150 ms of lead, so a slow GUI frame never starves the DMA engine.
 *  - Ring frames are zeroed as soon as they have played, so if the pump ever
 *    does fall behind the hardware plays silence, never a replay of old audio.
 *  - Gains glide (no zipper noise on sliders); every stream fades in over a
 *    few ms and is faded out, not chopped, when stopped or replaced.
 *  - The master bus has a soft limiter instead of a hard clip.
 *  - System sounds share one voice: they replace each other instead of
 *    stacking up, so two cues at once can never get louder than one.
 * ============================================================================= */
#include "kernel.h"
#include "audio_mixer.h"
#include "audio_slip.h"

#define STREAM_FRAMES   8192u           /* per-stream ring, 48k stereo frames */
#define STREAM_MASK     (STREAM_FRAMES - 1)
#define HW_MASK         (AUDIO_RING_FRAMES - 1)
#define TARGET_FRAMES   7200u           /* ~150 ms of lead */
#define MAX_PUMP_FRAMES 4096u
#define SAFE_FRAMES     960u            /* 20 ms: never less than this ahead */
#define DRY_TICKS       12u
#define FADE_FRAMES     240u            /* 5 ms fade in / out */
#define GAIN_ONE        65536           /* Q16 unity */
#define GAIN_SLEW       (GAIN_ONE / 480) /* full-scale gain change takes 10 ms */

typedef struct {
    bool  used, closing, muted;
    u8    kind, volume, level, ch, bits;
    int   owner;
    u32   rate;
    char  name[AUDIO_NAME_MAX];
    volatile u32 rd, wr;                 /* monotonic frame counters */
    u8    dry;                           /* ticks it has been empty */
    u32   fade_from;                     /* frames [fade_from, +FADE) ramp in */
    i32   g_cur;                         /* gliding gain, Q16 */
    /* resampler state (16.16 phase, previous source frame) */
    u32   step, frac; bool have_prev; i32 pl, pr;
    /* async source buffer (play_buffer / wav) */
    const u8 *feed; u32 feed_len, feed_pos; void *feed_owned;
    i16   ring[STREAM_FRAMES * 2];
} stream_t;

static stream_t g_st[AUDIO_MAX_STREAMS];
static i16  g_hw_ring[AUDIO_RING_FRAMES * 2] __attribute__((aligned(4096)));
static i32  g_mix[MAX_PUMP_FRAMES * 2];
static bool g_ok;
static u8   g_master = 70;
static bool g_master_muted;
static u8   g_master_level;
static i32  g_master_cur = -1;           /* gliding master gain, Q16 (-1: unset) */
static u32  g_play_abs, g_last_pos, g_wr_abs;
static bool g_primed;
/* Fast start: the ~150 ms of lead is there to ride out a slow frame, but a
 * new sound would wait behind it. When a sound starts, nothing else is
 * playing and everything queued ahead is silence, the next pump drops that
 * silence and mixes from KICK_FRAMES ahead of the play cursor instead. */
#define KICK_FRAMES 720u                 /* 15 ms: past what the card has already fetched */
static volatile bool g_kick;
/* What was mixed, in mono, for who wants to see it (audio_tap); kept only while someone asks. */
#define TAP_MASK 16383u
static i16  g_tap[TAP_MASK + 1];
static volatile u32 g_tap_until;         /* ms */
static u32  g_loud_until;                /* abs frame just after the last non-silent one written */

#ifdef AUDIO_HOST_TEST
static u64 irq_save(void) { return 0; }
static void irq_restore(u64 f) { (void)f; }
#else
static inline u64 irq_save(void) {
    u64 f; __asm__ volatile ("pushfq; cli; pop %0" : "=r"(f) :: "memory"); return f;
}
static inline void irq_restore(u64 f) {
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
}
#endif

/* perceptual (square-law) volume -> Q16 gain */
static i32 vol_gain(u8 pct) { if (pct > 100) pct = 100; return (i32)(((u32)pct * pct * (u32)GAIN_ONE) / 10000u); }
static inline i32 glide(i32 cur, i32 target) {
    if (cur < target) { cur += GAIN_SLEW; if (cur > target) cur = target; }
    else if (cur > target) { cur -= GAIN_SLEW; if (cur < target) cur = target; }
    return cur;
}

/* ── format conversion: source bytes -> stream ring (48k stereo s16) ───────── */
static inline u32 ring_room(const stream_t *s) { return STREAM_FRAMES - (s->wr - s->rd); }

static u32 conv_push(stream_t *s, const u8 *d, u32 len) {
    u32 fb = (u32)s->ch * (s->bits / 8), used = 0;
    while (used + fb <= len && ring_room(s) >= 16) {
        i32 l, r;
        if (s->bits == 8) {
            l = ((i32)d[used] - 128) << 8;
            r = s->ch == 2 ? ((i32)d[used + 1] - 128) << 8 : l;
        } else {
            l = (i16)(d[used] | (d[used + 1] << 8));
            r = s->ch == 2 ? (i16)(d[used + 2] | (d[used + 3] << 8)) : l;
        }
        used += fb;
        if (s->rate == AUDIO_RATE) {
            u32 w = s->wr & STREAM_MASK;
            s->ring[w * 2] = (i16)l; s->ring[w * 2 + 1] = (i16)r; s->wr++;
            continue;
        }
        if (!s->have_prev) { s->have_prev = true; s->pl = l; s->pr = r; s->frac = 0; continue; }
        while (s->frac < 65536 && ring_room(s) > 0) {
            u32 w = s->wr & STREAM_MASK;
            s->ring[w * 2]     = (i16)(s->pl + (((l - s->pl) * (i32)s->frac) >> 16));
            s->ring[w * 2 + 1] = (i16)(s->pr + (((r - s->pr) * (i32)s->frac) >> 16));
            s->wr++;
            s->frac += s->step;
        }
        s->frac -= 65536; s->pl = l; s->pr = r;
    }
    return used;
}

/* Cut a stream without a click: keep only the next FADE_FRAMES of what is
 * queued, faded to zero, drop the rest and the unconverted source, and make
 * whatever is written next fade in. Call with interrupts off. */
static void fade_cut(stream_t *s) {
    u32 avail = s->wr - s->rd, k = avail < FADE_FRAMES ? avail : FADE_FRAMES;
    for (u32 i = 0; i < k; i++) {
        u32 r = (s->rd + i) & STREAM_MASK;
        i32 g = (i32)(k - i);
        s->ring[r * 2]     = (i16)((s->ring[r * 2]     * g) / (i32)k);
        s->ring[r * 2 + 1] = (i16)((s->ring[r * 2 + 1] * g) / (i32)k);
    }
    s->wr = s->rd + k;
    s->feed_pos = s->feed_len;
    s->have_prev = false;
    s->fade_from = s->wr;
}

/* ── stream management ─────────────────────────────────────────────────────── */
static stream_t *get(u32 id) { return (id < AUDIO_MAX_STREAMS && g_st[id].used) ? &g_st[id] : NULL; }

int audio_stream_open(const char *name, u32 rate, u8 channels, u8 bits, u8 kind, int owner_tid) {
    if (!g_ok) return -19;                                  /* ENODEV */
    if (rate < 4000 || rate > 192000 || (channels != 1 && channels != 2) || (bits != 8 && bits != 16))
        return -22;
    u64 f = irq_save();
    for (u32 i = 0; i < AUDIO_MAX_STREAMS; i++) {
        stream_t *s = &g_st[i];
        if (s->used) continue;
        s->used = true; s->closing = false; s->muted = false;     /* claim slot first */
        s->rd = s->wr = 0; s->kind = kind; s->volume = 100; s->level = 0;
        s->dry = 0; s->fade_from = 0; s->g_cur = vol_gain(100);
        s->ch = channels; s->bits = bits; s->rate = rate; s->owner = owner_tid;
        s->step = (u32)(((u64)rate << 16) / AUDIO_RATE);
        if (!s->step) s->step = 1;
        s->frac = 0; s->have_prev = false; s->pl = s->pr = 0;
        s->feed = NULL; s->feed_len = s->feed_pos = 0; s->feed_owned = NULL;
        u32 n = 0; if (name) while (name[n] && n < AUDIO_NAME_MAX - 1) { s->name[n] = name[n]; n++; }
        s->name[n] = 0;
        irq_restore(f);
        return (int)i;
    }
    irq_restore(f);
    return -24;                                             /* EMFILE */
}

int audio_stream_write(u32 id, const void *pcm, u32 len) {
    stream_t *s = get(id);
    if (!s || s->closing || s->feed) return -9;
    bool first = s->wr == 0;
    u32 n = conv_push(s, (const u8 *)pcm, len);
    if (first && s->wr) g_kick = true;
    return (int)n;
}

int audio_stream_write_all(u32 id, const void *pcm, u32 len, u32 timeout_ms) {
    const u8 *p = (const u8 *)pcm; u32 done = 0, idle_since = timer_ms();
    while (done < len) {
        int n = audio_stream_write(id, p + done, len - done);
        if (n < 0) return done ? (int)done : n;
        if (n > 0) { done += (u32)n; idle_since = timer_ms(); continue; }
        if ((u32)(timer_ms() - idle_since) > timeout_ms) break;
        task_yield();
    }
    return (int)done;
}

u32 audio_stream_free_bytes(u32 id) {
    stream_t *s = get(id); if (!s) return 0;
    u32 frames = ring_room(s);
    u64 src_frames = (u64)frames * s->rate / AUDIO_RATE;
    return (u32)src_frames * s->ch * (s->bits / 8);
}

bool audio_stream_drained(u32 id) {
    stream_t *s = get(id);
    return !s || (s->rd == s->wr && (!s->feed || s->feed_pos >= s->feed_len));
}

u32 audio_stream_queued_ms(u32 id) { stream_t *s = get(id); return s ? (s->wr - s->rd) / (AUDIO_RATE / 1000) : 0; }
static slip_t g_slip; static bool g_slips;          /* in VirtualBox: what waits behind the card */
u32 audio_lead_ms(void) { i32 q = (i32)(g_wr_abs - g_play_abs); return (g_ok && q > 0 ? (u32)q / (AUDIO_RATE / 1000) : 0) + (g_slips ? slip_behind(&g_slip) : 0); }

static void stream_free(stream_t *s) {
    void *own = s->feed_owned;
    s->feed = NULL; s->feed_owned = NULL; s->used = false;
    if (own) kfree(own);
}

int audio_stream_close(u32 id, bool drain) {
    stream_t *s = get(id); if (!s) return -9;
    u64 f = irq_save();
    if (drain || audio_stream_drained(id)) s->closing = true;   /* pump frees it when empty */
    else { fade_cut(s); s->closing = true; }                    /* fade out, then free */
    irq_restore(f);
    return 0;
}

void audio_stream_stop(u32 id) {
    stream_t *s = get(id); if (!s) return;
    u64 f = irq_save();
    fade_cut(s);
    irq_restore(f);
}

void audio_release_task(int tid) {
    for (u32 i = 0; i < AUDIO_MAX_STREAMS; i++)
        if (g_st[i].used && g_st[i].owner == tid && tid > 0) audio_stream_close(i, false);
}

int audio_play_buffer(const char *name, const void *pcm, u32 len, u32 rate, u8 channels, u8 bits, u8 kind) {
    int id = audio_stream_open(name, rate, channels, bits, kind, 0);
    if (id < 0) return id;
    stream_t *s = &g_st[id];
    u64 f = irq_save();
    s->feed = (const u8 *)pcm; s->feed_len = len; s->feed_pos = 0;
    s->closing = true;                                      /* auto-free when drained */
    g_kick = true;
    irq_restore(f);
    return id;
}

/* ── mixer controls ────────────────────────────────────────────────────────── */
u8   audio_master_get(void) { return g_master; }
void audio_master_set(u8 p) { g_master = p > 100 ? 100 : p; }
bool audio_master_muted(void) { return g_master_muted; }
void audio_master_set_muted(bool m) { g_master_muted = m; }
u8   audio_master_level(void) { return g_master_level; }
u32  audio_stream_count(void) { return AUDIO_MAX_STREAMS; }

bool audio_stream_info(u32 slot, audio_stream_info_t *o) {
    if (slot >= AUDIO_MAX_STREAMS || !o) return false;
    stream_t *s = &g_st[slot];
    kmemset(o, 0, sizeof *o);
    o->id = slot; o->active = s->used;
    if (!s->used) return true;
    o->kind = s->kind; o->volume = s->volume; o->muted = s->muted; o->level = s->level;
    o->rate = s->rate; o->channels = s->ch; o->bits = s->bits;
    for (u32 i = 0; i < AUDIO_NAME_MAX; i++) o->name[i] = s->name[i];
    return true;
}
int audio_stream_set_volume(u32 id, u8 p) {
    stream_t *s = get(id); if (!s) return -9;
    s->volume = p > 100 ? 100 : p; return 0;
}
int audio_stream_set_muted(u32 id, bool m) {
    stream_t *s = get(id); if (!s) return -9;
    s->muted = m; return 0;
}

bool audio_available(void) { return g_ok; }
audio_backend_t audio_backend(void) { return g_ok ? audio_hw_kind() : AUDIO_BACKEND_NONE; }
const char *audio_backend_name(void) {
    switch (audio_backend()) {
        case AUDIO_BACKEND_HDA:  return "Intel HDA";
        case AUDIO_BACKEND_AC97: return "ICH AC97";
        default: return "none";
    }
}

/* Soft limiter: unity below -2.5 dBFS, then a smooth knee that approaches but
 * never reaches full scale, so overloads round off instead of crackling. */
#define LIM_T 24576
#define LIM_K (32767 - LIM_T)
static inline i32 soft_limit(i32 x) {
    if (x > LIM_T)  { i32 e = x - LIM_T;  return LIM_T + (i32)(((i64)e * LIM_K) / (e + LIM_K)); }
    if (x < -LIM_T) { i32 e = -x - LIM_T; return -LIM_T - (i32)(((i64)e * LIM_K) / (e + LIM_K)); }
    return x;
}

/* ── the pump ──────────────────────────────────────────────────────────────── */
void audio_pump(void) {
    static volatile bool busy;
    if (!g_ok || busy) return;
    busy = true;

    u32 pos = audio_hw_position() & HW_MASK;
    u32 played = (pos - g_last_pos) & HW_MASK;
    /* A position a little behind the last one is the card's way of rounding,
     * not a whole ring played: skipping that much would drop a third of a second. */
    if (played > AUDIO_RING_FRAMES - 1024) { pos = g_last_pos; played = 0; }
    /* Silence what has just played: if the pump is ever late, the DMA engine
     * runs into zeros rather than replaying a stale piece of the last sound. */
    for (u32 i = 0; i < played; i++) {
        u32 w = (g_last_pos + i) & HW_MASK;
        g_hw_ring[w * 2] = 0; g_hw_ring[w * 2 + 1] = 0;
    }
    g_play_abs += played;
    g_last_pos = pos;
    if (g_slips) {
        u32 lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
        audio_hw_hold(slip_step(&g_slip, (u64)hi << 32 | lo, played, (i32)(g_play_abs - g_loud_until) > (i32)AUDIO_RATE));
    }
    if (!g_primed) { g_wr_abs = g_play_abs + 256; g_primed = true; }
    i32 queued = (i32)(g_wr_abs - g_play_abs);
    if (queued < 0) { g_wr_abs = g_play_abs + 256; queued = 256; }   /* underrun: resync */
    if (g_kick) {
        g_kick = false;
        /* a stream already under way (rd > 0, not finished) keeps its timing */
        bool others = false;
        for (u32 k = 0; k < AUDIO_MAX_STREAMS; k++)
            if (g_st[k].used && g_st[k].rd > 0 && !audio_stream_drained(k)) others = true;
        u32 start = g_play_abs + KICK_FRAMES;
        if (!others && queued > (i32)KICK_FRAMES && (i32)(g_loud_until - start) <= 0) {
            g_wr_abs = start;              /* the frames from here on are silence: overwrite them */
            queued = (i32)KICK_FRAMES;
        }
    }
    i32 want = (i32)TARGET_FRAMES - queued;
    if (want <= 0) { busy = false; return; }
    u32 n = (u32)want > MAX_PUMP_FRAMES ? MAX_PUMP_FRAMES : (u32)want;
    if (n > AUDIO_RING_FRAMES - (u32)queued - 64) n = AUDIO_RING_FRAMES - (u32)queued - 64;

    /* The lead is built from sound: where a stream's writer has not been by yet,
     * silence is put in only when the card would run dry otherwise. */
    for (u32 k = 0; k < AUDIO_MAX_STREAMS; k++) {
        stream_t *s = &g_st[k];
        if (!s->used || s->closing || s->feed || !s->wr) continue;
        u32 have = s->wr - s->rd, least = queued < (i32)SAFE_FRAMES ? SAFE_FRAMES - (u32)queued : 0;
        if (have) s->dry = 0; else if (s->dry < DRY_TICKS) s->dry++; else continue;      /* it has stopped: the others need their lead */
        if (have < least) have = least;
        if (n > have) n = have;
    }
    if (!n) { busy = false; return; }

    kmemset(g_mix, 0, n * 2 * sizeof(i32));
    for (u32 k = 0; k < AUDIO_MAX_STREAMS; k++) {
        stream_t *s = &g_st[k];
        if (!s->used) continue;
        if (s->feed && s->feed_pos < s->feed_len)
            s->feed_pos += conv_push(s, s->feed + s->feed_pos, s->feed_len - s->feed_pos);
        u32 avail = s->wr - s->rd; if (avail > n) avail = n;
        i32 target = s->muted ? 0 : vol_gain(s->volume);
        i32 g = s->g_cur;
        i32 peak = 0;
        for (u32 i = 0; i < avail; i++) {
            u32 abs = s->rd + i, r = abs & STREAM_MASK;
            i32 l = s->ring[r * 2], rr = s->ring[r * 2 + 1];
            i32 al = l < 0 ? -l : l, ar = rr < 0 ? -rr : rr;
            if (al > peak) peak = al;
            if (ar > peak) peak = ar;
            g = glide(g, target);
            i32 ge = g;
            u32 since = abs - s->fade_from;
            if (since < FADE_FRAMES) ge = (i32)(((i64)g * (i32)since) / (i32)FADE_FRAMES);
            g_mix[i * 2]     += (i32)(((i64)l  * ge) >> 16);
            g_mix[i * 2 + 1] += (i32)(((i64)rr * ge) >> 16);
        }
        s->g_cur = avail ? g : target;
        s->rd += avail;
        u32 lv = (u32)peak * 100 / 32768 * (s->muted ? 0 : 1);
        s->level = lv >= s->level ? (u8)lv : (u8)(s->level - (s->level > 2 ? 2 : s->level));
        if (s->closing && s->rd == s->wr && (!s->feed || s->feed_pos >= s->feed_len))
            stream_free(s);
    }

    i32 mtarget = g_master_muted ? 0 : vol_gain(g_master);
    if (g_master_cur < 0) g_master_cur = mtarget;
    i32 mg = g_master_cur;
    i32 peak = 0;
    bool tap = (i32)(g_tap_until - timer_ms()) > 0;
    for (u32 i = 0; i < n; i++) {
        mg = glide(mg, mtarget);
        i32 l = soft_limit((i32)(((i64)g_mix[i * 2] * mg) >> 16));
        i32 r = soft_limit((i32)(((i64)g_mix[i * 2 + 1] * mg) >> 16));
        i32 al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
        if (al > peak) peak = al;
        if (ar > peak) peak = ar;
        u32 w = (g_wr_abs + i) & HW_MASK;
        g_hw_ring[w * 2] = (i16)l; g_hw_ring[w * 2 + 1] = (i16)r;
        if (tap) g_tap[(g_wr_abs + i) & TAP_MASK] = (i16)((l + r) / 2);
        if (l | r) g_loud_until = g_wr_abs + i + 1;
    }
    g_master_cur = mg;
    g_wr_abs += n;
    u32 lv = (u32)peak * 100 / 32768;
    g_master_level = lv >= g_master_level ? (u8)lv : (u8)(g_master_level - (g_master_level > 2 ? 2 : g_master_level));
    busy = false;
}

/* The n (up to 4096) samples around what the speakers play now. False: silence. */
bool audio_tap(i16 *mono, u32 n) {
    bool on = (i32)(g_tap_until - timer_ms()) > 0;
    g_tap_until = timer_ms() + 1000;
    u32 from = g_play_abs - n / 2;
    if (!on || (i32)(g_loud_until - from) <= 0) return false;
    for (u32 i = 0; i < n; i++) mono[i] = g_tap[(from + i) & TAP_MASK];
    return true;
}

#ifndef AUDIO_HOST_TEST
const char *audio_slip_says(void) {
    static char t[96]; ksprintf(t, "behind %u, lag %d, most %d, held %d", g_slips ? slip_behind(&g_slip) : 0, g_slip.lag, g_slip.most, (i32)g_slip.holding); return t;
}
#endif
void audio_init(void) {
    kmemset(g_hw_ring, 0, sizeof g_hw_ring);
    if (audio_hw_init(g_hw_ring)) {
        g_ok = true;
#ifndef AUDIO_HOST_TEST
        g_slips = audio_hw_kind() == AUDIO_BACKEND_AC97 && pci_find_device(0x80EE, 0xCAFE);
#endif
        serial_write("[audio] ready: "); serial_write(audio_backend_name()); serial_write("\n");
#ifdef AUDIO_SELFTEST
        { extern void audio_selftest(void); audio_selftest(); }
#endif
    } else {
        serial_write("[audio] no supported device (system sounds off)\n");
    }
}

#ifndef AUDIO_HOST_TEST
/* ── WAV ───────────────────────────────────────────────────────────────────── */
static u32 rd32(const u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static u32 rd16(const u8 *p) { return p[0] | (p[1] << 8); }

int wav_parse(const u8 *f, u32 size, wav_info_t *o) {
    if (size < 44 || kmemcmp(f, "RIFF", 4) || kmemcmp(f + 8, "WAVE", 4)) return -1;
    u32 p = 12; bool have_fmt = false;
    while (p + 8 <= size) {
        u32 clen = rd32(f + p + 4);
        if (!kmemcmp(f + p, "fmt ", 4) && clen >= 16 && p + 8 + clen <= size) {
            u32 fmt = rd16(f + p + 8);
            if (fmt != 1 && fmt != 0xFFFE) return -2;           /* PCM only */
            o->channels = (u8)rd16(f + p + 10);
            o->rate = rd32(f + p + 12);
            o->bits = (u8)rd16(f + p + 22);
            have_fmt = true;
        } else if (!kmemcmp(f + p, "data", 4)) {
            if (!have_fmt) return -3;
            o->data = f + p + 8;
            o->len = clen > size - p - 8 ? size - p - 8 : clen;
            if ((o->channels != 1 && o->channels != 2) || (o->bits != 8 && o->bits != 16)) return -4;
            u32 fb = (u32)o->channels * (o->bits / 8);
            o->len -= o->len % fb;
            return 0;
        }
        p += 8 + clen + (clen & 1);
    }
    return -5;
}

int audio_play_wav_file(const char *path) {
    if (!g_ok) return -19;
    fs_node_t *n = vfs_resolve_path(path);
    if (!n || n->type != FS_FILE) return -2;
    const u8 *d = (const u8 *)vfs_file_str(n);
    wav_info_t w;
    if (wav_parse(d, n->size, &w) != 0) return -22;
    u8 *copy = (u8 *)kmalloc(w.len);                       /* own the PCM; file may change */
    if (!copy) return -12;
    kmemcpy(copy, w.data, w.len);
    const char *base = path; for (const char *c = path; *c; c++) if (*c == '/') base = c + 1;
    int id = audio_stream_open(base, w.rate, w.channels, w.bits, AUDIO_KIND_MEDIA, 0);
    if (id < 0) { kfree(copy); return id; }
    stream_t *s = &g_st[id];
    u64 f = irq_save();
    s->feed = copy; s->feed_owned = copy; s->feed_len = w.len; s->feed_pos = 0; s->closing = true;
    g_kick = true;
    irq_restore(f);
    return id;
}

/* ── system sounds ─────────────────────────────────────────────────────────
 * Only the recorded sounds from AUDIOS/ (assets/sounds/*.pcm: 48 kHz stereo
 * s16, loudness-matched by tools/gen-sounds.sh, linked in by the Makefile).
 * There is no synthesised or PC-speaker fallback: with no audio device the
 * system is silent.
 *
 * They share one voice. A new sound replaces the one playing (with a short
 * fade) unless the one playing matters more: a notification never talks over
 * the startup sound, an error or a screenshot. */
extern const u8 snd_startup_start[], snd_startup_end[], snd_notify_start[], snd_notify_end[];
extern const u8 snd_error_start[], snd_error_end[], snd_screenshot_start[], snd_screenshot_end[];
extern const u8 snd_tick_start[], snd_tick_end[], snd_battery_start[], snd_battery_end[];

static const struct { const char *nm; const u8 *a, *b; u8 prio; } SYS[SND_COUNT] = {
    [SND_STARTUP]     = { "startup",    snd_startup_start,    snd_startup_end,    3 },
    [SND_NOTIFY]      = { "notify",     snd_notify_start,     snd_notify_end,     1 },
    [SND_ERROR]       = { "error",      snd_error_start,      snd_error_end,      2 },
    [SND_SCREENSHOT]  = { "screenshot", snd_screenshot_start, snd_screenshot_end, 2 },
    [SND_TICK]        = { "tick",       snd_tick_start,       snd_tick_end,       0 },
    /* Ready for a battery driver: CareOS has no ACPI AML interpreter, so it
     * cannot read _BST yet and nothing plays this outside "play --battery". */
    [SND_LOW_BATTERY] = { "battery",    snd_battery_start,    snd_battery_end,    2 },
};

static int g_sys_id = -1, g_sys_which = -1;
static u32 g_sys_started;

void audio_sound(int which) {
    if (!g_ok || which < 0 || which >= SND_COUNT) return;
    u32 now = timer_ms();
    u64 f = irq_save();
    stream_t *cur = (g_sys_id >= 0 && g_st[g_sys_id].used && g_st[g_sys_id].kind == AUDIO_KIND_SYSTEM &&
                     !audio_stream_drained((u32)g_sys_id)) ? &g_st[g_sys_id] : NULL;
    if (cur) {
        if (SYS[which].prio < SYS[g_sys_which].prio) { irq_restore(f); return; }
        /* the same cue again within 120 ms (a burst of notifications): one is enough */
        if (which == g_sys_which && which != SND_TICK && (u32)(now - g_sys_started) < 120) { irq_restore(f); return; }
        fade_cut(cur);
    }
    irq_restore(f);
    u32 len = (u32)(SYS[which].b - SYS[which].a) & ~3u;     /* whole stereo frames */
    int id = audio_play_buffer(SYS[which].nm, SYS[which].a, len, AUDIO_RATE, 2, 16, AUDIO_KIND_SYSTEM);
    if (id >= 0) { g_sys_id = id; g_sys_which = which; g_sys_started = now; }
}
void audio_startup_chime(void) { audio_sound(SND_STARTUP); }
void audio_notify_beep(void)   { audio_sound(SND_NOTIFY); }

/* ── boot self-test (build with -DAUDIO_SELFTEST; used by qa/) ─────────────── */
#ifdef AUDIO_SELFTEST
static u8  st_a[8000 + 44];
static i16 st_b[44100 * 2], st_c[44100 * 2];
static void st_wavhdr(u8 *h, u32 rate, u8 ch, u8 bits, u32 dlen) {
    kmemcpy(h, "RIFF", 4); kmemcpy(h + 8, "WAVEfmt ", 8); kmemcpy(h + 36, "data", 4);
    u32 v[] = { 36 + dlen, 16 };
    kmemcpy(h + 4, &v[0], 4); kmemcpy(h + 16, &v[1], 4);
    u16 fmt = 1, c = ch, ba = (u16)(ch * bits / 8), bp = bits; u32 br = rate * ba;
    kmemcpy(h + 20, &fmt, 2); kmemcpy(h + 22, &c, 2); kmemcpy(h + 24, &rate, 4);
    kmemcpy(h + 28, &br, 4); kmemcpy(h + 32, &ba, 2); kmemcpy(h + 34, &bp, 2); kmemcpy(h + 40, &dlen, 4);
}
void audio_selftest(void) {
    wav_info_t wi;
    /* A: 8-bit 8 kHz mono WAV, 1000 Hz square, 1 s -> exercises wav_parse + resample */
    st_wavhdr(st_a, 8000, 1, 8, 8000);
    for (u32 i = 0; i < 8000; i++) st_a[44 + i] = ((i / 4) & 1) ? 128 + 90 : 128 - 90;
    int r = wav_parse(st_a, sizeof st_a, &wi);
    serial_write(r == 0 && wi.rate == 8000 && wi.bits == 8 && wi.len == 8000 ? "[audio-test] wav_parse OK\n" : "[audio-test] wav_parse FAIL\n");
    audio_play_buffer("testA", wi.data, wi.len, wi.rate, wi.channels, wi.bits, AUDIO_KIND_MEDIA);
    serial_write("[audio-test] A: 1000Hz 8bit/8k mono at t=0\n");
    timer_wait(1500);
    /* B (500 Hz, L+R) and C (1500 Hz, 16-bit 44.1k stereo, stream vol 50) mixed */
    for (u32 i = 0; i < 44100; i++) {
        st_b[i * 2] = st_b[i * 2 + 1] = ((i / 44) % 2) ? 6000 : -6000;       /* ~500 Hz */
        st_c[i * 2] = st_c[i * 2 + 1] = ((i / 15) % 2) ? 12000 : -12000;     /* ~1470 Hz */
    }
    int b = audio_play_buffer("testB", st_b, sizeof st_b / 2, 44100, 2, 16, AUDIO_KIND_APP);
    int c = audio_play_buffer("testC", st_c, sizeof st_c / 2, 44100, 2, 16, AUDIO_KIND_APP);
    if (c >= 0) audio_stream_set_volume((u32)c, 50);
    serial_write("[audio-test] B+C mixed (500Hz@6000 + 1470Hz@12000*50%) at t=1.5s\n");
    timer_wait(1500);
    audio_master_set(50);
    audio_play_buffer("testA2", wi.data, wi.len, wi.rate, wi.channels, wi.bits, AUDIO_KIND_MEDIA);
    serial_write("[audio-test] A again with master=50% at t=3s\n");
    timer_wait(1500);
    audio_master_set(100);
    audio_sound(SND_STARTUP);
    serial_write("[audio-test] startup sound at t=4.5s\n");
    (void)b;
}
#endif
#endif
