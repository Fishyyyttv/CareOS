/* apps/av_play.c -- video, and the audio formats apps/audio_dec.c cannot read
 * (AAC, Opus, Vorbis), through FFmpeg (web/third_party/ffmpeg, decoders only).
 *
 * A file is streamed: a second task ("media-fetch") keeps the next few 512 KB
 * pieces of it in memory ahead of the decoder, fetched with HTTP Range
 * requests, so playback starts after the first piece and seeking just asks for
 * a different piece. The player task (apps/media_play.c's) demuxes, decodes,
 * sends sound to the mixer and turns pictures into ARGB at the size the GUI
 * draws them, into a small queue the GUI takes from by the clock.
 *
 * The clock is the sound actually played when there is sound, the timer when
 * there is not. Pictures that are late are dropped; when many are, the H.264
 * loop filter and then non-reference frames are skipped until it catches up. */
#ifdef HOST_TEST
#include "../tests/host/av_host.h"                /* tests/host/test_av.c */
#include "media_int.h"
#else
#include "kernel.h"
#include "media_int.h"
#include "browser_fetch.h"
#include "../include/audio_mixer.h"
#endif
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
#include "libswresample/swresample.h"
#include "libavutil/pixdesc.h"
#include "libavutil/channel_layout.h"
#include "libavutil/opt.h"
#include "libavutil/mem.h"
#include "libavutil/error.h"

#ifndef EAGAIN
#define EAGAIN 11                      /* as web/third_party/ffmpeg_careos.h, which FFmpeg was built with */
#endif

#define CH_SZ      (512u << 10)        /* one fetched piece */
#define CH_N       12                  /* pieces kept: 6 MB */
#define CH_AHEAD   6                   /* fetched ahead of the reader */
#define RING_N     6                   /* pictures decoded ahead */
#define AUDIO_AHEAD_MS 400
#define URL_MAX    1024

/* ── the streamed file ────────────────────────────────────────────── */

typedef struct { i32 idx; u8 *data; u32 len; u32 used; } piece_t;

typedef struct {
    const u8 *mem; u32 mem_len;         /* the whole file in memory, or */
    u8 *mem_owned;                      /* (freed with the source) */
    char url[URL_MAX];                  /* streamed from here */
    u32 total;                          /* size, 0 unknown */
    u64 pos;
    piece_t pc[CH_N];
    u32 tick;
} src_t;

/* The fetch task works on whatever source is current; gen says which. */
static src_t *volatile s_src;
static volatile u32 s_src_gen;
static volatile i32 s_want = -1;        /* a piece the reader waits for */
static volatile i32 s_read_piece;       /* where the reader is */
static volatile bool s_fetch_fail, s_fetch_wake;
static int s_fetch_task = -1;

static piece_t *piece_find(src_t *s, i32 idx) {
    for (int i = 0; i < CH_N; i++) if (s->pc[i].data && s->pc[i].idx == idx) return &s->pc[i];
    return NULL;
}

static u32 pieces_total(const src_t *s) { return s->total ? (s->total + CH_SZ - 1) / CH_SZ : 0x7fffffff; }

/* Put a fetched piece in, evicting the one least useful to the reader. */
static void piece_put(src_t *s, i32 idx, u8 *data, u32 len) {
    int slot = -1; i32 rp = s_read_piece;
    for (int i = 0; i < CH_N; i++) if (!s->pc[i].data) { slot = i; break; }
    if (slot < 0) {
        i32 worst = -1;
        for (int i = 0; i < CH_N; i++) {
            i32 d = s->pc[i].idx < rp ? (rp - s->pc[i].idx) * 4 : s->pc[i].idx - rp;   /* behind the reader goes first */
            if (d > worst) { worst = d; slot = i; }
        }
    }
    u8 *old = s->pc[slot].data;
    s->pc[slot].idx = idx; s->pc[slot].data = data; s->pc[slot].len = len; s->pc[slot].used = ++s->tick;
    if (old) kfree(old);
}

static void fetch_worker(void) {
    for (;;) {
        u64 f = mp_irq_off();
        src_t *s = s_src; u32 gen = s_src_gen;
        i32 target = -1;
        char url[URL_MAX];
        if (s && s->url[0] && !s_fetch_fail) {
            if (s_want >= 0 && !piece_find(s, s_want)) target = s_want;
            else {
                u32 np = pieces_total(s);
                for (i32 k = s_read_piece; k < s_read_piece + CH_AHEAD && (u32)k < np; k++)
                    if (!piece_find(s, k)) { target = k; break; }
            }
            kstrcpy(url, s->url);
        }
        s_fetch_wake = false;
        mp_irq_on(f);
        if (target < 0) { timer_wait(20); continue; }
        size_t n = 0; u32 total = 0; bool whole = false;
        u8 *d = browser_fetch_range(url, (u32)target * CH_SZ, CH_SZ, CH_SZ + 16384, &n, &total, &whole, NULL, 0);
        f = mp_irq_off();
        bool same = s_src == s && s_src_gen == gen;
        if (same && d && !whole && n) { piece_put(s, target, d, (u32)n); d = NULL; }
        else if (same && (!d || whole)) s_fetch_fail = true;
        mp_irq_on(f);
        if (d) kfree(d);
        if (!same) continue;
    }
}

