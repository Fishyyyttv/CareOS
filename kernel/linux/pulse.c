/* CareOS kernel/linux/pulse.c -- see pulse.h. The protocol is PulseAudio's
 * "native" one, version 22: every packet is five big-endian words (length,
 * channel, offset, offset, flags) and a body; on channel -1 a command with
 * tagged values, on any other the sound of that stream. */
#include "pulse.h"

#define VERSION   22u
#define NONE      0xFFFFFFFFu
#define PKT_MAX   65536u
#define OUT_MAX   262144u
#define STREAMS   16u
#define CHANS     8u
#define BUF_MAX   1048576u                                  /* bytes waiting in a stream */
#define LATE_US   40000u                                    /* the card still has more than that when the last of a stream has gone to it */
#define LEAD_MS   90u                                       /* kept in the mixer: a late turn is not heard */
#define NORM      0x10000u                                  /* full volume */

enum { C_ERROR = 0, C_REPLY = 2, C_PLAY = 3, C_PLAY_END = 4, C_REC = 5, C_AUTH = 8, C_NAME = 9, C_FIND_SINK = 10, C_FIND_SOURCE = 11, C_DRAIN = 12,
       C_STAT = 13, C_LATENCY = 14, C_SERVER = 20, C_SINK = 21, C_SINKS = 22, C_SOURCE = 23, C_SOURCES = 24, C_MODULES = 26, C_CLIENT = 27, C_CLIENTS = 28,
       C_INPUT = 29, C_INPUTS = 30, C_OUTPUTS = 32, C_SAMPLES = 34, C_SUBSCRIBE = 35, C_INPUT_VOLUME = 37, C_CORK = 41, C_FLUSH = 42, C_TRIGGER = 43,
       C_STREAM_NAME = 46, C_PREBUF = 60, C_REQUEST = 61, C_OVERFLOW = 62, C_UNDERFLOW = 63, C_MOVE = 67, C_INPUT_MUTE = 69, C_BUFFER = 72,
       C_RATE = 74, C_STREAM_PROPS = 81, C_CLIENT_PROPS = 82, C_STREAM_UNPROP = 84, C_CLIENT_UNPROP = 85, C_STARTED = 86, C_CARDS = 89 };
enum { E_ACCESS = 1, E_COMMAND = 2, E_INVALID = 3, E_NOENTITY = 5, E_PROTOCOL = 7, E_TOOLARGE = 18, E_NOTSUPPORTED = 19 };
enum { F_U8 = 0, F_S16LE = 3, F_S16BE, F_F32LE, F_F32BE, F_S32LE, F_S32BE, F_S24LE, F_S24BE, F_S2432LE, F_S2432BE };

typedef struct {
    bool used, corked, playing, trig, early, muted; char name[64];
    u64 empty;                                              /* since when there is nothing left to hand on; 0: there is */
    u32 fmt, ch, rate, fs; u8 map[CHANS]; u32 vol[CHANS];
    u8 *buf; u32 cap, rd, n;                                /* a ring of whole frames */
    u32 tlength, prebuf, minreq;
    i64 asked;                                              /* requested and not here yet; below 0: more came than was asked for */
    u64 wrote, played, last;                                /* last: when it wrote, us */
    u64 told, told_wrote; u32 blocks, dry;                  /* since the last line about it in the log: when, what it had written, in how many pieces; how often it ran dry */
    u8 part[32]; u32 npart;                                 /* part: a frame cut in two by a packet's end */
    int voice; bool draining; u32 drain_tag;
} stream_t;
struct pl_client {
    pl_client_t *next; void *io; bool dead, authed; u32 id; char name[64];
    u8 hdr[20]; u32 nhdr, chan, left; bool late;            /* the packet being read; late: its sound found no room */
    u8 *pkt; u32 npkt;
    u8 *out; u32 outlen, outcap;
    stream_t st[STREAMS];
};
static const pl_ops_t *ops; static u32 s_ids; static pl_client_t *s_all;
void pl_init(const pl_ops_t *o) { ops = o; }

