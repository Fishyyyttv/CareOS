/* apps/audio_dec.c -- audio files in memory to 16-bit PCM.
 *
 * WAV (PCM of 8 to 32 bits, and 32-bit float) and FLAC (all of the subset:
 * constant, verbatim, fixed and LPC subframes, the three stereo
 * decorrelations, 4- and 5-bit Rice partitions) are written here; MP3 comes
 * from minimp3 (public domain, web/third_party/minimp3). AAC, Vorbis and Opus
 * are recognised and refused by name: they need decoders CareOS does not have.
 *
 * WAV and FLAC are integer only; MP3 uses floating point (apps/ build with SSE). Builds on the host with -DADEC_HOST for
 * tests/host/test_audio_dec.c. */
#ifdef ADEC_HOST
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;
#define kmalloc malloc
#define kfree free
#else
#include "apps_common.h"
#endif
#include "audio_dec.h"
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "../web/third_party/minimp3/minimp3.h"

static u32 le16(const u8 *p) { return p[0] | ((u32)p[1] << 8); }
static u32 le32(const u8 *p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static bool tag4(const u8 *p, const char *t) { return p[0] == (u8)t[0] && p[1] == (u8)t[1] && p[2] == (u8)t[2] && p[3] == (u8)t[3]; }
static i16 clip16(i32 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

/* An ID3v2 tag in front of the audio: its length, or 0. */
static u32 id3_skip(const u8 *d, u32 n) {
    if (n < 10 || d[0] != 'I' || d[1] != 'D' || d[2] != '3') return 0;
    u32 sz = ((u32)(d[6] & 0x7f) << 21) | ((u32)(d[7] & 0x7f) << 14) | ((u32)(d[8] & 0x7f) << 7) | (d[9] & 0x7f);
    sz += 10 + ((d[5] & 0x10) ? 10 : 0);
    return sz < n ? sz : 0;
}

const char *adec_sniff(const u8 *d, u32 n) {
    u32 s = id3_skip(d, n);
    d += s; n -= s;
    if (n < 12) return NULL;
    if (tag4(d, "RIFF") && tag4(d + 8, "WAVE")) return "WAV";
    if (tag4(d, "fLaC")) return "FLAC";
    if (tag4(d, "OggS")) {
        for (u32 i = 0; i + 8 < n && i < 200; i++) {
            if (tag4(d + i, "Opus")) return "Opus";
            if (d[i] == 'v' && tag4(d + i + 1, "orbi")) return "Ogg Vorbis";
        }
        return "Ogg";
    }
    if (tag4(d + 4, "ftyp")) return "MP4 / AAC";
    if (d[0] == 0x1A && d[1] == 0x45 && d[2] == 0xDF && d[3] == 0xA3) return "WebM";
    if (tag4(d, "FORM")) return "AIFF";
    if (d[0] == 0xFF && (d[1] & 0xF6) == 0xF0) return "AAC";
    if (s || (d[0] == 0xFF && (d[1] & 0xE0) == 0xE0)) return "MP3";
    return NULL;
}

/* ── WAV ─────────────────────────────────────────────────────────── */

static bool wav_open(adec_t *a, const char **why) {
    const u8 *d = a->d; u32 n = a->n;
    u32 p = 12;
    bool fmt = false;
    while (p + 8 <= n) {
        u32 sz = le32(d + p + 4);
        const u8 *c = d + p + 8;
        if (tag4(d + p, "fmt ") && sz >= 16 && p + 8 + 16 <= n) {
            u32 f = le16(c);
            a->ch = le16(c + 2); a->rate = le32(c + 4); a->bits = le16(c + 14);
            if (f == 0xFFFE && sz >= 26 && p + 8 + 26 <= n) f = le16(c + 24);      /* extensible: the real format is in the GUID */
            a->wav_fmt = f;
            fmt = true;
        } else if (tag4(d + p, "data")) {
            if (!fmt) break;
            a->pos = p + 8;
            if (sz > n - a->pos) sz = n - a->pos;            /* a streamed file may claim more than arrived */
            a->wav_end = a->pos + sz;
            a->wav_bytes = a->bits / 8;
            if ((a->wav_fmt != 1 && a->wav_fmt != 3) || !a->ch || a->ch > ADEC_MAX_CH || !a->rate ||
                (a->wav_fmt == 1 && (a->wav_bytes < 1 || a->wav_bytes > 4 || a->bits % 8)) || (a->wav_fmt == 3 && a->bits != 32)) {
                *why = "this WAV file uses a compression CareOS cannot play";
                return false;
            }
            a->total = sz / (a->wav_bytes * a->ch);
            return true;
        }
        p += 8 + sz + (sz & 1);
    }
    *why = "the WAV file is damaged";
    return false;
}

/* float32 bits to a 16-bit sample, without floating point */
static i16 f32_to_s16(u32 v) {
    i32 exp = (i32)((v >> 23) & 0xff) - 127;
    u32 man = (v & 0x7fffff) | 0x800000;   /* not a colour: the hidden bit */
    i32 s;
    if (exp >= 0) s = 32767;                                 /* 1.0 and beyond: full scale */
    else { u32 sh = (u32)(8 - exp); s = sh < 32 ? (i32)(man >> sh) : 0; }   /* man is 1.23 fixed: to 1.15 */
    return (v >> 31) ? clip16(-s) : clip16(s);
}

static u32 wav_read(adec_t *a, i16 *out, u32 max) {
    u32 fb = a->wav_bytes * a->ch, got = 0;
    while (got < max && a->pos + fb <= a->wav_end) {
        for (u32 c = 0; c < a->out_ch; c++) {
            const u8 *s = a->d + a->pos + c * a->wav_bytes;
            i16 v;
            if (a->wav_fmt == 3) v = f32_to_s16(le32(s));
            else if (a->wav_bytes == 1) v = (i16)(((i32)s[0] - 128) * 256);
            else v = (i16)(s[a->wav_bytes - 2] | ((u32)s[a->wav_bytes - 1] << 8));   /* the top 16 bits */
            *out++ = v;
        }
        a->pos += fb;
        got++;
    }
    return got;
}

/* ── FLAC ────────────────────────────────────────────────────────── */

typedef struct { const u8 *d; u32 n; u64 bit; bool over; } bits_t;

static u32 br(bits_t *b, u32 count) {                        /* up to 32 bits, most significant first */
    u32 v = 0;
    while (count) {
        u32 byte = (u32)(b->bit >> 3);
        if (byte >= b->n) { b->over = true; return 0; }
        u32 avail = 8 - (u32)(b->bit & 7), take = count < avail ? count : avail;
        v = (take == 32 ? 0 : v << take) | ((b->d[byte] >> (avail - take)) & ((1u << take) - 1));
        b->bit += take; count -= take;
    }
    return v;
}
static i32 br_s(bits_t *b, u32 count) {
    if (!count) return 0;
    u32 v = br(b, count);
    return count < 32 ? (i32)(v << (32 - count)) >> (32 - count) : (i32)v;
}
static u32 br_unary(bits_t *b) {                             /* zeros before the next one bit */
    u32 q = 0;
    for (;;) {
        u32 byte = (u32)(b->bit >> 3);
        if (byte >= b->n) { b->over = true; return 0; }
        u32 off = (u32)(b->bit & 7);
        u8 cur = (u8)(b->d[byte] << off);
        if (cur) { u32 z = 0; while (!(cur & 0x80)) { cur <<= 1; z++; } b->bit += z + 1; return q + z; }
        q += 8 - off; b->bit += 8 - off;
        if (q > (1u << 24)) { b->over = true; return 0; }
    }
}

static bool flac_open(adec_t *a, const char **why) {
    const u8 *d = a->d; u32 n = a->n;
    u32 p = a->pos + 4;
    bool info = false;
    for (;;) {
        if (p + 4 > n) break;
        u32 type = d[p] & 0x7f, last = d[p] & 0x80, len = ((u32)d[p + 1] << 16) | ((u32)d[p + 2] << 8) | d[p + 3];
        p += 4;
        if (p + len > n) break;
        if (type == 0 && len >= 18) {
            const u8 *s = d + p;
            a->max_block = ((u32)s[2] << 8) | s[3];
            a->rate = ((u32)s[10] << 12) | ((u32)s[11] << 4) | (s[12] >> 4);
            a->ch = ((s[12] >> 1) & 7) + 1;
            a->bits = (((u32)(s[12] & 1) << 4) | (s[13] >> 4)) + 1;
            a->total = ((u64)(s[13] & 15) << 32) | ((u64)s[14] << 24) | ((u32)s[15] << 16) | ((u32)s[16] << 8) | s[17];
            info = true;
        }
        p += len;
        if (last) { a->pos = p; break; }
    }
    if (!info || !a->rate || a->max_block < 16 || a->bits < 4 || a->bits > 32) { *why = "the FLAC file is damaged"; return false; }
    a->buf[0] = (i32 *)kmalloc((a->max_block + 1) * sizeof(i32));
    a->buf[1] = (i32 *)kmalloc((a->max_block + 1) * sizeof(i32));
    a->scratch = a->ch > 2 ? (i32 *)kmalloc((a->max_block + 1) * sizeof(i32)) : NULL;
    if (!a->buf[0] || !a->buf[1] || (a->ch > 2 && !a->scratch)) { *why = "out of memory"; return false; }
    return true;
}

static bool flac_residual(bits_t *b, i32 *out, u32 block, u32 order) {
    u32 method = br(b, 2);
    if (method > 1) return false;
    u32 pbits = method ? 5 : 4, esc = method ? 31 : 15;
    u32 porder = br(b, 4), parts = 1u << porder;
    if ((block >> porder) << porder != block && porder) return false;
    u32 i = order;
    for (u32 part = 0; part < parts; part++) {
        u32 count = block >> porder;
        if (part == 0) { if (count < order) return false; count -= order; }
        u32 k = br(b, pbits);
        if (k == esc) {
            u32 raw = br(b, 5);
            for (u32 j = 0; j < count; j++) out[i++] = br_s(b, raw);
        } else {
            for (u32 j = 0; j < count; j++) {
                u32 q = br_unary(b);
                u32 v = k ? (q << k) | br(b, k) : q;
                out[i++] = (i32)(v >> 1) ^ -(i32)(v & 1);
            }
        }
        if (b->over) return false;
    }
    return i == block;
}

static bool flac_subframe(bits_t *b, i32 *out, u32 block, u32 bps) {
    if (br(b, 1)) return false;
    u32 type = br(b, 6), wasted = 0;
    if (br(b, 1)) { wasted = br_unary(b) + 1; if (wasted >= bps) return false; bps -= wasted; }
    if (type == 0) {
        i32 v = br_s(b, bps);
        for (u32 i = 0; i < block; i++) out[i] = v;
    } else if (type == 1) {
        for (u32 i = 0; i < block; i++) out[i] = br_s(b, bps);
    } else if (type >= 8 && type <= 12) {
        u32 order = type - 8;
        if (order > block) return false;
        for (u32 i = 0; i < order; i++) out[i] = br_s(b, bps);
        if (!flac_residual(b, out, block, order)) return false;
        for (u32 i = order; i < block; i++) {
            i64 p = 0;
            switch (order) {
            case 1: p = out[i - 1]; break;
            case 2: p = 2 * (i64)out[i - 1] - out[i - 2]; break;
            case 3: p = 3 * (i64)out[i - 1] - 3 * (i64)out[i - 2] + out[i - 3]; break;
            case 4: p = 4 * (i64)out[i - 1] - 6 * (i64)out[i - 2] + 4 * (i64)out[i - 3] - out[i - 4]; break;
            default: break;
            }
            out[i] = (i32)(out[i] + p);
        }
    } else if (type >= 32) {
        u32 order = type - 31;
        i32 coef[32];
        if (order > block) return false;
        for (u32 i = 0; i < order; i++) out[i] = br_s(b, bps);
        u32 prec = br(b, 4) + 1;
        if (prec == 16) return false;
        i32 shift = br_s(b, 5);
        if (shift < 0) return false;
        for (u32 i = 0; i < order; i++) coef[i] = br_s(b, prec);
        if (!flac_residual(b, out, block, order)) return false;
        for (u32 i = order; i < block; i++) {
            i64 p = 0;
            for (u32 j = 0; j < order; j++) p += (i64)coef[j] * out[i - 1 - j];
            out[i] = (i32)(out[i] + (p >> shift));
        }
    } else return false;
    if (wasted) for (u32 i = 0; i < block; i++) out[i] = (i32)((u32)out[i] << wasted);
    return !b->over;
}

/* Decode the frame at a->pos into a->buf. False at the end or on damage. */
static bool flac_frame(adec_t *a) {
    const u8 *d = a->d; u32 n = a->n;
    /* find the sync code (frames normally follow each other directly) */
    u32 p = a->pos;
again:
    for (;; p++) {
        if (p + 16 > n) return false;
        if (d[p] == 0xFF && (d[p + 1] & 0xFE) == 0xF8) break;
    }
    bits_t b = { d + p, n - p, 16, false };
    u32 bs_code = br(&b, 4), sr_code = br(&b, 4), ch_code = br(&b, 4), ss_code = br(&b, 3);
    if (br(&b, 1) || bs_code == 0 || sr_code == 15 || ch_code > 10 || ss_code == 3) { p++; goto again; }   /* not a frame header after all */
    u32 lead = br(&b, 8);                                    /* the frame or sample number, coded like UTF-8 */
    for (u32 m = 0x80; lead & m && m > 1; m >>= 1) if (m != 0x80) br(&b, 8);
    u32 block;
    if (bs_code == 1) block = 192;
    else if (bs_code <= 5) block = 576u << (bs_code - 2);
    else if (bs_code == 6) block = br(&b, 8) + 1;
    else if (bs_code == 7) block = br(&b, 16) + 1;
    else block = 256u << (bs_code - 8);
    if (sr_code == 12) br(&b, 8); else if (sr_code == 13 || sr_code == 14) br(&b, 16);
    br(&b, 8);                                               /* header CRC */
    static const u8 SS[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
    u32 bps = SS[ss_code] ? SS[ss_code] : a->bits;
    u32 chans = ch_code < 8 ? ch_code + 1 : 2;
    if (b.over || block > a->max_block || chans != a->ch) { p++; goto again; }
    for (u32 c = 0; c < chans; c++) {
        u32 extra = (ch_code == 8 && c == 1) || (ch_code == 9 && c == 0) || (ch_code == 10 && c == 1);   /* the side channel has one more bit */
        if (!flac_subframe(&b, c < 2 ? a->buf[c] : a->scratch, block, bps + extra)) return false;
    }
    i32 *l = a->buf[0], *r = a->buf[1];
    if (ch_code == 8) for (u32 i = 0; i < block; i++) r[i] = l[i] - r[i];
    else if (ch_code == 9) for (u32 i = 0; i < block; i++) l[i] = l[i] + r[i];
    else if (ch_code == 10) for (u32 i = 0; i < block; i++) {
        i32 side = r[i], mid = (i32)(((u32)l[i] << 1) | ((u32)side & 1));
        l[i] = (mid + side) >> 1; r[i] = (mid - side) >> 1;
    }
    b.bit = (b.bit + 7) & ~(u64)7;
    b.bit += 16;                                             /* frame CRC */
    a->pos = p + (u32)(b.bit >> 3);
    a->blk_len = block; a->blk_at = 0;
    /* to 16 bits */
    for (u32 c = 0; c < (chans < 2 ? chans : 2); c++) {
        i32 *s = a->buf[c];
        if (bps > 16) for (u32 i = 0; i < block; i++) s[i] >>= (bps - 16);
        else if (bps < 16) for (u32 i = 0; i < block; i++) s[i] = (i32)((u32)s[i] << (16 - bps));
    }
    return true;
}

static u32 flac_read(adec_t *a, i16 *out, u32 max) {
    u32 got = 0;
    while (got < max) {
        if (a->blk_at >= a->blk_len) { if (!flac_frame(a)) break; }
        u32 take = a->blk_len - a->blk_at;
        if (take > max - got) take = max - got;
        for (u32 i = 0; i < take; i++)
            for (u32 c = 0; c < a->out_ch; c++) *out++ = clip16(a->buf[c][a->blk_at + i]);
        a->blk_at += take; got += take;
    }
    return got;
}

/* ── MP3 ─────────────────────────────────────────────────────────── */

/* Decode the next frame that has samples into a->mp3_pcm. */
static bool mp3_frame(adec_t *a) {
    for (int guard = 0; guard < 64; guard++) {
        if (a->pos >= a->n) return false;
        mp3dec_frame_info_t info;
        int got = mp3dec_decode_frame((mp3dec_t *)a->mp3, a->d + a->pos, (int)(a->n - a->pos), a->mp3_pcm, &info);
        if (!info.frame_bytes) return false;                  /* nothing more that looks like MP3 */
        a->pos += (u32)info.frame_bytes;
        if (got > 0) { a->blk_len = (u32)got; a->blk_at = 0; a->mp3_ch = (u32)info.channels; return true; }
    }
    return false;
}

static bool mp3_open(adec_t *a, const char **why) {
    a->mp3 = kmalloc(sizeof(mp3dec_t));
    a->mp3_pcm = (i16 *)kmalloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(i16));
    if (!a->mp3 || !a->mp3_pcm) { *why = "out of memory"; return false; }
    mp3dec_init((mp3dec_t *)a->mp3);
    a->pos = id3_skip(a->d, a->n);
    u32 start = a->pos;
    mp3dec_frame_info_t info;
    info.hz = 0; info.bitrate_kbps = 0;
    for (int guard = 0; guard < 64; guard++) {               /* the first frame with sound says the rate */
        if (a->pos >= a->n) break;
        int got = mp3dec_decode_frame((mp3dec_t *)a->mp3, a->d + a->pos, (int)(a->n - a->pos), a->mp3_pcm, &info);
        if (!info.frame_bytes) break;
        a->pos += (u32)info.frame_bytes;
        if (got > 0) { a->blk_len = (u32)got; a->blk_at = 0; a->mp3_ch = (u32)info.channels; break; }
    }
    if (!a->blk_len || info.hz <= 0) { *why = "the MP3 file is damaged"; return false; }
    a->rate = (u32)info.hz; a->ch = (u32)info.channels; a->bits = 16;
    /* the length: count the frames (headers only, with a scratch decoder; the
     * first frame's bitrate says little in a VBR file) */
    mp3dec_t *scan = (mp3dec_t *)kmalloc(sizeof(mp3dec_t));
    if (scan) {
        mp3dec_init(scan);
        u64 total = 0;
        for (u32 p = start; p < a->n; ) {
            mp3dec_frame_info_t fi;
            int s = mp3dec_decode_frame(scan, a->d + p, (int)(a->n - p), NULL, &fi);
            if (!fi.frame_bytes) break;
            p += (u32)fi.frame_bytes;
            if (s > 0) total += (u64)s;
        }
        a->total = total;
        kfree(scan);
    }
    return true;
}

static u32 mp3_read(adec_t *a, i16 *out, u32 max) {
    u32 got = 0;
    while (got < max) {
        if (a->blk_at >= a->blk_len && !mp3_frame(a)) break;
        u32 take = a->blk_len - a->blk_at;
        if (take > max - got) take = max - got;
        for (u32 i = 0; i < take; i++) {
            const i16 *f = a->mp3_pcm + (a->blk_at + i) * a->mp3_ch;
            out[0] = f[0];
            if (a->out_ch == 2) out[1] = a->mp3_ch > 1 ? f[1] : f[0];
            out += a->out_ch;
        }
        a->blk_at += take; got += take;
    }
    return got;
}

/* ── Front ───────────────────────────────────────────────────────── */

bool adec_open(adec_t *a, const u8 *d, u32 n, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    u8 *z = (u8 *)a;
    for (u32 i = 0; i < sizeof *a; i++) z[i] = 0;
    a->d = d; a->n = n;
    const char *what = adec_sniff(d, n);
    bool ok = false;
    if (!what) *why = "this is not an audio file CareOS knows";
    else if (what[0] == 'W' && what[1] == 'A') { a->kind = ADEC_WAV; ok = wav_open(a, why); }
    else if (what[0] == 'F') { a->kind = ADEC_FLAC; a->pos = id3_skip(d, n); ok = flac_open(a, why); }
    else if (what[0] == 'M' && what[2] == '3') { a->kind = ADEC_MP3; ok = mp3_open(a, why); }
    else if (what[0] == 'O') *why = "CareOS cannot play Ogg audio (Vorbis, Opus) yet";
    else if (what[0] == 'A' && what[1] == 'I') *why = "CareOS cannot play AIFF audio yet";
    else *why = "CareOS cannot play AAC / MP4 / WebM audio yet";
    if (ok) a->out_ch = a->ch >= 2 ? 2 : 1;
    else adec_close(a);
    return ok;
}

u32 adec_read(adec_t *a, i16 *out, u32 max_frames) {
    u32 got = a->kind == ADEC_WAV ? wav_read(a, out, max_frames) : a->kind == ADEC_FLAC ? flac_read(a, out, max_frames) :
              a->kind == ADEC_MP3 ? mp3_read(a, out, max_frames) : 0;
    a->done += got;
    return got;
}

void adec_close(adec_t *a) {
    if (a->buf[0]) kfree(a->buf[0]);
    if (a->buf[1]) kfree(a->buf[1]);
    if (a->scratch) kfree(a->scratch);
    if (a->mp3) kfree(a->mp3);
    if (a->mp3_pcm) kfree(a->mp3_pcm);
    a->buf[0] = a->buf[1] = a->scratch = NULL;
    a->mp3 = NULL; a->mp3_pcm = NULL;
    a->kind = 0;
}