static void src_close(src_t *s) {
    u64 f = mp_irq_off();
    if (s_src == s) { s_src = NULL; s_src_gen++; }
    mp_irq_on(f);
    for (int i = 0; i < CH_N; i++) if (s->pc[i].data) kfree(s->pc[i].data);
    if (s->mem_owned) kfree(s->mem_owned);
    kfree(s);
}

static bool should_quit(void) { return mp_stop || mp_req; }

static int src_read(void *opaque, uint8_t *buf, int size) {
    src_t *s = (src_t *)opaque;
    if (s->mem) {
        if (s->pos >= s->mem_len) return AVERROR_EOF;
        u32 n = s->mem_len - (u32)s->pos;
        if ((u32)size < n) n = (u32)size;
        kmemcpy(buf, s->mem + s->pos, n);
        s->pos += n;
        return (int)n;
    }
    if (s->total && s->pos >= s->total) return AVERROR_EOF;
    i32 idx = (i32)(s->pos / CH_SZ);
    u32 off = (u32)(s->pos % CH_SZ);
    s_read_piece = idx;
    u32 waited = 0;
    for (;;) {
        u64 f = mp_irq_off();
        piece_t *p = piece_find(s, idx);
        if (p) {
            p->used = ++s->tick;
            u32 n = p->len > off ? p->len - off : 0;
            if ((u32)size < n) n = (u32)size;
            if (n) kmemcpy(buf, p->data + off, n);
            if (s_want == idx) s_want = -1;
            mp_irq_on(f);
            if (!n) return AVERROR_EOF;
            if (waited) mp_st.buffering = false;
            s->pos += n;
            return (int)n;
        }
        s_want = idx;
        bool fail = s_fetch_fail;
        mp_irq_on(f);
        if (fail) return AVERROR(EIO);
        if (should_quit() || mp_seek_ms >= 0) return AVERROR_EXIT;
        if (waited > 300) mp_st.buffering = true;
        if (waited > 30000) return AVERROR(EIO);
        if (s_fetch_task >= 0) task_wake(s_fetch_task);
        timer_wait(5); waited += 5;
    }
}

static int64_t src_seek(void *opaque, int64_t off, int whence) {
    src_t *s = (src_t *)opaque;
    u64 size = s->mem ? s->mem_len : s->total;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return size ? (int64_t)size : -1;
    i64 np;
    if (whence == SEEK_SET) np = off;
    else if (whence == SEEK_CUR) np = (i64)s->pos + off;
    else if (whence == SEEK_END) { if (!size) return -1; np = (i64)size + off; }
    else return -1;
    if (np < 0) return -1;
    s->pos = (u64)np;
    return np;
}

/* ── pictures ─────────────────────────────────────────────────────── */

typedef struct { u32 *px; u32 cap; u32 w, h; i64 pts_ms; u8 state; } slot_t;   /* 0 free, 1 ready, 2 shown */
static slot_t s_ring[RING_N];
static volatile i32 s_tw = 640, s_th = 360;    /* where the GUI draws */
/* the clock: value at a moment, and whether it runs */
static volatile i64 s_clk_ms;
static volatile u32 s_clk_at;
static volatile bool s_clk_run;
static volatile bool s_video_on;

static i64 clock_now(void) {
    i64 c = s_clk_ms;
    if (s_clk_run) c += (i32)(timer_ms() - s_clk_at);
    return c;
}
static void clock_set(i64 ms, bool run) {
    u64 f = mp_irq_off();
    s_clk_ms = ms; s_clk_at = timer_ms(); s_clk_run = run;
    mp_irq_on(f);
}

void media_video_target(i32 w, i32 h) {
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (w > 1920) w = 1920;
    if (h > 1200) h = 1200;
    s_tw = w; s_th = h;
}

/* The ready picture whose time has come (latest one), or -1. */
static int due_slot(i64 now) {
    int best = -1;
    for (int i = 0; i < RING_N; i++)
        if (s_ring[i].state == 1 && s_ring[i].pts_ms <= now + 8 && (best < 0 || s_ring[i].pts_ms > s_ring[best].pts_ms)) best = i;
    return best;
}

bool media_video_due(void) {
    if (!s_video_on) return false;
    u64 f = mp_irq_off();
    bool due = due_slot(clock_now()) >= 0;
    mp_irq_on(f);
    return due;
}

const u32 *media_video_frame(u32 *w, u32 *h) {
    if (!s_video_on) return NULL;
    u64 f = mp_irq_off();
    int pick = due_slot(clock_now());
    if (pick >= 0) {
        i64 pts = s_ring[pick].pts_ms;
        for (int i = 0; i < RING_N; i++) {
            if (i == pick) continue;
            if (s_ring[i].state == 2 || (s_ring[i].state == 1 && s_ring[i].pts_ms < pts)) s_ring[i].state = 0;
        }
        s_ring[pick].state = 2;
    }
    int show = -1;
    for (int i = 0; i < RING_N; i++) if (s_ring[i].state == 2) show = i;
    const u32 *px = NULL;
    if (show >= 0) { px = s_ring[show].px; *w = s_ring[show].w; *h = s_ring[show].h; }
    mp_irq_on(f);
    return px;
}