/* ── sound ────────────────────────────────────────────────────────────────── */
static u32 width(u32 f) { return f == F_U8 ? 1 : f == F_S16LE || f == F_S16BE ? 2 : f == F_S24LE || f == F_S24BE ? 3 : f >= F_F32LE && f <= F_S2432BE ? 4 : 0; }
static i32 f32_s16(u32 b) {                                 /* the kernel computes without floats */
    i32 e = (i32)(b >> 23 & 255) - 127; u32 m = (b & 0x7FFFFF) | 0x800000; i32 v;
    if (e == 128 && (b & 0x7FFFFF)) return 0;               /* not a number */
    if (e >= 0) v = 32767; else if (e < -16) return 0;
    else { u32 sh = (u32)(8 - e); v = (i32)((m + (1u << (sh - 1))) >> sh); if (v > 32767) v = 32767; }   /* m * 2^(e-23) * 2^15 */
    return b >> 31 ? -v : v;
}
static i32 sample(u32 f, const u8 *p) {
    #define LE4 ((u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24)
    #define BE4 ((u32)p[3] | (u32)p[2] << 8 | (u32)p[1] << 16 | (u32)p[0] << 24)
    switch (f) {
        case F_U8:       return ((i32)p[0] - 128) * 256;
        case F_S16LE:    return (i16)(p[0] | p[1] << 8);
        case F_S16BE:    return (i16)(p[1] | p[0] << 8);
        case F_S24LE:    return (i16)(p[1] | p[2] << 8);
        case F_S24BE:    return (i16)(p[1] | p[0] << 8);
        case F_S32LE:    return (i16)(LE4 >> 16);
        case F_S32BE:    return (i16)(BE4 >> 16);
        case F_S2432LE:  return (i16)(LE4 >> 8);
        case F_S2432BE:  return (i16)(BE4 >> 8);
        case F_F32LE:    return f32_s16(LE4);
        case F_F32BE:    return f32_s16(BE4);
    }
    return 0;
}
static i16 clip(i32 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
/* Channel positions: 1/5/8/10.. left, 2/6/9/11.. right, 0 mono, 3 front centre, 7 the low one. */
static void mix(const stream_t *s, const u8 *p, i16 out[2]) {
    u32 w = width(s->fmt);
    if (s->ch <= 2) { out[0] = (i16)sample(s->fmt, p); out[1] = s->ch == 2 ? (i16)sample(s->fmt, p + w) : out[0]; return; }
    i32 l = 0, r = 0;
    for (u32 i = 0; i < s->ch; i++) {
        i32 v = sample(s->fmt, p + i * w); u8 m = s->map[i];
        if (m == 1) l += v; else if (m == 2) r += v;
        else if (m == 7) continue;
        else {
            v = v * 181 / 256;                              /* -3 dB */
            bool left = m == 5 || m == 8 || m == 10, right = m == 6 || m == 9 || m == 11;
            if (!right) l += v;
            if (!left) r += v;
        }
    }
    out[0] = clip(l * 5 / 8); out[1] = clip(r * 5 / 8);
}
void pl_frame(u32 fmt, u32 ch, const u8 *p, i16 out[2]) {
    stream_t s; kmemset(&s, 0, sizeof s); s.fmt = fmt; s.ch = ch;
    static const u8 M[CHANS] = { 1, 2, 3, 7, 5, 6, 10, 11 }; kmemcpy(s.map, M, CHANS);
    mix(&s, p, out);
}
/* Theirs is a cube, the mixer's a square: pct = 100 * v^(3/2). */
u32 pl_volume_pct(u32 v) {
    if (v >= NORM) return 100;
    u64 x = (((u64)v * v * v >> 20) * 10000) >> 28; u32 r = 0;
    while ((u64)(r + 1) * (r + 1) <= x) r++;
    return r ? r : v > NORM / 50;
}
static u64 us(const stream_t *s, u64 bytes) { return bytes / s->fs * 1000000 / s->rate; }
static u32 bytes(const stream_t *s, u32 ms) { return (u32)((u64)s->rate * ms / 1000) * s->fs; }
static void loud(stream_t *s) {
    u32 m = 0; for (u32 i = 0; i < s->ch; i++) if (s->vol[i] > m) m = s->vol[i];
    if (s->voice >= 0) ops->level(s->voice, pl_volume_pct(m), s->muted);
}

/* ── what goes back ───────────────────────────────────────────────────────── */
static bool room(pl_client_t *c, u32 n) {
    if (c->dead) return false;
    if (c->outlen + n > OUT_MAX) { c->dead = true; return false; }
    if (c->outlen + n > c->outcap) {
        u32 cap = c->outcap ? c->outcap : 4096; while (cap < c->outlen + n) cap *= 2;
        u8 *b = (u8 *)kmalloc(cap); if (!b) { c->dead = true; return false; }
        if (c->out) { kmemcpy(b, c->out, c->outlen); kfree(c->out); }
        c->out = b; c->outcap = cap;
    }
    return true;
}
static void raw(pl_client_t *c, const void *p, u32 n) { if (room(c, n)) { kmemcpy(c->out + c->outlen, p, n); c->outlen += n; } }
static void b1(pl_client_t *c, u32 v) { u8 b = (u8)v; raw(c, &b, 1); }
static void b4(pl_client_t *c, u32 v) { u8 b[4] = { (u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v }; raw(c, b, 4); }
static void w_u32(pl_client_t *c, u32 v) { b1(c, 'L'); b4(c, v); }
static void w_u8(pl_client_t *c, u32 v) { b1(c, 'B'); b1(c, v); }
static void w_big(pl_client_t *c, char t, u64 v) { b1(c, (u8)t); b4(c, (u32)(v >> 32)); b4(c, (u32)v); }
static void w_bool(pl_client_t *c, bool v) { b1(c, v ? '1' : '0'); }
static void w_str(pl_client_t *c, const char *s) { if (!s) { b1(c, 'N'); return; } b1(c, 't'); raw(c, s, (u32)kstrlen(s) + 1); }
static void w_spec(pl_client_t *c, u32 f, u32 ch, u32 rate) { b1(c, 'a'); b1(c, f); b1(c, ch); b4(c, rate); }
static void w_map(pl_client_t *c, const u8 *m, u32 n) { b1(c, 'm'); b1(c, n); raw(c, m, n); }
static void w_vol(pl_client_t *c, const u32 *v, u32 n) { b1(c, 'v'); b1(c, n); for (u32 i = 0; i < n; i++) b4(c, v[i]); }
static void w_time(pl_client_t *c, u64 t) { b1(c, 'T'); b4(c, (u32)(t / 1000000)); b4(c, (u32)(t % 1000000)); }
static void w_prop(pl_client_t *c, const char *k, const char *v) { u32 n = (u32)kstrlen(v) + 1; w_str(c, k); w_u32(c, n); b1(c, 'x'); b4(c, n); raw(c, v, n); }
static void w_format(pl_client_t *c) { b1(c, 'f'); w_u8(c, 1); b1(c, 'P'); b1(c, 'N'); }     /* plain PCM */
static u32 open_pkt(pl_client_t *c, u32 cmd, u32 tag) { u32 at = c->outlen; b4(c, 0); b4(c, NONE); b4(c, 0); b4(c, 0); b4(c, 0); w_u32(c, cmd); w_u32(c, tag); return at; }
static void close_pkt(pl_client_t *c, u32 at) {
    if (c->dead) return;
    u32 n = c->outlen - at - 20; u8 *p = c->out + at;
    p[0] = (u8)(n >> 24); p[1] = (u8)(n >> 16); p[2] = (u8)(n >> 8); p[3] = (u8)n;
}
static void fail(pl_client_t *c, u32 tag, u32 e) { u32 at = open_pkt(c, C_ERROR, tag); w_u32(c, e); close_pkt(c, at); }
static void ok(pl_client_t *c, u32 tag) { close_pkt(c, open_pkt(c, C_REPLY, tag)); }
static void event(pl_client_t *c, u32 cmd, u32 ch) { u32 at = open_pkt(c, cmd, NONE); w_u32(c, ch); close_pkt(c, at); }

/* ── what comes in ────────────────────────────────────────────────────────── */
typedef struct { const u8 *p, *e; bool bad; } rd_t;
static u32 g1(rd_t *r) { if (r->bad || r->p >= r->e) { r->bad = true; return 0; } return *r->p++; }
static u32 g4(rd_t *r) { u32 v = g1(r) << 24; v |= g1(r) << 16; v |= g1(r) << 8; return v | g1(r); }
static bool tag(rd_t *r, char t) { if (g1(r) != (u8)t) r->bad = true; return !r->bad; }
static u32 r_u32(rd_t *r) { return tag(r, 'L') ? g4(r) : 0; }
static bool r_bool(rd_t *r) { u32 t = g1(r); if (t != '0' && t != '1') r->bad = true; return t == '1'; }
static const char *r_str(rd_t *r) {
    u32 t = g1(r);
    if (t == 'N') return 0;
    const char *s = (const char *)r->p;
    if (t == 't') { while (r->p < r->e && *r->p) r->p++; if (r->p < r->e) { r->p++; return s; } }
    r->bad = true; return 0;
}
static void copy(char *to, u32 cap, const u8 *s, u32 n) { u32 i = 0; for (; i < n && i + 1 < cap && s[i]; i++) to[i] = (char)s[i]; to[i] = 0; }
/* A list of properties; the one called want goes to out. */
static void r_props(rd_t *r, const char *want, char *out, u32 cap) {
    if (!tag(r, 'P')) return;
    for (;;) {
        const char *k = r_str(r); if (r->bad || !k) return;
        u32 n = r_u32(r); if (!tag(r, 'x') || g4(r) != n || (u64)(r->e - r->p) < n) { r->bad = true; return; }
        if (want && !kstrncmp(k, want, kstrlen(want) + 1)) copy(out, cap, r->p, n);
        r->p += n;
    }
}
static u32 r_vol(rd_t *r, u32 v[CHANS]) {
    if (!tag(r, 'v')) return 0;
    u32 n = g1(r); if (!n || n > 32) { r->bad = true; return 0; }
    for (u32 i = 0; i < n; i++) { u32 x = g4(r); if (i < CHANS) v[i] = x; }
    return n;
}
static stream_t *r_stream(pl_client_t *c, rd_t *r) { u32 i = r_u32(r); return !r->bad && i < STREAMS && c->st[i].used ? &c->st[i] : 0; }
static u32 input_id(const pl_client_t *c, const stream_t *s) { return c->id * STREAMS + (u32)(s - c->st); }
/* Programs ask about a stream over a second connection, too. */
static stream_t *by_input(u32 id, pl_client_t **of) {
    for (pl_client_t *c = s_all; c; c = c->next) { u32 i = id - c->id * STREAMS; if (i < STREAMS && c->st[i].used) { if (of) *of = c; return &c->st[i]; } }
    return 0;
}

/* ── streams ──────────────────────────────────────────────────────────────── */
static void s_end(stream_t *s) {
    if (s->voice >= 0) ops->close(s->voice);
    if (s->buf) kfree(s->buf);
    kmemset(s, 0, sizeof *s); s->voice = -1;
}
/* The lengths a program may ask for; -1 is "you choose". */
static void lengths(stream_t *s, u32 maxl, u32 tl, u32 pre, u32 mr) {
    if (maxl > s->cap || !maxl) maxl = s->cap;
    /* Two seconds, as PulseAudio: Spotify counts on it. But a short sound is heard, too: it starts after half of one. */
    if (tl == NONE) { tl = bytes(s, 2000); if (pre == NONE) pre = bytes(s, 480); }
    if (tl > maxl) tl = maxl;
    tl -= tl % s->fs; if (tl < bytes(s, 10)) tl = bytes(s, 10) + s->fs;
    if (mr == NONE) mr = bytes(s, 20);
    if (mr > tl / 2) mr = tl / 2;
    mr -= mr % s->fs; if (!mr) mr = s->fs;
    if (pre == NONE || pre > tl - mr + s->fs) pre = tl - mr + s->fs;      /* who writes in pieces may never fill the last one */
    pre -= pre % s->fs;
    s->tlength = tl; s->prebuf = pre; s->minreq = mr;
}
static u32 missing(const stream_t *s) { i64 h = (i64)s->n + s->asked; return h < (i64)s->tlength ? (u32)((i64)s->tlength - h) : 0; }
static void w_lengths(pl_client_t *c, const stream_t *s) { w_u32(c, s->cap); w_u32(c, s->tlength); w_u32(c, s->prebuf); w_u32(c, s->minreq); }

static void play_new(pl_client_t *c, u32 tg, rd_t *r) {
    u32 i = 0; while (i < STREAMS && c->st[i].used) i++;
    if (i == STREAMS) { fail(c, tg, E_TOOLARGE); return; }
    stream_t *s = &c->st[i], t; kmemset(&t, 0, sizeof t); t.voice = -1;
    if (tag(r, 'a')) { t.fmt = g1(r); t.ch = g1(r); t.rate = g4(r); }
    if (tag(r, 'm')) { u32 n = g1(r); for (u32 k = 0; k < n; k++) { u32 m = g1(r); if (k < CHANS) t.map[k] = (u8)m; } }
    r_u32(r); r_str(r);                                     /* the sink: there is one */
    u32 maxl = r_u32(r); t.corked = r_bool(r); u32 tl = r_u32(r), pre = r_u32(r), mr = r_u32(r); r_u32(r);
    for (u32 k = 0; k < CHANS; k++) t.vol[k] = NORM;
    r_vol(r, t.vol);
    for (u32 k = 0; k < 7; k++) r_bool(r);
    t.muted = r_bool(r); r_bool(r);
    r_props(r, "media.name", t.name, sizeof t.name);
    if (!r_bool(r)) for (u32 k = 0; k < CHANS; k++) t.vol[k] = NORM;      /* no volume set */
    r_bool(r); if (!r_bool(r)) t.muted = false;
    if (r->bad) { c->dead = true; return; }
    u32 w = width(t.fmt);
    if (!w || !t.ch || t.ch > CHANS || t.rate < 4000 || t.rate > 192000) { fail(c, tg, E_NOTSUPPORTED); return; }
    t.fs = w * t.ch; t.cap = BUF_MAX - BUF_MAX % t.fs; if (maxl < t.cap && maxl >= bytes(&t, 20)) t.cap = maxl - maxl % t.fs;
    lengths(&t, t.cap, tl, pre, mr);
    if (t.tlength > t.cap) t.cap = t.tlength;
    if (!(t.buf = (u8 *)kmalloc(t.cap))) { fail(c, tg, E_TOOLARGE); return; }
    t.used = true; t.asked = t.tlength; *s = t;
    u32 at = open_pkt(c, C_REPLY, tg);
    w_u32(c, i); w_u32(c, input_id(c, s)); w_u32(c, s->tlength); w_lengths(c, s);
    w_spec(c, s->fmt, s->ch, s->rate); w_map(c, s->map, s->ch); w_u32(c, 0); w_str(c, "careos"); w_bool(c, false);
    w_big(c, 'U', LEAD_MS * 1000); w_format(c);
    close_pkt(c, at);
}
static void take(pl_client_t *c, stream_t *s, const u8 *b, u32 n) {
    s->last = ops->now(); s->blocks++; s->asked -= n;                                          /* the program counts what it sent too much, so this does */
    while (n) {
        u32 k;
        if (s->npart || n < s->fs) {                        /* only whole frames go into the ring */
            k = s->fs - s->npart; if (k > n) k = n;
            kmemcpy(s->part + s->npart, b, k); s->npart += k; b += k; n -= k;
            if (s->npart < s->fs) return;
            s->npart = 0;
            if (s->cap - s->n < s->fs) { c->late = true; return; }
            kmemcpy(s->buf + (s->rd + s->n) % s->cap, s->part, s->fs); s->n += s->fs; s->wrote += s->fs;
            continue;
        }
        u32 wr = (s->rd + s->n) % s->cap; k = n - n % s->fs;
        if (k > s->cap - s->n) k = s->cap - s->n;
        if (k > s->cap - wr) k = s->cap - wr;
        if (!k) { c->late = true; return; }                 /* more than it was asked for: lost */
        kmemcpy(s->buf + wr, b, k); s->n += k; s->wrote += k; b += k; n -= k;
    }
}
/* Said now and then only: the line itself takes time, and who is late must not be made later by it. */
static void ran_dry(const pl_client_t *c, stream_t *s) {
    u64 now = ops->now(); s->dry++;
    if (s->told && now - s->told < 3000000) return;
    u32 ms = s->told ? (u32)((now - s->told) / 1000) : 0, k = s->blocks ? s->blocks : 1;
    char m[256];
    ksprintf(m, "[linux] sound: a program was late: %s, buffer %u ms, wrote last %u ms ago; in %u ms it ran dry %u times, wrote %u ms of sound in %u pieces of %u bytes\n", c->name[0] ? c->name : "?",
             (u32)(us(s, s->tlength) / 1000), (u32)((now - s->last) / 1000), ms, s->dry, (u32)(us(s, s->wrote - s->told_wrote) / 1000), s->blocks, (u32)((s->wrote - s->told_wrote) / k));
    serial_write(m);
    s->told = now; s->told_wrote = s->wrote; s->blocks = s->dry = 0;
}
static void run(pl_client_t *c, stream_t *s) {
    u32 ch = (u32)(s - c->st);
    if (!s->corked && !s->playing && (s->n || !s->prebuf) && (s->n >= s->prebuf || s->trig || s->draining)) {
        if (s->n) { s->playing = true; event(c, C_STARTED, ch); }
        s->trig = false;
    }
    if (!s->corked && s->playing) {
        if (s->n && s->voice < 0) { s->voice = ops->open(c->name[0] ? c->name : "Linux program", s->rate, s->ch > 1 ? 2 : 1); loud(s); }
        while (s->n && s->voice >= 0 && ops->queued(s->voice) < LEAD_MS) {
            i16 pcm[512]; u32 st = s->ch > 1 ? 2 : 1, k = 0, want = s->n / s->fs; if (want > 512 / st) want = 512 / st;
            for (; k < want; k++) { i16 lr[2]; mix(s, s->buf + (s->rd + k * s->fs) % s->cap, lr); pcm[k * st] = lr[0]; if (st == 2) pcm[k * 2 + 1] = lr[1]; }
            u32 done = ops->write(s->voice, pcm, want);
            s->rd = (s->rd + done * s->fs) % s->cap; s->n -= done * s->fs; s->played += done * s->fs;
            if (done < want) break;
        }
        /* Empty is not silent yet: a program that is told so may stop (Spotify does), so only who stays empty is late. */
        bool none = !s->n && (s->voice < 0 || !ops->queued(s->voice));
        if (!none) s->empty = 0; else if (!s->empty) s->empty = ops->now();
        if (none && (s->draining || ops->now() - s->empty >= LATE_US)) {
            s->empty = 0;
            s->playing = false;
            if (!s->draining) { event(c, C_UNDERFLOW, ch); ran_dry(c, s); }
        }
    }
    if (s->draining && !s->n && !s->playing && !s->corked) { s->draining = false; ok(c, s->drain_tag); }
    /* What was played is asked for again, in pieces worth a packet. */
    u32 m = missing(s);
    if (m >= s->minreq) { s->asked += m; u32 at = open_pkt(c, C_REQUEST, NONE); w_u32(c, ch); w_u32(c, m); close_pkt(c, at); }
}

/* ── questions ────────────────────────────────────────────────────────────── */
static const u8 STEREO[2] = { 1, 2 };
static void sink(pl_client_t *c) {
    bool mute; u32 pct = ops->master(&mute), v = 0;
    while (v < NORM && pl_volume_pct(v) < pct) v += 256;
    w_u32(c, 0); w_str(c, "careos"); w_str(c, "CareOS"); w_spec(c, F_S16LE, 2, 48000); w_map(c, STEREO, 2); w_u32(c, NONE);
    w_vol(c, (const u32[2]){ v, v }, 2); w_bool(c, mute); w_u32(c, 0); w_str(c, "careos.monitor"); w_big(c, 'U', LEAD_MS * 1000); w_str(c, "careos"); w_u32(c, 0x0002 | 0x0004 | 0x0020);  /* latency, hardware, decibels */
    b1(c, 'P'); w_prop(c, "device.description", "CareOS"); w_prop(c, "device.class", "sound"); b1(c, 'N');
    w_big(c, 'U', LEAD_MS * 1000);
    b1(c, 'V'); b4(c, NORM); w_u32(c, 0); w_u32(c, 65537); w_u32(c, NONE);
    w_u32(c, 0); w_str(c, 0); w_u8(c, 1); w_format(c);
}
/* What the sink plays, as PulseAudio has it: with no microphone it is the default
 * source. There always is one, and programs (Discord) use its name unchecked. */
static void source(pl_client_t *c) {
    w_u32(c, 0); w_str(c, "careos.monitor"); w_str(c, "Monitor of CareOS"); w_spec(c, F_S16LE, 2, 48000); w_map(c, STEREO, 2); w_u32(c, NONE);
    w_vol(c, (const u32[2]){ NORM, NORM }, 2); w_bool(c, false); w_u32(c, 0); w_str(c, "careos"); w_big(c, 'U', 0); w_str(c, "careos"); w_u32(c, 0x0002 | 0x0020);   /* latency, decibels */
    b1(c, 'P'); w_prop(c, "device.description", "Monitor of CareOS"); w_prop(c, "device.class", "monitor"); b1(c, 'N');
    w_big(c, 'U', 0);
    b1(c, 'V'); b4(c, NORM); w_u32(c, 2); w_u32(c, 65537); w_u32(c, NONE);
    w_u32(c, 0); w_str(c, 0); w_u8(c, 1); w_format(c);
}
static void input(pl_client_t *c, const pl_client_t *of, const stream_t *s) {
    w_u32(c, input_id(of, s)); w_str(c, s->name[0] ? s->name : "sound"); w_u32(c, NONE); w_u32(c, of->id); w_u32(c, 0);
    w_spec(c, s->fmt, s->ch, s->rate); w_map(c, s->map, s->ch); w_vol(c, s->vol, s->ch);
    w_big(c, 'U', us(s, s->n)); w_big(c, 'U', s->voice >= 0 ? (u64)ops->behind(s->voice) * 1000 : 0); w_str(c, "linear"); w_str(c, "careos");
    w_bool(c, s->muted); b1(c, 'P'); w_prop(c, "application.name", of->name); w_prop(c, "media.name", s->name); b1(c, 'N');
    w_bool(c, s->corked); w_bool(c, true); w_bool(c, true); w_format(c);
}
static void client(pl_client_t *c, const pl_client_t *of) { w_u32(c, of->id); w_str(c, of->name); w_u32(c, NONE); w_str(c, "careos"); b1(c, 'P'); w_prop(c, "application.name", of->name); b1(c, 'N'); }

static void command(pl_client_t *c) {
    rd_t rr = { c->pkt, c->pkt + c->npkt, false }, *r = &rr;
    u32 cmd = r_u32(r), tg = r_u32(r), at; stream_t *s;
    if (r->bad || (!c->authed && cmd != C_AUTH)) { c->dead = true; return; }
    switch (cmd) {
    case C_AUTH: {
        u32 v = r_u32(r) & 0xFFFF;                          /* the high bits offer shared memory: no */
        if (r->bad || v < VERSION) { fail(c, tg, E_PROTOCOL); return; }
        c->authed = true; at = open_pkt(c, C_REPLY, tg); w_u32(c, VERSION); close_pkt(c, at); return; }
    case C_NAME: case C_CLIENT_PROPS:
        if (cmd == C_CLIENT_PROPS) r_u32(r);
        r_props(r, "application.name", c->name, sizeof c->name);
        if (r->bad) break;
        at = open_pkt(c, C_REPLY, tg); if (cmd == C_NAME) w_u32(c, c->id); close_pkt(c, at); return;
    case C_PLAY: play_new(c, tg, r); return;
    case C_REC: fail(c, tg, E_NOENTITY); return;      /* no microphone yet */
    case C_PLAY_END: if (!(s = r_stream(c, r))) break; s_end(s); ok(c, tg); return;
    case C_DRAIN: if (!(s = r_stream(c, r))) break; if (s->draining) ok(c, s->drain_tag); s->draining = true; s->drain_tag = tg; return;
    case C_CORK: {
        if (!(s = r_stream(c, r))) break;
        s->corked = r_bool(r); if (r->bad) break;
        if (s->corked) { s->playing = false; if (s->voice >= 0) { ops->close(s->voice); s->voice = -1; } }
        else if (s->n) s->trig = s->trig || s->played > 0;  /* it goes on where it was */
        ok(c, tg); return; }
    case C_FLUSH:
        if (!(s = r_stream(c, r))) break;
        s->rd = s->n = s->npart = 0; s->played = s->wrote; s->playing = false; if (s->voice >= 0) ops->stop(s->voice);
        ok(c, tg); return;
    case C_TRIGGER: case C_PREBUF:
        if (!(s = r_stream(c, r))) break;
        s->trig = cmd == C_TRIGGER; if (cmd == C_PREBUF) s->playing = false;
        ok(c, tg); return;
    case C_LATENCY: {
        if (!(s = r_stream(c, r)) || !tag(r, 'T')) break;
        u64 t = (u64)g4(r) * 1000000; t += g4(r); if (r->bad) break;
        at = open_pkt(c, C_REPLY, tg);
        w_big(c, 'U', s->voice >= 0 ? (u64)ops->behind(s->voice) * 1000 : 0); w_big(c, 'U', 0); w_bool(c, s->playing);
        w_time(c, t); w_time(c, ops->now()); w_big(c, 'r', s->wrote); w_big(c, 'r', s->played); w_big(c, 'R', s->playing ? 0 : 1); w_big(c, 'R', s->playing ? s->played : 0);
        close_pkt(c, at); return; }
    case C_BUFFER: {
        if (!(s = r_stream(c, r))) break;
        u32 m = r_u32(r), tl = r_u32(r), pre = r_u32(r), mr = r_u32(r); if (r->bad) break;
        lengths(s, m, tl, pre, mr);
        at = open_pkt(c, C_REPLY, tg); w_lengths(c, s); w_big(c, 'U', LEAD_MS * 1000); close_pkt(c, at); return; }
    case C_RATE: {
        if (!(s = r_stream(c, r))) break;
        u32 v = r_u32(r); if (r->bad) break;
        if (v < 4000 || v > 192000) { fail(c, tg, E_INVALID); return; }
        if (s->voice >= 0) { ops->close(s->voice); s->voice = -1; }
        s->rate = v; ok(c, tg); return; }
    case C_INPUT_VOLUME: {
        s = by_input(r_u32(r), 0); u32 v[CHANS], n = r_vol(r, v); if (r->bad) break;
        if (!s) { fail(c, tg, E_NOENTITY); return; }
        for (u32 i = 0; i < CHANS; i++) s->vol[i] = v[i < n ? i : 0];
        loud(s); ok(c, tg); return; }
    case C_INPUT_MUTE: { s = by_input(r_u32(r), 0); bool m = r_bool(r); if (r->bad) break; if (!s) { fail(c, tg, E_NOENTITY); return; } s->muted = m; loud(s); ok(c, tg); return; }
    case C_FIND_SINK: case C_FIND_SOURCE: at = open_pkt(c, C_REPLY, tg); w_u32(c, 0); close_pkt(c, at); return;
    case C_STAT: at = open_pkt(c, C_REPLY, tg); for (u32 i = 0; i < 5; i++) w_u32(c, 0); close_pkt(c, at); return;
    case C_SERVER:
        at = open_pkt(c, C_REPLY, tg); w_str(c, "pulseaudio"); w_str(c, "17.0"); w_str(c, "careos"); w_str(c, "careos"); w_spec(c, F_S16LE, 2, 48000);
        w_str(c, "careos"); w_str(c, "careos.monitor"); w_u32(c, 0xCA4E05); w_map(c, STEREO, 2); close_pkt(c, at); return;
    case C_SINK: { u32 i = r_u32(r); r_str(r); if (r->bad) break; if (i && i != NONE) { fail(c, tg, E_NOENTITY); return; } }
    /* fall through */
    case C_SINKS: at = open_pkt(c, C_REPLY, tg); sink(c); close_pkt(c, at); return;
    case C_SOURCE: { u32 i = r_u32(r); r_str(r); if (r->bad) break; if (i && i != NONE) { fail(c, tg, E_NOENTITY); return; } }
    /* fallthrough */
    case C_SOURCES: at = open_pkt(c, C_REPLY, tg); source(c); close_pkt(c, at); return;
    case C_CLIENT: case C_CLIENTS: {
        u32 id = cmd == C_CLIENT ? r_u32(r) : NONE; bool any = cmd == C_CLIENTS;
        at = open_pkt(c, C_REPLY, tg);
        for (pl_client_t *k = s_all; k; k = k->next) if (id == NONE || k->id == id) { client(c, k); any = true; }
        if (!any) { c->outlen = at; fail(c, tg, E_NOENTITY); } else close_pkt(c, at);
        return; }
    case C_INPUT: { pl_client_t *of; s = by_input(r_u32(r), &of); if (!s) { fail(c, tg, E_NOENTITY); return; } at = open_pkt(c, C_REPLY, tg); input(c, of, s); close_pkt(c, at); return; }
    case C_INPUTS: at = open_pkt(c, C_REPLY, tg); for (pl_client_t *k = s_all; k; k = k->next) for (u32 i = 0; i < STREAMS; i++) if (k->st[i].used) input(c, k, &k->st[i]); close_pkt(c, at); return;
    case C_MODULES: case C_OUTPUTS: case C_SAMPLES: case C_CARDS:       /* lists: empty */
    case C_SUBSCRIBE: case C_STREAM_NAME: case C_STREAM_PROPS: case C_STREAM_UNPROP: case C_CLIENT_UNPROP: case C_MOVE: ok(c, tg); return;
    default: fail(c, tg, cmd >= 36 && cmd <= 52 ? E_ACCESS : E_NOTSUPPORTED); return;    /* CareOS's own volume, other programs, modules: not theirs */
    }
    if (r->bad) c->dead = true; else fail(c, tg, E_NOENTITY);
}

void pl_client_input(pl_client_t *c, const u8 *b, u32 n) {
    while (n && !c->dead) {
        if (c->nhdr < 20) {
            c->hdr[c->nhdr++] = *b++; n--;
            if (c->nhdr < 20) continue;
            c->left = (u32)c->hdr[0] << 24 | (u32)c->hdr[1] << 16 | (u32)c->hdr[2] << 8 | c->hdr[3];
            c->chan = (u32)c->hdr[4] << 24 | (u32)c->hdr[5] << 16 | (u32)c->hdr[6] << 8 | c->hdr[7];
            c->npkt = 0; c->late = false;
            if (c->left > (c->chan == NONE ? PKT_MAX : 16u << 20)) c->dead = true;
            if (!c->left) c->nhdr = 0;
            continue;
        }
        u32 k = n < c->left ? n : c->left;
        if (c->chan == NONE) { kmemcpy(c->pkt + c->npkt, b, k); c->npkt += k; }
        else if (c->authed && c->chan < STREAMS && c->st[c->chan].used) take(c, &c->st[c->chan], b, k);
        b += k; n -= k; c->left -= k;
        if (c->left) continue;
        c->nhdr = 0;
        if (c->chan == NONE) command(c); else if (c->late) event(c, C_OVERFLOW, c->chan);
    }
}
static void push(pl_client_t *c) {
    u32 at = 0;
    while (at < c->outlen) { i64 k = ops->send(c->io, c->out + at, c->outlen - at); if (k < 0) c->dead = true; if (k <= 0) break; at += (u32)k; }
    if (at) { c->outlen -= at; for (u32 i = 0; i < c->outlen; i++) c->out[i] = c->out[at + i]; }
}
void pl_client_run(pl_client_t *c) {
    for (u32 i = 0; i < STREAMS && !c->dead; i++) if (c->st[i].used) run(c, &c->st[i]);
    if (!c->dead) push(c);
}
bool pl_client_dead(const pl_client_t *c) { return c->dead; }
bool pl_client_playing(const pl_client_t *c) { for (u32 i = 0; i < STREAMS; i++) if (c->st[i].playing) return true; return false; }
pl_client_t *pl_client_new(void *io) {
    pl_client_t *c = (pl_client_t *)kmalloc(sizeof *c); if (!c) return 0;
    kmemset(c, 0, sizeof *c); c->io = io; c->id = ++s_ids & 0xFFFFFF;
    for (u32 i = 0; i < STREAMS; i++) c->st[i].voice = -1;
    if (!(c->pkt = (u8 *)kmalloc(PKT_MAX))) { kfree(c); return 0; }
    c->next = s_all; s_all = c;
    return c;
}
void pl_client_free(pl_client_t *c) {
    for (pl_client_t **p = &s_all; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    for (u32 i = 0; i < STREAMS; i++) if (c->st[i].used) s_end(&c->st[i]);
    if (c->out) kfree(c->out);
    kfree(c->pkt); kfree(c);
}
