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
 * loop filter and then non-reference frames are skipped until it catches up.
 *
 * A page's own player (YouTube's) feeds media in through Media Source
 * Extensions instead: then each SourceBuffer (web/engine/mse.c) is an input of
 * its own, read as a stream; seeking starts the readers again at the new time. */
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
#include "../web/engine/web.h"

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

/* An input: one demuxer, over a streamed / in-memory file, or over one
 * SourceBuffer of a page's Media Source (web/engine/mse.c). A file has both
 * picture and sound in one input; a Media Source usually has two. */
typedef struct {
    AVFormatContext *fmt;
    AVIOContext *io;
    src_t *src;                         /* a file, or */
    int session, buf;                   /* a Media Source buffer (session -1: a file) */
    web_mse_cursor_t cur;
    bool reinit;                        /* the next part needs another init segment */
} input_t;

/* Media Source: what the page appended, waiting while it has not appended enough. */
static int mse_read(void *opaque, uint8_t *buf, int size) {
    input_t *in = (input_t *)opaque;
    u32 waited = 0;
    for (;;) {
        int r = web_mse_read(in->session, in->buf, &in->cur, buf, size);
        if (r > 0) { if (waited) mp_st.buffering = false; return r; }
        if (r == -1) return AVERROR_EOF;
        if (r == -2) { in->reinit = true; return AVERROR_EOF; }
        if (should_quit() || mp_seek_ms >= 0) return AVERROR_EXIT;
        if (!web_mse_buffers(in->session)) return AVERROR_EOF;          /* the page went away */
        if (waited > 250) mp_st.buffering = true;
        timer_wait(10); waited += 10;
    }
}

static void input_close(input_t *in) {
    if (in->fmt) avformat_close_input(&in->fmt);
    if (in->io) { av_freep(&in->io->buffer); avio_context_free(&in->io); }
    in->reinit = false;
}

/* (Re)open an input; a Media Source one from time t (seconds). 0 or an AVERROR. */
static int input_open(input_t *in, double t) {
    input_close(in);
    u8 *iobuf = (u8 *)av_malloc(65536);
    if (!iobuf) return AVERROR(ENOMEM);
    if (in->session >= 0) {
        web_mse_cursor_at(&in->cur, t);
        in->io = avio_alloc_context(iobuf, 65536, 0, in, mse_read, NULL, NULL);    /* no seeking: a stream */
    } else in->io = avio_alloc_context(iobuf, 65536, 0, in->src, src_read, NULL, src_seek);
    if (!in->io) { av_free(iobuf); return AVERROR(ENOMEM); }
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt) return AVERROR(ENOMEM);
    fmt->pb = in->io;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    fmt->probesize = in->session >= 0 ? (256 << 10) : (2 << 20);
    fmt->max_analyze_duration = (in->session >= 0 ? 1 : 3) * AV_TIME_BASE;
    int r = avformat_open_input(&fmt, "stream", NULL, NULL);          /* frees fmt when it fails */
    if (r < 0) return r;
    in->fmt = fmt;
    r = avformat_find_stream_info(fmt, NULL);
    if (r < 0 && should_quit()) return AVERROR_EXIT;
    return 0;
}

/* The first stream of a kind in an input that CareOS can decode (-1 none);
 * *skipped names a codec it could not. */