static int free_slot(void) {
    for (int i = 0; i < RING_N; i++) if (s_ring[i].state == 0) return i;
    return -1;
}
static int ready_count(void) {
    int n = 0;
    for (int i = 0; i < RING_N; i++) if (s_ring[i].state == 1) n++;
    return n;
}
static void ring_clear(bool keep_shown) {
    u64 f = mp_irq_off();
    for (int i = 0; i < RING_N; i++) if (s_ring[i].state == 1 || (!keep_shown && s_ring[i].state == 2)) s_ring[i].state = 0;
    mp_irq_on(f);
}

/* YUV (any planar FFmpeg layout, 8-16 bit) to ARGB at dw x dh, nearest sample. */
static int s_ytab[256], s_rv[256], s_gu[256], s_gv[256], s_bu[256];
static int s_tab_kind = -1;
static u8 s_clamp[1024];

static void tables(int kind) {            /* bit 0: BT.709, bit 1: full range */
    if (kind == s_tab_kind) return;
    s_tab_kind = kind;
    bool b709 = kind & 1, full = kind & 2;
    double ys = full ? 1.0 : 255.0 / 219.0, cs = full ? 1.0 : 255.0 / 224.0;
    double kr = b709 ? 0.2126 : 0.299, kb = b709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    for (int i = 0; i < 256; i++) {
        double y = ((full ? i : i - 16)) * ys, c = (i - 128) * cs;
        s_ytab[i] = (int)(y * 65536.0);
        s_rv[i] = (int)(c * 2.0 * (1.0 - kr) * 65536.0);
        s_bu[i] = (int)(c * 2.0 * (1.0 - kb) * 65536.0);
        s_gu[i] = (int)(c * 2.0 * (1.0 - kb) * kb / kg * 65536.0);
        s_gv[i] = (int)(c * 2.0 * (1.0 - kr) * kr / kg * 65536.0);
    }
    for (int i = 0; i < 1024; i++) { int v = i - 384; s_clamp[i] = (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }
}

static bool to_argb(const AVFrame *fr, u32 *dst, int dw, int dh) {
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((enum AVPixelFormat)fr->format);
    if (!d || (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BITSTREAM))) return false;
    if (!(d->flags & AV_PIX_FMT_FLAG_PLANAR) && d->nb_components > 1) return false;
    int depth = d->comp[0].depth, sh = depth > 8 ? depth - 8 : 0;
    bool wide = depth > 8, gray = d->nb_components < 3;
    if (!gray && (d->comp[1].plane == d->comp[2].plane)) return false;          /* NV12-style: not from software decoders */
    bool full = fr->color_range == AVCOL_RANGE_JPEG || fr->format == AV_PIX_FMT_YUVJ420P || fr->format == AV_PIX_FMT_YUVJ422P || fr->format == AV_PIX_FMT_YUVJ444P;
    bool b709 = fr->colorspace == AVCOL_SPC_BT709 || (fr->colorspace == AVCOL_SPC_UNSPECIFIED && fr->height >= 720);
    tables((b709 ? 1 : 0) | (full ? 2 : 0));
    int fw = fr->width, fh = fr->height, cwsh = d->log2_chroma_w, chsh = d->log2_chroma_h;
    static int xm[1920], cxm[1920];
    if (dw > 1920) return false;
    for (int x = 0; x < dw; x++) { int sx = (int)(((i64)x * fw + fw / 2) / dw); if (sx >= fw) sx = fw - 1; xm[x] = sx; cxm[x] = sx >> cwsh; }
    const u8 *py = fr->data[0];
    const u8 *pu = gray ? NULL : fr->data[d->comp[1].plane], *pv = gray ? NULL : fr->data[d->comp[2].plane];
    if (!wide && pu && pv && (dw > fw + fw / 8 || dh > fh + fh / 8)) {
        /* blown up: brightness blended between the four nearest samples (the
         * eye sees detail there), colour from the nearest. 8.8 fixed point. */
        static int x0[1920], x1[1920], wx[1920];
        for (int x = 0; x < dw; x++) {
            int q = (int)((((i64)x * 2 + 1) * fw * 128) / dw) - 128;
            if (q < 0) q = 0;
            int i = q >> 8;
            if (i >= fw - 1) { i = fw - 1; q = i << 8; }
            x0[x] = i; x1[x] = i + 1 < fw ? i + 1 : i; wx[x] = q & 255;
        }
        for (int y = 0; y < dh; y++) {
            int q = (int)((((i64)y * 2 + 1) * fh * 128) / dh) - 128;
            if (q < 0) q = 0;
            int sy = q >> 8;
            if (sy >= fh - 1) { sy = fh - 1; q = sy << 8; }
            int wy = q & 255, sy1 = sy + 1 < fh ? sy + 1 : sy;
            const u8 *r0 = py + (i64)sy * fr->linesize[0], *r1 = py + (i64)sy1 * fr->linesize[0];
            int csy = (int)(((i64)y * fh + fh / 2) / dh); if (csy >= fh) csy = fh - 1;
            csy >>= chsh;
            const u8 *ru = pu + (i64)csy * fr->linesize[d->comp[1].plane];
            const u8 *rv = pv + (i64)csy * fr->linesize[d->comp[2].plane];
            u32 *o = dst + (i64)y * dw;
            for (int x = 0; x < dw; x++) {
                int a = r0[x0[x]], b = r0[x1[x]], c = r1[x0[x]], e = r1[x1[x]];
                int top = a * 256 + (b - a) * wx[x], bot = c * 256 + (e - c) * wx[x];
                int Y = (top * 256 + (bot - top) * wy) >> 16;
                int cx = (x0[x] + (wx[x] >> 7)) >> cwsh;
                int U = ru[cx], V = rv[cx];
                int yy = s_ytab[Y];
                int r = (yy + s_rv[V]) >> 16, g = (yy - s_gu[U] - s_gv[V]) >> 16, bl = (yy + s_bu[U]) >> 16;
                o[x] = 0xFF000000u | ((u32)s_clamp[r + 384] << 16) | ((u32)s_clamp[g + 384] << 8) | s_clamp[bl + 384];
            }
        }
        return true;
    }
    for (int y = 0; y < dh; y++) {
        int sy = (int)(((i64)y * fh + fh / 2) / dh); if (sy >= fh) sy = fh - 1;
        int cy = sy >> chsh;
        const u8 *ry = py + (i64)sy * fr->linesize[0];
        const u8 *ru = pu ? pu + (i64)cy * fr->linesize[d->comp[1].plane] : NULL;
        const u8 *rv = pv ? pv + (i64)cy * fr->linesize[d->comp[2].plane] : NULL;
        u32 *o = dst + (i64)y * dw;
        for (int x = 0; x < dw; x++) {
            int Y, U, V;
            if (wide) {
                Y = ((const u16 *)ry)[xm[x]] >> sh;
                U = ru ? ((const u16 *)ru)[cxm[x]] >> sh : 128;
                V = rv ? ((const u16 *)rv)[cxm[x]] >> sh : 128;
                if (Y > 255) Y = 255;
                if (U > 255) U = 255;
                if (V > 255) V = 255;
            } else {
                Y = ry[xm[x]]; U = ru ? ru[cxm[x]] : 128; V = rv ? rv[cxm[x]] : 128;
            }
            int yy = s_ytab[Y];
            int r = (yy + s_rv[V]) >> 16, g = (yy - s_gu[U] - s_gv[V]) >> 16, b = (yy + s_bu[U]) >> 16;
            o[x] = 0xFF000000u | ((u32)s_clamp[r + 384] << 16) | ((u32)s_clamp[g + 384] << 8) | s_clamp[b + 384];
        }
    }
    return true;
}

/* The size to convert at: where the GUI draws, keeping the picture's shape. */
static void out_size(int fw, int fh, int *ow, int *oh) {
    int tw = s_tw, th = s_th;
    int w = tw, h = (int)((i64)tw * fh / (fw ? fw : 1));
    if (h > th) { h = th; w = (int)((i64)th * fw / (fh ? fh : 1)); }
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (w > 1920) w = 1920;
    if (h > 1200) h = 1200;
    *ow = w; *oh = h;
}

/* A decoded picture into a free slot of the queue, converted for the GUI. */
static void place(const AVFrame *fr, i64 pms) {
    int sl = free_slot();
    if (sl < 0) return;
    int ow, oh; out_size(fr->width, fr->height, &ow, &oh);
    u32 need = (u32)(ow * oh);
    if (s_ring[sl].cap < need) {
        if (s_ring[sl].px) kfree(s_ring[sl].px);
        s_ring[sl].px = (u32 *)kmalloc((size_t)need * 4u);
        s_ring[sl].cap = s_ring[sl].px ? need : 0;
    }
    if (s_ring[sl].px && to_argb(fr, s_ring[sl].px, ow, oh)) {
        u64 f = mp_irq_off();
        s_ring[sl].w = (u32)ow; s_ring[sl].h = (u32)oh; s_ring[sl].pts_ms = pms; s_ring[sl].state = 1;
        mp_irq_on(f);
    }
}

#define VQ_N 256

/* ── playback ─────────────────────────────────────────────────────── */

static const char *codec_words(enum AVCodecID id) {
    switch (id) {
    case AV_CODEC_ID_AV1:  return "AV1 video";
    case AV_CODEC_ID_HEVC: return "HEVC (H.265) video";
    case AV_CODEC_ID_MPEG4: return "MPEG-4 Part 2 video";
    case AV_CODEC_ID_AC3: case AV_CODEC_ID_EAC3: return "Dolby audio";
    default: return NULL;
    }
}

static void log_av(const char *what, int err) {
    char b[160], e[64];
    av_strerror(err, e, sizeof e);
    ksprintf(b, "[media] %s: %s\n", what, e);
    serial_write(b);
}