static int pick_stream(AVFormatContext *fmt, enum AVMediaType type, const char **skipped) {
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVCodecParameters *cp = fmt->streams[i]->codecpar;
        if (cp->codec_type != type) continue;
        if (type == AVMEDIA_TYPE_VIDEO && (fmt->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        if (!avcodec_find_decoder(cp->codec_id)) { if (skipped && !*skipped) *skipped = codec_words(cp->codec_id); continue; }
        return (int)i;
    }
    return -1;
}

static AVCodecContext *open_decoder(AVStream *st, bool audio, const char **fail) {
    AVCodecContext *c = avcodec_alloc_context3(avcodec_find_decoder(st->codecpar->codec_id));
    if (!c || avcodec_parameters_to_context(c, st->codecpar) < 0) { if (c) avcodec_free_context(&c); *fail = "out of memory"; return NULL; }
    c->thread_count = 1;
    c->pkt_timebase = st->time_base;
    if (audio) c->request_sample_fmt = AV_SAMPLE_FMT_S16;
    else if (c->width * c->height > 1920 * 1088) { avcodec_free_context(&c); *fail = "the video is larger than 1080p, more than CareOS can decode"; return NULL; }
    int r = avcodec_open2(c, NULL, NULL);
    if (r < 0) { log_av(audio ? "audio decoder" : "video decoder", r); avcodec_free_context(&c); *fail = audio ? NULL : "its video could not be decoded"; return NULL; }
    return c;
}

volatile u8 mp_volume = 100;
volatile u32 mp_dropped, mp_shown;

/* Play ins[0..nin) (one file, or a Media Source's buffers) from start_ms. */
static void play(input_t *ins, int nin, const char *title, i64 start_ms) {
    AVCodecContext *vc = NULL, *ac = NULL;
    SwrContext *swr = NULL;
    AVPacket *pkt = NULL;
    AVFrame *fr = NULL;
    i16 *pcm = NULL; u32 pcm_cap = 0;
    int sid = -1;
    const char *fail = NULL;
    char why[112];
    const bool mse = ins[0].session >= 0;
    const int session = ins[0].session;
    AVFrame *pend = NULL;
    AVPacket *vq[VQ_N]; int vq_h = 0, vq_n = 0;          /* video packets waiting for the decoder */
    int r;

    for (int k = 0; k < nin; k++) {
        r = input_open(&ins[k], start_ms / 1000.0);
        if (r < 0) {
            if (r != AVERROR_EXIT) log_av("open", r);
            if (!should_quit()) fail = mse ? "the page sent media CareOS cannot read" : "it is not a video or sound file CareOS can read (MP4, WebM, Ogg)";
            goto out;
        }
    }

    /* which input holds the pictures, which the sound */
    int vin = -1, vi = -1, ain = -1, ai = -1;
    const char *skipped = NULL;
    for (int k = 0; k < nin; k++) {
        AVFormatContext *fmt = ins[k].fmt;
        for (unsigned i = 0; i < fmt->nb_streams; i++) fmt->streams[i]->discard = AVDISCARD_ALL;
        if (vin < 0) { int s = pick_stream(fmt, AVMEDIA_TYPE_VIDEO, &skipped); if (s >= 0) { vin = k; vi = s; } }
        if (ain < 0) { int s = pick_stream(fmt, AVMEDIA_TYPE_AUDIO, &skipped); if (s >= 0) { ain = k; ai = s; } }
    }
    if (vin < 0 && ain < 0) {
        if (skipped) { ksprintf(why, "it uses %s, which CareOS can't decode yet", skipped); fail = why; }
        else fail = "it has no picture or sound CareOS can decode";
        goto out;
    }
    #define VS (vin >= 0 ? ins[vin].fmt->streams[vi] : NULL)
    #define AS (ain >= 0 ? ins[ain].fmt->streams[ai] : NULL)
    if (vin >= 0) {
        vc = open_decoder(VS, false, &fail);
        if (!vc) goto out;
        VS->discard = AVDISCARD_DEFAULT;
    }
    if (ain >= 0) {
        const char *af = NULL;
        ac = open_decoder(AS, true, &af);
        if (ac) AS->discard = AVDISCARD_DEFAULT; else ain = -1;
    }
    if (!vc && !ac) { fail = "it could not be decoded"; goto out; }

    u32 rate = 0, och = 0;
    if (ac) {
        if (!audio_available()) { if (!vc) { fail = "this computer has no sound device CareOS can use"; goto out; } avcodec_free_context(&ac); ain = -1; }
        else {
            rate = (u32)ac->sample_rate;
            och = ac->ch_layout.nb_channels >= 2 ? 2 : 1;
            AVChannelLayout ol; av_channel_layout_default(&ol, (int)och);
            if (swr_alloc_set_opts2(&swr, &ol, AV_SAMPLE_FMT_S16, (int)rate, &ac->ch_layout, ac->sample_fmt, (int)rate, 0, NULL) < 0 ||
                swr_init(swr) < 0) { swr_free(&swr); }
            if (swr) sid = audio_stream_open(title, rate, (u8)och, 16, AUDIO_KIND_MEDIA, mp_task);
            if (sid < 0) { if (swr) swr_free(&swr); avcodec_free_context(&ac); ain = -1; }
            else { if (mp_muted) audio_stream_set_muted((u32)sid, true); audio_stream_set_volume((u32)sid, mp_volume); }
        }
    }
    pkt = av_packet_alloc(); fr = av_frame_alloc(); pend = av_frame_alloc();
    if (!pkt || !fr || !pend) { fail = "out of memory"; goto out; }

    /* A file's times start at 0; a Media Source's are the presentation times the page uses. */
    #define TS_MS(pts, st) (av_rescale_q((pts), (st)->time_base, (AVRational){1, 1000}) - \
        (!mse && (st)->start_time != AV_NOPTS_VALUE ? av_rescale_q((st)->start_time, (st)->time_base, (AVRational){1, 1000}) : 0))
    i64 len_ms = mse ? (i64)(web_mse_duration(session) * 1000.0) : (ins[0].fmt->duration > 0 ? ins[0].fmt->duration / 1000 : 0);
    {
        u64 f = mp_irq_off();
        mp_st.active = true; mp_st.loading = false; mp_st.ended = false;
        mp_st.paused = mp_pause;
        kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
        mp_st.video = vc != NULL; mp_st.vw = vc ? (u32)vc->width : 0; mp_st.vh = vc ? (u32)vc->height : 0;
        mp_st.len_ms = (u32)len_ms; mp_st.len_s = (u32)(len_ms / 1000);
        mp_st.pos_ms = (u32)start_ms; mp_st.pos_s = (u32)(start_ms / 1000);
        mp_st.seekable = mse || ((ins[0].src->mem || ins[0].src->total) && len_ms > 0);
        mp_st.muted = mp_muted; mp_st.volume = mp_volume;
        mp_dropped = mp_shown = 0;
        mp_irq_on(f);
    }
    {
        char b[220];
        ksprintf(b, "[media] playing %s: %s%s %ux%u%s%s, %u Hz %u ch, %u s%s\n", title, ins[0].fmt->iformat->name,
                 nin > 1 ? " + another" : "", vc ? (u32)vc->width : 0, vc ? (u32)vc->height : 0, vc ? " " : "", vc ? vc->codec->name : "",
                 rate, och, (u32)(len_ms / 1000), mse ? " (Media Source)" : "");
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
    bool clock_started = false, was_paused = false, veof = vc == NULL, aeof = ac == NULL, finished = false;
    i64 seek_floor = start_ms > 0 ? start_ms : -1;       /* drop what decodes before this (after a seek) */
    i64 last_shown_pts = -1;
    u32 late_run = 0, last_pic_ms = timer_ms();
    int skip_level = 0, said = 0, ontime = 0;
    bool have_pend = false; i64 pend_pms = 0;
    bool vflush_sent = false, vflushed = false;
    u8 vol = mp_volume;
    clock_set(start_ms, false);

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
        if (mse) { len_ms = (i64)(web_mse_duration(session) * 1000.0); mp_st.len_ms = (u32)len_ms; mp_st.len_s = (u32)(len_ms / 1000); }

        /* a seek */
        if (mp_seek_ms >= 0 && mp_st.seekable) {
            i64 to = mp_seek_ms;
            mp_seek_ms = -1;
            if (len_ms > 0 && to > len_ms) to = len_ms;
            if (sid >= 0) audio_stream_stop((u32)sid);
            ring_clear(true);
            while (vq_n) { av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--; }
            if (have_pend) { av_frame_unref(pend); have_pend = false; }
            if (mse) {
                /* a stream cannot seek: start each reader again where the page has (or will put) that time */
                mp_st.buffering = true;
                bool ok = true;
                for (int k = 0; k < nin && ok; k++) {
                    r = input_open(&ins[k], to / 1000.0);
                    if (r < 0) ok = false;
                }
                mp_st.buffering = false;
                if (!ok) { if (should_quit()) break; if (mp_seek_ms >= 0) continue; fail = "the page's media could not be read after seeking"; goto out; }
                for (int k = 0; k < nin; k++) for (unsigned i = 0; i < ins[k].fmt->nb_streams; i++) ins[k].fmt->streams[i]->discard = AVDISCARD_ALL;
                if (vin >= 0) { int s = pick_stream(ins[vin].fmt, AVMEDIA_TYPE_VIDEO, NULL); if (s < 0) { fail = "the picture went missing"; goto out; } vi = s; VS->discard = AVDISCARD_DEFAULT; }
                if (ain >= 0) { int s = pick_stream(ins[ain].fmt, AVMEDIA_TYPE_AUDIO, NULL); if (s < 0) { avcodec_free_context(&ac); ain = -1; } else { ai = s; AS->discard = AVDISCARD_DEFAULT; } }
            } else {
                for (int k = 0; k < nin; k++) {
                    int sr = avformat_seek_file(ins[k].fmt, -1, INT64_MIN, to * 1000, to * 1000, 0);
                    if (sr < 0) av_seek_frame(ins[k].fmt, -1, to * 1000, AVSEEK_FLAG_BACKWARD);
                }
            }
            if (vc) avcodec_flush_buffers(vc);
            if (ac) avcodec_flush_buffers(ac);
            if (swr) swr_init(swr);
            vflush_sent = vflushed = false;
            a_based = false; a_written = 0; veof = vc == NULL; aeof = ac == NULL;
            seek_floor = to;
            clock_set(to, false); clock_started = false;
            mp_st.pos_ms = (u32)to; mp_st.pos_s = (u32)(to / 1000); mp_st.ended = false;
            { char b[64]; ksprintf(b, "[media] seek to %u ms\n", (u32)to); serial_write(b); }
            continue;
        }
        mp_seek_ms = -1;
        if (mp_muted != mp_st.muted) { mp_st.muted = mp_muted; if (sid >= 0) audio_stream_set_muted((u32)sid, mp_muted); }
        if (mp_volume != vol) { vol = mp_volume; mp_st.volume = vol; if (sid >= 0) audio_stream_set_volume((u32)sid, vol); }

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
        if (have_pend && free_slot() >= 0) { place(pend, pend_pms); mp_shown++; av_frame_unref(pend); have_pend = false; last_shown_pts = pend_pms; last_pic_ms = timer_ms(); }

        /* the end: everything decoded, wait for the last picture and sound */
        if (veof && aeof && !vq_n && !have_pend && vflushed) {
            bool pics_left = vc && ready_count() > 0;
            bool snd_left = sid >= 0 && !audio_stream_drained((u32)sid);
            if (!pics_left && !snd_left) { finished = true; break; }
            timer_wait(10);
            continue;
        }

        /* enough decoded ahead? */
        i64 a_ahead = a_based ? (i64)(a_base_ms + (i64)a_written * 1000 / rate) - now : 0;
        bool need_audio = sid >= 0 && !aeof && (!a_based || a_ahead < ahead_ms);
        bool need_video = vc && !have_pend && (vq_n || !veof) && free_slot() >= 0;
        if (!need_audio && !need_video) { timer_wait(3); continue; }

        /* read packets: from the input that has what is needed */
        bool want_v = vc && !veof && vq_n < VQ_N && (vq_n < 8 || (vin == ain && need_audio));
        bool want_a = need_audio && !aeof;
        int from[2], nfrom = 0;
        if (vin >= 0 && vin == ain) { if (want_v || want_a) from[nfrom++] = vin; }
        else { if (want_a) from[nfrom++] = ain; if (want_v) from[nfrom++] = vin; }
        bool read_any = false;
        for (int q = 0; q < nfrom; q++) {
            int k = from[q];
            r = av_read_frame(ins[k].fmt, pkt);
            if (r == AVERROR_EXIT) break;                    /* a seek, or stopping, arrived mid-read */
            read_any = true;
            if (r < 0) {
                if (mse && ins[k].reinit) {
                    /* a new init segment (another quality): a new reader, and a new decoder */
                    double t = ins[k].cur.target;
                    { char b[96]; ksprintf(b, "[media] the page changed the stream's format at %u ms\n", (u32)(t * 1000)); serial_write(b); }
                    if (input_open(&ins[k], t) < 0) { if (should_quit() || mp_seek_ms >= 0) break; fail = "the page's new stream could not be read"; goto out; }
                    for (unsigned i = 0; i < ins[k].fmt->nb_streams; i++) ins[k].fmt->streams[i]->discard = AVDISCARD_ALL;
                    if (k == vin) {
                        int s = pick_stream(ins[k].fmt, AVMEDIA_TYPE_VIDEO, NULL);
                        if (s < 0) { fail = "the picture went missing"; goto out; }
                        vi = s; VS->discard = AVDISCARD_DEFAULT;
                        while (vq_n) { av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--; }
                        avcodec_free_context(&vc);
                        vc = open_decoder(VS, false, &fail);
                        if (!vc) goto out;
                        mp_st.vw = (u32)vc->width; mp_st.vh = (u32)vc->height;
                        skip_level = 0; late_run = 0;
                    }
                    if (k == ain) {
                        int s = pick_stream(ins[k].fmt, AVMEDIA_TYPE_AUDIO, NULL);
                        if (s >= 0) {
                            ai = s; AS->discard = AVDISCARD_DEFAULT;
                            const char *af = NULL;
                            AVCodecContext *n = open_decoder(AS, true, &af);
                            if (n && n->sample_rate == ac->sample_rate && n->ch_layout.nb_channels == ac->ch_layout.nb_channels) { avcodec_free_context(&ac); ac = n; }
                            else if (n) avcodec_free_context(&n);
                        }
                    }
                    continue;
                }
                if (r != AVERROR_EOF) log_av("read", r);
                if (k == vin) veof = true;
                if (k == ain) { aeof = true; if (ac) avcodec_send_packet(ac, NULL); }
            } else if (vc && k == vin && pkt->stream_index == vi) {
                AVPacket *qp = av_packet_alloc();
                if (qp) { av_packet_move_ref(qp, pkt); vq[(vq_h + vq_n) % VQ_N] = qp; vq_n++; }
            } else if (ac && k == ain && pkt->stream_index == ai) {
                avcodec_send_packet(ac, pkt);
            }
            if (r >= 0) av_packet_unref(pkt);
        }
        if (nfrom && r == AVERROR_EXIT && !read_any) { if (should_quit()) break; continue; }
        if (!nfrom && !vq_n && !have_pend) timer_wait(2);

        /* pictures: feed the decoder from the queue, take what it gives */
        while (vc && !have_pend) {
            int rr = avcodec_receive_frame(vc, fr);
            if (rr == 0) {
                i64 pts = fr->best_effort_timestamp;
                i64 pms = pts == AV_NOPTS_VALUE ? last_shown_pts + 33 : TS_MS(pts, VS);
                if (seek_floor >= 0 && pms < seek_floor - 20) { av_frame_unref(fr); continue; }
                if (!clock_started && sid < 0) {                 /* no sound: the clock starts with the first picture */
                    clock_set(seek_floor >= 0 ? seek_floor : pms, true); clock_started = true;
                }
                if (sid < 0 || a_based) seek_floor = -1;
                now = clock_now();
                bool late = clock_started && pms < now - 50;
                if (late && timer_ms() - last_pic_ms < 250) {
                    late_run++; mp_dropped++;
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
                place(fr, pms); mp_shown++;
                if ((u32)fr->width != mp_st.vw || (u32)fr->height != mp_st.vh) { mp_st.vw = (u32)fr->width; mp_st.vh = (u32)fr->height; }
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
            if (veof && !vflush_sent) { avcodec_send_packet(vc, NULL); vflush_sent = true; continue; }
            break;
        }
        if (!vc) vflushed = true;
        /* sound out */
        while (ac && avcodec_receive_frame(ac, fr) == 0) {
            if (sid < 0 || !swr) { av_frame_unref(fr); continue; }
            i64 pts = fr->best_effort_timestamp;
            i64 pms = pts == AV_NOPTS_VALUE ? -1 : TS_MS(pts, AS);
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
    #undef VS
    #undef AS
    #undef TS_MS

out:
    while (vq_n) { av_packet_free(&vq[vq_h]); vq_h = (vq_h + 1) % VQ_N; vq_n--; }
    if (pend) av_frame_free(&pend);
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
    for (int k = 0; k < nin; k++) input_close(&ins[k]);
    ring_clear(false);
    u64 f = mp_irq_off();
    mp_st.active = false; mp_st.paused = false; mp_st.video = false; mp_st.buffering = false; mp_st.loading = false;
    mp_st.ended = finished && !fail;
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

static void play_src(src_t *s, const char *title) {
    input_t in; kmemset(&in, 0, sizeof in);
    in.src = s; in.session = -1;
    play(&in, 1, title, 0);
}

void av_play_mem(const u8 *data, u32 len, const char *title) {
    av_once();
    src_t *s = (src_t *)kmalloc(sizeof(src_t));
    if (!s) { mp_set_error("out of memory", title); return; }
    kmemset(s, 0, sizeof *s);
    s->mem = data; s->mem_len = len;
    play_src(s, title);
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
    play_src(s, title);
    src_close(s);
}

/* A page's Media Source: its SourceBuffers are the inputs. */
void av_play_mse(int session, const char *title, u32 start_ms) {
    av_once();
    input_t ins[2];
    kmemset(ins, 0, sizeof ins);
    int n = web_mse_buffers(session);
    if (n <= 0) { mp_set_error("the page's media went away", title); return; }
    if (n > 2) n = 2;
    for (int k = 0; k < n; k++) { ins[k].session = session; ins[k].buf = k; }
    play(ins, n, title, (i64)start_ms);
}