static void play(src_t *src, const char *title) {
    AVFormatContext *fmt = NULL;
    AVIOContext *io = NULL;
    AVCodecContext *vc = NULL, *ac = NULL;
    SwrContext *swr = NULL;
    AVPacket *pkt = NULL;
    AVFrame *fr = NULL;
    i16 *pcm = NULL; u32 pcm_cap = 0;
    int sid = -1;
    const char *fail = NULL;
    char why[112];

    u8 *iobuf = (u8 *)av_malloc(65536);
    io = iobuf ? avio_alloc_context(iobuf, 65536, 0, src, src_read, NULL, src_seek) : NULL;
    fmt = avformat_alloc_context();
    if (!io || !fmt) { fail = "out of memory"; goto out; }
    fmt->pb = io;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    fmt->probesize = 2 << 20;
    fmt->max_analyze_duration = 3 * AV_TIME_BASE;
    int r = avformat_open_input(&fmt, "stream", NULL, NULL);
    if (r < 0) { log_av("open", r); fail = should_quit() ? NULL : "it is not a video or sound file CareOS can read (MP4, WebM, Ogg)"; fmt = NULL; goto out; }
    r = avformat_find_stream_info(fmt, NULL);
    if (r < 0 && should_quit()) goto out;

    int vi = -1, ai = -1;
    const char *skipped = NULL;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVCodecParameters *cp = fmt->streams[i]->codecpar;
        fmt->streams[i]->discard = AVDISCARD_ALL;
        const AVCodec *dec = avcodec_find_decoder(cp->codec_id);
        if (cp->codec_type == AVMEDIA_TYPE_VIDEO && !(fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
            if (!dec) { if (!skipped) skipped = codec_words(cp->codec_id); continue; }
            if (vi < 0) vi = (int)i;
        } else if (cp->codec_type == AVMEDIA_TYPE_AUDIO) {
            if (!dec) { if (!skipped) skipped = codec_words(cp->codec_id); continue; }
            if (ai < 0) ai = (int)i;
        }
    }
    if (vi < 0 && ai < 0) {
        if (skipped) { ksprintf(why, "it uses %s, which CareOS can't decode yet", skipped); fail = why; }
        else fail = "it has no picture or sound CareOS can decode";
        goto out;
    }
    AVStream *vs = vi >= 0 ? fmt->streams[vi] : NULL, *as = ai >= 0 ? fmt->streams[ai] : NULL;
    if (vs) {
        vc = avcodec_alloc_context3(avcodec_find_decoder(vs->codecpar->codec_id));
        if (!vc || avcodec_parameters_to_context(vc, vs->codecpar) < 0) { fail = "out of memory"; goto out; }
        vc->thread_count = 1;
        vc->pkt_timebase = vs->time_base;
        if (vc->width * vc->height > 1920 * 1088) { fail = "the video is larger than 1080p, more than CareOS can decode"; goto out; }
        if ((r = avcodec_open2(vc, NULL, NULL)) < 0) { log_av("video decoder", r); fail = "its video could not be decoded"; goto out; }
        vs->discard = AVDISCARD_DEFAULT;
    }
    if (as) {
        ac = avcodec_alloc_context3(avcodec_find_decoder(as->codecpar->codec_id));
        if (ac && avcodec_parameters_to_context(ac, as->codecpar) >= 0) {
            ac->thread_count = 1;
            ac->pkt_timebase = as->time_base;
            ac->request_sample_fmt = AV_SAMPLE_FMT_S16;
            if ((r = avcodec_open2(ac, NULL, NULL)) < 0) { log_av("audio decoder", r); avcodec_free_context(&ac); }
        } else if (ac) avcodec_free_context(&ac);
        if (ac) as->discard = AVDISCARD_DEFAULT; else as = NULL;
    }
    if (!vc && !ac) { fail = "it could not be decoded"; goto out; }

    u32 rate = 0, och = 0;
    if (ac) {
        if (!audio_available()) { if (!vc) { fail = "this computer has no sound device CareOS can use"; goto out; } }
        else {
            rate = (u32)ac->sample_rate;
            och = ac->ch_layout.nb_channels >= 2 ? 2 : 1;
            AVChannelLayout ol; av_channel_layout_default(&ol, (int)och);
            if (swr_alloc_set_opts2(&swr, &ol, AV_SAMPLE_FMT_S16, (int)rate, &ac->ch_layout, ac->sample_fmt, (int)rate, 0, NULL) < 0 ||
                swr_init(swr) < 0) { swr_free(&swr); }
            if (swr) sid = audio_stream_open(title, rate, (u8)och, 16, AUDIO_KIND_MEDIA, mp_task);
            if (sid < 0) { if (swr) swr_free(&swr); avcodec_free_context(&ac); as = NULL; }
            else if (mp_muted) audio_stream_set_muted((u32)sid, true);
        }
    }
    pkt = av_packet_alloc(); fr = av_frame_alloc();
    if (!pkt || !fr) { fail = "out of memory"; goto out; }

    i64 len_ms = fmt->duration > 0 ? fmt->duration / 1000 : 0;
    {
        u64 f = mp_irq_off();
        mp_st.active = true; mp_st.loading = false; mp_st.paused = false; mp_pause = false;
        kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
        mp_st.video = vc != NULL; mp_st.vw = vc ? (u32)vc->width : 0; mp_st.vh = vc ? (u32)vc->height : 0;
        mp_st.len_ms = (u32)len_ms; mp_st.len_s = (u32)(len_ms / 1000);
        mp_st.pos_ms = 0; mp_st.pos_s = 0;
        mp_st.seekable = (src->mem || src->total) && len_ms > 0;
        mp_st.muted = mp_muted;
        mp_irq_on(f);
    }
    {
        char b[200];
        ksprintf(b, "[media] playing %s: %s %ux%u%s%s, %u Hz %u ch, %u s\n", title, fmt->iformat->name,
                 vc ? (u32)vc->width : 0, vc ? (u32)vc->height : 0, vc ? " " : "", vc ? vc->codec->name : "",
                 rate, och, (u32)(len_ms / 1000));
        serial_write(b);
    }

    ring_clear(false);
    s_video_on = vc != NULL;
    u32 ring_bytes = sid >= 0 ? audio_stream_free_bytes((u32)sid) : 0;
    u32 bpf = och * 2;                                   /* bytes per audio frame */
    u32 ahead_ms = AUDIO_AHEAD_MS;
    if (rate && ring_bytes / bpf * 1000 / rate < ahead_ms + 60) ahead_ms = ring_bytes / bpf * 1000 / rate * 3 / 4;
    i64 a_base_ms = 0;                                   /* the time of the first sound written since a (re)start */
    u64 a_written = 0;                                   /* frames written since then */
    bool a_based = false;
    bool clock_started = false, was_paused = false, eof = false;
    i64 seek_floor = -1;                                 /* drop what decodes before this (after a seek) */
    i64 last_shown_pts = -1;
    u32 late_run = 0, last_pic_ms = timer_ms();
    int skip_level = 0, said = 0, ontime = 0;
    AVFrame *pend = av_frame_alloc();                    /* a decoded picture waiting for a free slot */
    bool have_pend = false; i64 pend_pms = 0;
    AVPacket *vq[VQ_N]; int vq_h = 0, vq_n = 0;          /* video packets waiting for the decoder */
    bool vflush_sent = false, vflushed = false;
    if (!pend) { fail = "out of memory"; goto out; }
    clock_set(0, false);

    while (!should_quit()) {
        /* where the clock is, from the sound actually played */
        if (sid >= 0 && a_based && !was_paused) {
            u32 room = audio_stream_free_bytes((u32)sid);
            u32 queued = ring_bytes > room ? (ring_bytes - room) / bpf : 0;
            i64 played = (i64)a_written - queued;
            if (played < 0) played = 0;
            clock_set(a_base_ms + played * 1000 / rate, true);
            clock_started = true;
        }
        i64 now = clock_now();
        mp_st.pos_ms = now > 0 ? (u32)now : 0; mp_st.pos_s = mp_st.pos_ms / 1000;

        /* a seek */
        if (mp_seek_ms >= 0 && mp_st.seekable) {
            i64 to = mp_seek_ms;
            mp_seek_ms = -1;
            if (to > len_ms) to = len_ms;
            int sr = avformat_seek_file(fmt, -1, INT64_MIN, to * 1000, to * 1000, 0);
            if (sr < 0) sr = av_seek_frame(fmt, -1, to * 1000, AVSEEK_FLAG_BACKWARD);
            if (vc) avcodec_flush_buffers(vc);
            if (ac) avcodec_flush_buffers(ac);
            if (swr) swr_init(swr);
            if (sid >= 0) audio_stream_stop((u32)sid);
            ring_clear(true);
            while (vq_n) { av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--; }
            if (have_pend) { av_frame_unref(pend); have_pend = false; }
            vflush_sent = vflushed = false;
            a_based = false; a_written = 0; eof = false;
            seek_floor = to;
            clock_set(to, false); clock_started = false;
            mp_st.pos_ms = (u32)to; mp_st.pos_s = (u32)(to / 1000);
            { char b[64]; ksprintf(b, "[media] seek to %u ms\n", (u32)to); serial_write(b); }
            continue;
        }
        mp_seek_ms = -1;
        if (mp_muted != mp_st.muted) { mp_st.muted = mp_muted; if (sid >= 0) audio_stream_set_muted((u32)sid, mp_muted); }

        /* pause */
        if (mp_pause) {
            if (!was_paused) {
                was_paused = true; mp_st.paused = true;
                i64 at = clock_now();
                if (sid >= 0) audio_stream_stop((u32)sid);
                clock_set(at, false);
                serial_write("[media] paused\n");
            }
            timer_wait(10);
            continue;
        }
        if (was_paused) {
            was_paused = false; mp_st.paused = false;
            i64 at = clock_now();
            ring_bytes = sid >= 0 ? audio_stream_free_bytes((u32)sid) : 0;
            a_based = false; a_written = 0;
            clock_set(at, clock_started && sid < 0);
            serial_write("[media] resumed\n");
        }

        /* a picture that waited for a free slot */
        if (have_pend && free_slot() >= 0) { place(pend, pend_pms); av_frame_unref(pend); have_pend = false; last_shown_pts = pend_pms; last_pic_ms = timer_ms(); }

        /* the end: everything decoded, wait for the last picture and sound */
        if (eof && !vq_n && !have_pend && vflushed) {
            bool pics_left = vc && ready_count() > 0;
            bool snd_left = sid >= 0 && !audio_stream_drained((u32)sid);
            if (!pics_left && !snd_left) break;
            timer_wait(10);
            continue;
        }

        /* enough decoded ahead? */
        i64 a_ahead = a_based ? (i64)(a_base_ms + (i64)a_written * 1000 / rate) - now : 0;
        bool need_audio = sid >= 0 && !eof && (!a_based || a_ahead < ahead_ms);
        bool need_video = vc && !have_pend && (vq_n || !eof) && free_slot() >= 0;
        if (!need_audio && !need_video) { timer_wait(3); continue; }

        /* read a packet unless the queued pictures are plenty and the sound is fine */
        bool read_more = !eof && vq_n < VQ_N && (need_audio || vq_n < 8);
        if (read_more) {
            r = av_read_frame(fmt, pkt);
            if (r == AVERROR_EXIT) { if (should_quit()) break; continue; }   /* a seek arrived mid-read */
            if (r < 0) {
                if (r != AVERROR_EOF) log_av("read", r);
                eof = true;
                if (ac) avcodec_send_packet(ac, NULL);
            } else if (vc && pkt->stream_index == vi) {
                AVPacket *q = av_packet_alloc();
                if (q) { av_packet_move_ref(q, pkt); vq[(vq_h + vq_n) % VQ_N] = q; vq_n++; }
            } else if (ac && pkt->stream_index == ai) {
                avcodec_send_packet(ac, pkt);
            }
            if (r >= 0) av_packet_unref(pkt);
        } else if (!vq_n && !have_pend && (eof || !need_video)) timer_wait(2);

        /* pictures: feed the decoder from the queue, take what it gives */
        while (vc && !have_pend) {
            int rr = avcodec_receive_frame(vc, fr);
            if (rr == 0) {
                i64 pts = fr->best_effort_timestamp;
                i64 pms = pts == AV_NOPTS_VALUE ? last_shown_pts + 33 : av_rescale_q(pts, vs->time_base, (AVRational){1, 1000});
                if (vs->start_time != AV_NOPTS_VALUE) pms -= av_rescale_q(vs->start_time, vs->time_base, (AVRational){1, 1000});
                if (seek_floor >= 0 && pms < seek_floor - 20) { av_frame_unref(fr); continue; }
                if (!clock_started && sid < 0) {                 /* no sound: the clock starts with the first picture */
                    clock_set(seek_floor >= 0 ? seek_floor : pms, true); clock_started = true;
                }
                if (sid < 0 || a_based) seek_floor = -1;
                now = clock_now();
                bool late = clock_started && pms < now - 50;
                if (late && timer_ms() - last_pic_ms < 250) {
                    late_run++;
                    if (late_run > 3 && skip_level < 1) { skip_level = 1; vc->skip_loop_filter = AVDISCARD_ALL; if (!(said & 1)) serial_write("[media] behind: skipping the loop filter\n"); said |= 1; }
                    if (late_run > 20 && skip_level < 2) { skip_level = 2; vc->skip_frame = AVDISCARD_NONREF; if (!(said & 2)) serial_write("[media] behind: skipping some frames\n"); said |= 2; }
                    av_frame_unref(fr);
                    continue;
                }
                if (late) ontime = 0;
                if (!late) {
                    late_run = 0;
                    if (skip_level && ready_count() >= 3 && ++ontime > 60) {   /* a good stretch first: no flapping */
                        ontime = 0;
                        skip_level--;
                        if (skip_level < 2) vc->skip_frame = AVDISCARD_DEFAULT;
                        if (skip_level < 1) vc->skip_loop_filter = AVDISCARD_DEFAULT;
                    }
                }
                if (free_slot() < 0) { av_frame_move_ref(pend, fr); pend_pms = pms; have_pend = true; break; }
                place(fr, pms);
                last_shown_pts = pms; last_pic_ms = timer_ms();
                av_frame_unref(fr);
                continue;
            }
            if (rr == AVERROR_EOF) { vflushed = true; break; }
            /* EAGAIN: it wants input */
            if (vq_n) {
                int sr = avcodec_send_packet(vc, vq[vq_h]);
                if (sr == AVERROR(EAGAIN)) continue;
                av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--;
                continue;
            }
            if (eof && !vflush_sent) { avcodec_send_packet(vc, NULL); vflush_sent = true; continue; }
            break;
        }
        if (!vc) vflushed = true;
        /* sound out */
        while (ac && avcodec_receive_frame(ac, fr) == 0) {
            if (sid < 0 || !swr) { av_frame_unref(fr); continue; }
            i64 pts = fr->best_effort_timestamp;
            i64 pms = pts == AV_NOPTS_VALUE ? -1 : av_rescale_q(pts, as->time_base, (AVRational){1, 1000});
            if (pms >= 0 && as->start_time != AV_NOPTS_VALUE) pms -= av_rescale_q(as->start_time, as->time_base, (AVRational){1, 1000});
            if (seek_floor >= 0 && pms >= 0 && pms < seek_floor - 30 && vc) { av_frame_unref(fr); continue; }
            u32 outn = (u32)swr_get_out_samples(swr, fr->nb_samples);
            if (outn * och > pcm_cap) {
                if (pcm) av_free(pcm);
                pcm_cap = outn * och + 4096;
                pcm = (i16 *)av_malloc(pcm_cap * sizeof(i16));
                if (!pcm) { pcm_cap = 0; av_frame_unref(fr); continue; }
            }
            u8 *outp[1] = { (u8 *)pcm };
            int got = swr_convert(swr, outp, (int)outn, (const u8 **)fr->extended_data, fr->nb_samples);
            if (got > 0) {
                if (!a_based) {
                    a_based = true; a_written = 0;
                    a_base_ms = pms >= 0 ? pms : clock_now();
                    if (!vc) seek_floor = -1;
                }
                if (audio_stream_write_all((u32)sid, pcm, (u32)got * bpf, 3000) <= 0) { fail = "the sound device stopped"; av_frame_unref(fr); goto out; }
                a_written += (u32)got;
            }
            av_frame_unref(fr);
        }
    }

    while (vq_n) { av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--; }
    av_frame_free(&pend);
out:
    s_video_on = false;
    if (fail) mp_set_error(fail, title);
    serial_write(mp_req ? "[media] replaced\n" : mp_stop ? "[media] stopped\n" : fail ? "" : "[media] finished\n");
    if (sid >= 0) {
        if (mp_stop || mp_req || fail) audio_stream_stop((u32)sid);
        audio_stream_close((u32)sid, false);
    }
    if (pcm) av_free(pcm);
    if (swr) swr_free(&swr);
    if (vc) avcodec_free_context(&vc);
    if (ac) avcodec_free_context(&ac);
    if (fr) av_frame_free(&fr);
    if (pkt) av_packet_free(&pkt);
    if (fmt) avformat_close_input(&fmt);
    if (io) { av_freep(&io->buffer); avio_context_free(&io); }
    else if (iobuf) av_free(iobuf);
    ring_clear(false);
    u64 f = mp_irq_off();
    mp_st.active = false; mp_st.paused = false; mp_st.video = false; mp_st.buffering = false; mp_st.loading = false;
    mp_irq_on(f);
}

static void av_log_serial(void *avcl, int level, const char *fmt, va_list vl) {
    (void)avcl;
    if (level > AV_LOG_ERROR) return;
    char b[256];
    kvsnprintf(b, sizeof b - 2, fmt, vl);
    serial_write("[ffmpeg] "); serial_write(b);
}

static void av_once(void) {
    static bool done;
    if (done) return;
    done = true;
    av_log_set_callback(av_log_serial);
}

void av_play_mem(const u8 *data, u32 len, const char *title) {
    av_once();
    src_t *s = (src_t *)kmalloc(sizeof(src_t));
    if (!s) { mp_set_error("out of memory", title); return; }
    kmemset(s, 0, sizeof *s);
    s->mem = data; s->mem_len = len;
    play(s, title);
    kfree(s);
}

void av_play_url(const char *url, const char *title) {
    av_once();
    src_t *s = (src_t *)kmalloc(sizeof(src_t));
    if (!s) { mp_set_error("out of memory", title); return; }
    kmemset(s, 0, sizeof *s);
    /* the first piece here, which also says how big it is and where redirects end */
    size_t n = 0; u32 total = 0; bool whole = false;
    char final_url[URL_MAX];
    u8 *d = browser_fetch_range(url, 0, CH_SZ, CH_SZ + 16384, &n, &total, &whole, final_url, sizeof final_url);
    if (should_quit()) { if (d) kfree(d); kfree(s); return; }
    if (!d || !n) {
        if (d) kfree(d);
        kfree(s);
        mp_set_error("it could not be downloaded", title);
        return;
    }
    if (whole) {
        /* no ranges here: the whole file, as one piece of memory */
        if (n >= CH_SZ + 16384 - 1) {
            kfree(d);
            d = browser_fetch_get(url, 96u << 20, &n);
            if (!d || !n) { if (d) kfree(d); kfree(s); mp_set_error("it could not be downloaded", title); return; }
            if (should_quit()) { kfree(d); kfree(s); return; }
        }
        s->mem = d; s->mem_len = (u32)n; s->mem_owned = d;
        serial_write("[media] the server does not stream: downloaded whole\n");
    } else {
        kstrncpy(s->url, final_url[0] ? final_url : url, URL_MAX - 1);
        s->total = total;
        piece_put(s, 0, d, (u32)n);
        { char b[96]; ksprintf(b, "[media] streaming, %u KB in all\n", total / 1024); serial_write(b); }
    }
    u64 f = mp_irq_off();
    s_src = s; s_src_gen++; s_want = -1; s_read_piece = 0; s_fetch_fail = false;
    mp_irq_on(f);
    if (!s->mem && s_fetch_task < 0) s_fetch_task = task_create("media-fetch", fetch_worker);
    play(s, title);
    src_close(s);
}
