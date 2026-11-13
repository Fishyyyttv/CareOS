/* web/engine/mse.c -- Media Source Extensions: the bytes a page appends to a
 * SourceBuffer, kept for the platform's player.
 *
 * A page's player (YouTube's, for one) downloads a video in pieces and hands
 * them over with SourceBuffer.appendBuffer(): first an init segment (MP4
 * ftyp+moov, or WebM's EBML header, Segment start, Info and Tracks), then media
 * segments (MP4 moof+mdat, WebM Clusters), in any order, often in parts. Here
 * the appended bytes are cut into whole segments, each is timed (MP4 tfdt and
 * trun, WebM cluster and block timecodes) so `buffered` can be answered, and
 * kept in time order. The player reads one buffer as a plain stream: the init
 * segment, then the segment holding the start time, then the ones after it.
 *
 * The page appends from its task, the player reads from its own: every touch
 * of a session is under g_web.lock. */
#include "engine.h"

typedef uint64_t u64;
typedef int64_t i64;

#define MSE_SESS   4
#define MSE_BUFS   2
#define MSE_SEGS   768
#define MSE_INITS  4
#define VIDEO_QUOTA (28u << 20)
#define AUDIO_QUOTA (8u << 20)
#define ACC_MAX     (12u << 20)        /* one segment larger than this is refused */

typedef struct { u8 *data; u32 len; double t0, t1; u32 init, id; } seg_t;
typedef struct { u32 id; u8 *data; u32 len; } init_t;

typedef struct {
    bool used, webm;
    /* bytes not yet cut into a whole segment */
    u8 *acc; u32 acc_len, acc_cap;
    /* the segment being put together (MP4: styp/sidx/emsg + moof, waiting for its mdat) */
    u8 *part; u32 part_len, part_cap; bool part_moof;
    bool in_init;                      /* collecting an init segment */
    bool webm_in_segment;              /* past the Segment header */
    bool webm_unknown_cluster; u32 webm_cluster_at;
    /* timing, from the init segment */
    u32 timescale, def_dur;            /* MP4 */
    u64 tc_scale;                      /* WebM, ns per timecode tick */
    u64 webm_def_dur_ns;
    int w, h; bool video, audio;
    init_t inits[MSE_INITS]; u32 init_ids, cur_init;
    seg_t segs[MSE_SEGS]; int nseg; u32 seg_ids;
    size_t bytes;
    /* timing of the moof waiting for its mdat */
    double pend_t0, pend_t1;
} buf_t;

typedef struct { bool used; int nb; buf_t b[MSE_BUFS]; double duration; bool ended; } sess_t;

static sess_t *s_sess[MSE_SESS];
bool web_mse_log;                      /* a line per append (the host harness) */

static u64 lock(void) { return g_web.lock ? g_web.lock(g_web.ctx) : 0; }
static void unlock(u64 t) { if (g_web.unlock) g_web.unlock(g_web.ctx, t); }

static sess_t *sess(int s) { return (s >= 0 && s < MSE_SESS && s_sess[s] && s_sess[s]->used) ? s_sess[s] : NULL; }
static buf_t *buf(int s, int b) { sess_t *x = sess(s); return (x && b >= 0 && b < x->nb && x->b[b].used) ? &x->b[b] : NULL; }

static bool grow(u8 **p, u32 *cap, u32 need) {
    if (need <= *cap) return true;
    u32 nc = *cap ? *cap : 65536;
    while (nc < need) nc *= 2;
    u8 *n = (u8 *)realloc(*p, nc);
    if (!n) return false;
    *p = n; *cap = nc;
    return true;
}
static bool put(u8 **p, u32 *len, u32 *cap, const u8 *d, u32 n) {
    if (!grow(p, cap, *len + n)) return false;
    memcpy(*p + *len, d, n); *len += n;
    return true;
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 be64(const u8 *p) { return (u64)be32(p) << 32 | be32(p + 4); }

static void buf_clear(buf_t *x) {
    free(x->acc); free(x->part);
    for (int i = 0; i < MSE_INITS; i++) free(x->inits[i].data);
    for (int i = 0; i < x->nseg; i++) free(x->segs[i].data);
    memset(x, 0, sizeof *x);
}

/* ---- sessions ---- */

int web_mse_create(void) {
    sess_t *n = (sess_t *)calloc(1, sizeof *n);
    if (!n) return -1;
    n->used = true;
    u64 f = lock();
    for (int i = 0; i < MSE_SESS; i++) if (!s_sess[i]) { s_sess[i] = n; unlock(f); return i; }
    unlock(f);
    free(n);
    return -1;
}

void web_mse_free(int s) {
    u64 f = lock();
    sess_t *x = (s >= 0 && s < MSE_SESS) ? s_sess[s] : NULL;
    if (x) s_sess[s] = NULL;
    unlock(f);
    if (!x) return;
    for (int i = 0; i < x->nb; i++) buf_clear(&x->b[i]);
    free(x);
}

int web_mse_add(int s, const char *mime) {
    if (!mime) return -1;
    bool webm = w_istr(mime, strlen(mime), "webm") != NULL;
    if (!webm && !w_istr(mime, strlen(mime), "mp4")) return -1;
    u64 f = lock();
    sess_t *x = sess(s);
    int r = -1;
    if (x && x->nb < MSE_BUFS) {
        r = x->nb++;
        memset(&x->b[r], 0, sizeof x->b[r]);
        x->b[r].used = true; x->b[r].webm = webm;
        x->b[r].tc_scale = 1000000;
        x->b[r].timescale = 1000;
    }
    unlock(f);
    return r;
}

void web_mse_set_duration(int s, double d) { u64 f = lock(); sess_t *x = sess(s); if (x) x->duration = d; unlock(f); }
void web_mse_set_ended(int s, bool e) { u64 f = lock(); sess_t *x = sess(s); if (x) x->ended = e; unlock(f); }
double web_mse_duration(int s) { u64 f = lock(); sess_t *x = sess(s); double d = x ? x->duration : 0; unlock(f); return d; }
bool web_mse_ended(int s) { u64 f = lock(); sess_t *x = sess(s); bool e = x && x->ended; unlock(f); return e; }
int web_mse_buffers(int s) { u64 f = lock(); sess_t *x = sess(s); int n = x ? x->nb : 0; unlock(f); return n; }

bool web_mse_info(int s, int b, int *w, int *h, bool *video, bool *audio) {
    u64 f = lock();
    buf_t *x = buf(s, b);
    bool has = x && x->cur_init;
    if (x) { *w = x->w; *h = x->h; *video = x->video; *audio = x->audio; }
    unlock(f);
    return has;
}

/* ---- segments, kept in time order ---- */

static void seg_drop(buf_t *x, int i) {
    x->bytes -= x->segs[i].len;
    free(x->segs[i].data);
    memmove(&x->segs[i], &x->segs[i + 1], (size_t)(x->nseg - i - 1) * sizeof(seg_t));
    x->nseg--;
}

/* Under the lock: a whole segment in, replacing what it overlaps. */
static bool seg_add(buf_t *x, u8 *data, u32 len, double t0, double t1) {
    if (t1 < t0) t1 = t0;
    for (int i = 0; i < x->nseg; i++) {
        seg_t *g = &x->segs[i];
        if (g->t0 < t1 - 0.02 && g->t1 > t0 + 0.02) { seg_drop(x, i); i--; }
    }
    if (x->nseg >= MSE_SEGS) seg_drop(x, 0);
    int at = x->nseg;
    while (at > 0 && x->segs[at - 1].t0 > t0) at--;
    memmove(&x->segs[at + 1], &x->segs[at], (size_t)(x->nseg - at) * sizeof(seg_t));
    x->segs[at] = (seg_t){ data, len, t0, t1, x->cur_init, ++x->seg_ids };
    x->nseg++;
    x->bytes += len;
    return true;
}

static void init_add(buf_t *x, u8 *data, u32 len) {
    /* the same init again (a quality switch back, or the player re-sending it) keeps its id */
    for (int i = 0; i < MSE_INITS; i++)
        if (x->inits[i].data && x->inits[i].len == len && !memcmp(x->inits[i].data, data, len)) {
            x->cur_init = x->inits[i].id; free(data); return;
        }
    int slot = 0;
    for (int i = 0; i < MSE_INITS; i++) {
        if (!x->inits[i].data) { slot = i; break; }
        if (x->inits[i].id < x->inits[slot].id) slot = i;
    }
    /* an init still used by a kept segment is not the oldest to drop, unless all are */
    free(x->inits[slot].data);
    x->inits[slot] = (init_t){ ++x->init_ids, data, len };
    x->cur_init = x->init_ids;
}

/* ---- MP4 ---- */

/* Find a child box inside [p, end) of the given type. */
static const u8 *box_find(const u8 *p, const u8 *end, const char *type, u32 *size) {
    while (end - p >= 8) {
        u64 sz = be32(p); u32 hl = 8;
        if (sz == 1 && end - p >= 16) { sz = be64(p + 8); hl = 16; }
        else if (sz == 0) sz = (u64)(end - p);
        if (sz < hl || sz > (u64)(end - p)) return NULL;
        if (!memcmp(p + 4, type, 4)) { *size = (u32)sz; return p; }
        p += sz;
    }
    return NULL;
}

static void mp4_parse_moov(buf_t *x, const u8 *moov, u32 len) {
    const u8 *end = moov + len, *p = moov + 8;
    u32 sz;
    const u8 *mvex = box_find(p, end, "mvex", &sz);
    if (mvex) { const u8 *trex = box_find(mvex + 8, mvex + sz, "trex", &sz); if (trex && sz >= 32) x->def_dur = be32(trex + 20); }
    for (const u8 *q = p; ; ) {
        u32 tsz;
        const u8 *trak = box_find(q, end, "trak", &tsz);
        if (!trak) break;
        q = trak + tsz;
        const u8 *te = trak + tsz, *mdia = box_find(trak + 8, te, "mdia", &sz);
        if (!mdia) continue;
        const u8 *me = mdia + sz;
        const u8 *hdlr = box_find(mdia + 8, me, "hdlr", &sz);
        bool vide = hdlr && sz >= 20 && !memcmp(hdlr + 16, "vide", 4);
        bool soun = hdlr && sz >= 20 && !memcmp(hdlr + 16, "soun", 4);
        const u8 *mdhd = box_find(mdia + 8, me, "mdhd", &sz);
        if (mdhd && sz >= 24) x->timescale = be32(mdhd + (mdhd[8] == 1 ? 28 : 20));
        if (vide) {
            x->video = true;
            const u8 *tkhd = box_find(trak + 8, te, "tkhd", &sz);
            if (tkhd && sz >= 92) { u32 o = sz - 8; x->w = (int)(be32(tkhd + o) >> 16); x->h = (int)(be32(tkhd + o + 4) >> 16); }
        }
        if (soun) x->audio = true;
    }
    if (!x->timescale) x->timescale = 1000;
}

/* moof: start and end, in seconds. */
static bool mp4_time_moof(buf_t *x, const u8 *moof, u32 len, double *t0, double *t1) {
    const u8 *end = moof + len;
    u32 sz;
    const u8 *traf = box_find(moof + 8, end, "traf", &sz);
    if (!traf) return false;
    const u8 *te = traf + sz;
    u64 base = 0; u32 dflt = x->def_dur;
    const u8 *tfhd = box_find(traf + 8, te, "tfhd", &sz);
    if (tfhd && sz >= 16) {
        u32 fl = be32(tfhd + 8) & 0xFFFFFF, o = 16;
        if (fl & 1) o += 8;
        if (fl & 2) o += 4;
        if ((fl & 8) && o + 4 <= sz) dflt = be32(tfhd + o);
    }
    const u8 *tfdt = box_find(traf + 8, te, "tfdt", &sz);
    if (tfdt && sz >= 16) base = tfdt[8] == 1 && sz >= 20 ? be64(tfdt + 12) : be32(tfdt + 12);
    u64 total = 0;
    for (const u8 *q = traf + 8; ; ) {
        const u8 *trun = box_find(q, te, "trun", &sz);
        if (!trun) break;
        q = trun + sz;
        if (sz < 16) continue;
        u32 fl = be32(trun + 8) & 0xFFFFFF, n = be32(trun + 12), o = 16;
        if (fl & 1) o += 4;
        if (fl & 4) o += 4;
        u32 per = ((fl & 0x100) ? 4 : 0) + ((fl & 0x200) ? 4 : 0) + ((fl & 0x400) ? 4 : 0) + ((fl & 0x800) ? 4 : 0);
        for (u32 i = 0; i < n && o + per <= sz; i++, o += per) total += (fl & 0x100) ? be32(trun + o) : dflt;
    }
    double ts = x->timescale ? (double)x->timescale : 1000.0;
    *t0 = (double)base / ts; *t1 = (double)(base + total) / ts;
    return true;
}

/* Cut whole MP4 boxes off the front of acc. false: bad data. */
static bool mp4_feed(buf_t *x) {
    u32 at = 0;
    bool ok = true;
    while (x->acc_len - at >= 8) {
        const u8 *p = x->acc + at;
        u64 sz = be32(p); u32 hl = 8;
        if (sz == 1) { if (x->acc_len - at < 16) break; sz = be64(p + 8); hl = 16; }
        if (sz < hl || sz > ACC_MAX) { ok = false; break; }
        if (sz > x->acc_len - at) break;                 /* wait for the rest */
        u32 n = (u32)sz;
        if (!memcmp(p + 4, "ftyp", 4)) { x->in_init = true; x->part_len = 0; x->part_moof = false; if (!put(&x->part, &x->part_len, &x->part_cap, p, n)) ok = false; }
        else if (!memcmp(p + 4, "moov", 4)) {
            if (!x->in_init) x->part_len = 0;
            if (!put(&x->part, &x->part_len, &x->part_cap, p, n)) ok = false;
            else {
                mp4_parse_moov(x, p, n);
                u8 *d = (u8 *)malloc(x->part_len);
                if (d) { memcpy(d, x->part, x->part_len); u64 f = lock(); init_add(x, d, x->part_len); unlock(f); }
                x->part_len = 0; x->in_init = false;
            }
        } else if (!memcmp(p + 4, "moof", 4)) {
            if (x->part_moof) x->part_len = 0;           /* a moof without its mdat: drop it */
            double t0 = 0, t1 = 0;
            if (mp4_time_moof(x, p, n, &t0, &t1)) { x->pend_t0 = t0; x->pend_t1 = t1; }
            if (!put(&x->part, &x->part_len, &x->part_cap, p, n)) ok = false;
            x->part_moof = true;
        } else if (!memcmp(p + 4, "mdat", 4)) {
            if (x->part_moof && x->cur_init && put(&x->part, &x->part_len, &x->part_cap, p, n)) {
                u8 *d = (u8 *)malloc(x->part_len);
                if (d) {
                    memcpy(d, x->part, x->part_len);
                    u64 f = lock(); seg_add(x, d, x->part_len, x->pend_t0, x->pend_t1); unlock(f);
                }
            }
            x->part_len = 0; x->part_moof = false;
        } else if (!memcmp(p + 4, "styp", 4) || !memcmp(p + 4, "sidx", 4) || !memcmp(p + 4, "emsg", 4) || !memcmp(p + 4, "prft", 4)) {
            if (!x->in_init && !x->part_moof) { if (!put(&x->part, &x->part_len, &x->part_cap, p, n)) ok = false; }
        }                                                /* free, skip, ...: dropped */
        at += n;
        if (!ok) break;
    }
    if (at) { memmove(x->acc, x->acc + at, x->acc_len - at); x->acc_len -= at; }
    return ok;
}

/* ---- WebM ---- */

/* An EBML variable-length number at p (max bytes left). Returns its length, 0 if incomplete, -1 bad. */
static int vint(const u8 *p, u32 left, u64 *v, bool keep_marker, bool *unknown) {
    if (!left) return 0;
    int l = 1; u8 m = 0x80;
    while (l <= 8 && !(p[0] & m)) { l++; m >>= 1; }
    if (l > 8) return -1;
    if ((u32)l > left) return 0;
    u64 r = keep_marker ? p[0] : (p[0] & (m - 1));
    bool all = (p[0] & (m - 1)) == (m - 1);
    for (int i = 1; i < l; i++) { r = r << 8 | p[i]; if (p[i] != 0xFF) all = false; }
    *v = r;
    if (unknown) *unknown = all;
    return l;
}

static u64 ebml_uint(const u8 *p, u64 n) { u64 r = 0; for (u64 i = 0; i < n && i < 8; i++) r = r << 8 | p[i]; return r; }
static double ebml_float(const u8 *p, u64 n) {
    if (n == 4) { u32 u = be32(p); float f; memcpy(&f, &u, 4); return f; }
    if (n == 8) { u64 u = be64(p); double d; memcpy(&d, &u, 8); return d; }
    return 0;
}

/* Walk Info and Tracks for timing and the picture size. */
static void webm_parse_level1(buf_t *x, u32 id, const u8 *p, u64 n) {
    const u8 *end = p + n;
    while (p < end) {
        u64 cid, cn; bool unk;
        int a = vint(p, (u32)(end - p), &cid, true, NULL); if (a <= 0) return;
        int b = vint(p + a, (u32)(end - p - a), &cn, false, &unk); if (b <= 0) return;
        const u8 *d = p + a + b;
        if (unk || cn > (u64)(end - d)) return;
        if (id == 0x1549A966 && cid == 0x2AD7B1) x->tc_scale = ebml_uint(d, cn);
        else if (id == 0x1654AE6B && cid == 0xAE) webm_parse_level1(x, 0xAE, d, cn);
        else if (id == 0xAE) {
            if (cid == 0x83) { u64 t = ebml_uint(d, cn); if (t == 1) x->video = true; if (t == 2) x->audio = true; }
            else if (cid == 0x23E383) x->webm_def_dur_ns = ebml_uint(d, cn);
            else if (cid == 0xE0) webm_parse_level1(x, 0xE0, d, cn);
        } else if (id == 0xE0) {
            if (cid == 0xB0) x->w = (int)ebml_uint(d, cn);
            else if (cid == 0xBA) x->h = (int)ebml_uint(d, cn);
        }
        (void)ebml_float;
        p = d + cn;
    }
}

/* A cluster's children [p, end): its start and end in seconds. */
static void webm_time_cluster(buf_t *x, const u8 *p, const u8 *end, double *t0, double *t1) {
    u64 tc = 0; i64 lo = INT64_MAX, hi = INT64_MIN, last_dur = 0, prev = INT64_MIN, gap = 0;
    while (p < end) {
        u64 cid, cn; bool unk;
        int a = vint(p, (u32)(end - p), &cid, true, NULL); if (a <= 0) break;
        int b = vint(p + a, (u32)(end - p - a), &cn, false, &unk); if (b <= 0) break;
        const u8 *d = p + a + b;
        if (unk || cn > (u64)(end - d)) break;
        if (cid == 0xE7) tc = ebml_uint(d, cn);
        else if (cid == 0xA3 || cid == 0xA0) {
            const u8 *blk = d; u64 bn = cn, dur = 0;
            if (cid == 0xA0) {                           /* BlockGroup: its Block and BlockDuration */
                blk = NULL;
                for (const u8 *q = d; q < d + cn; ) {
                    u64 gid, gn; bool gu;
                    int ga = vint(q, (u32)(d + cn - q), &gid, true, NULL); if (ga <= 0) break;
                    int gb = vint(q + ga, (u32)(d + cn - q - ga), &gn, false, &gu); if (gb <= 0) break;
                    if (gid == 0xA1) { blk = q + ga + gb; bn = gn; }
                    else if (gid == 0x9B) dur = ebml_uint(q + ga + gb, gn);
                    q += ga + gb + gn;
                }
            }
            if (blk && bn >= 4) {
                u64 track; int tl = vint(blk, (u32)bn, &track, false, NULL);
                if (tl > 0 && (u64)tl + 2 <= bn) {
                    i16 rel = (i16)((blk[tl] << 8) | blk[tl + 1]);
                    i64 t = (i64)tc + rel;
                    if (t < lo) lo = t;
                    if (t >= hi) { hi = t; last_dur = (i64)dur; }
                    if (prev != INT64_MIN && t > prev) gap = t - prev;
                    prev = t;
                }
            }
        }
        p = d + cn;
    }
    if (lo == INT64_MAX) { lo = hi = (i64)tc; }
    double sc = (double)(x->tc_scale ? x->tc_scale : 1000000) / 1e9;
    double tail = last_dur ? (double)last_dur * sc : x->webm_def_dur_ns ? (double)x->webm_def_dur_ns / 1e9 : (double)gap * sc;
    *t0 = (double)lo * sc; *t1 = (double)hi * sc + tail;
}

static bool webm_level1_known(u64 id) {
    return id == 0x1F43B675 || id == 0x1549A966 || id == 0x1654AE6B || id == 0x1C53BB6B || id == 0x114D9B74 ||
           id == 0x1254C367 || id == 0x1043A770 || id == 0x1941A469 || id == 0xEC || id == 0x1A45DFA3 || id == 0x18538067;
}

static void webm_commit_cluster(buf_t *x, const u8 *p, u32 n, u32 hdr) {
    double t0, t1;
    webm_time_cluster(x, p + hdr, p + n, &t0, &t1);
    u8 *d = (u8 *)malloc(n);
    if (!d) return;
    memcpy(d, p, n);
    u64 f = lock(); seg_add(x, d, n, t0, t1); unlock(f);
}

static void webm_end_init(buf_t *x) {
    if (!x->in_init) return;
    x->in_init = false;
    u8 *d = (u8 *)malloc(x->part_len);
    if (d) { memcpy(d, x->part, x->part_len); u64 f = lock(); init_add(x, d, x->part_len); unlock(f); }
    x->part_len = 0;
}

static bool webm_feed(buf_t *x) {
    u32 at = 0;
    bool ok = true;
    while (x->acc_len > at) {
        const u8 *p = x->acc + at;
        u32 left = x->acc_len - at;
        if (x->webm_unknown_cluster) {
            /* a Cluster of unknown size: it ends where the next level-1 element starts */
            u32 q = x->webm_cluster_at;
            bool done = false;
            while (q < left) {
                u64 cid, cn; bool unk;
                int a = vint(p + q, left - q, &cid, true, NULL); if (a == 0) break; if (a < 0) { ok = false; break; }
                if (cid == 0x1F43B675 || cid == 0x1C53BB6B || cid == 0x1A45DFA3) { done = true; break; }
                int b = vint(p + q + a, left - q - a, &cn, false, &unk); if (b == 0) break; if (b < 0 || unk) { ok = false; break; }
                if (cn > left - q - a - b) break;
                q += (u32)(a + b + cn);
            }
            x->webm_cluster_at = q;
            if (!ok || !done) break;
            u64 cid0; int a0 = vint(p, left, &cid0, true, NULL); u64 cn0; int b0 = vint(p + a0, left - a0, &cn0, false, NULL);
            webm_commit_cluster(x, p, q, (u32)(a0 + b0));
            x->webm_unknown_cluster = false; x->webm_cluster_at = 0;
            at += q;
            continue;
        }
        u64 id, n; bool unk;
        int a = vint(p, left, &id, true, NULL); if (a == 0) break; if (a < 0) { ok = false; break; }
        int b = vint(p + a, left - a, &n, false, &unk); if (b == 0) break; if (b < 0) { ok = false; break; }
        u32 hdr = (u32)(a + b);
        if (!webm_level1_known(id) && !x->webm_in_segment) { ok = false; break; }
        if (id == 0x18538067) {                          /* Segment: enter it, keep its header in the init */
            x->webm_in_segment = true;
            if (x->in_init && !put(&x->part, &x->part_len, &x->part_cap, p, hdr)) ok = false;
            at += hdr;
            continue;
        }
        if (id == 0x1F43B675) {                          /* Cluster */
            webm_end_init(x);
            if (unk) { x->webm_unknown_cluster = true; x->webm_cluster_at = hdr; continue; }
            if (n > ACC_MAX) { ok = false; break; }
            if (hdr + n > left) break;
            if (x->cur_init) webm_commit_cluster(x, p, (u32)(hdr + n), hdr);
            at += (u32)(hdr + n);
            continue;
        }
        if (unk || n > ACC_MAX) { ok = false; break; }
        if (hdr + n > left) break;
        u32 whole = (u32)(hdr + n);
        if (id == 0x1A45DFA3) { x->in_init = true; x->part_len = 0; x->webm_in_segment = false; x->video = x->audio = false; }
        if (id == 0x1549A966 || id == 0x1654AE6B) webm_parse_level1(x, (u32)id, p + hdr, n);
        if (x->in_init && id != 0x1C53BB6B && !put(&x->part, &x->part_len, &x->part_cap, p, whole)) ok = false;   /* Cues stay out */
        at += whole;
        if (!ok) break;
    }
    if (at) { memmove(x->acc, x->acc + at, x->acc_len - at); x->acc_len -= at; }
    return ok;
}

/* ---- appending ---- */

static void evict(buf_t *x, double play_pos, size_t quota) {
    u64 f = lock();
    while (x->bytes > quota && x->nseg && x->segs[0].t1 < play_pos - 3) seg_drop(x, 0);
    unlock(f);
}

int web_mse_append(int s, int b, const unsigned char *data, size_t len, double play_pos) {
    u64 f = lock();
    buf_t *x = buf(s, b);
    unlock(f);
    if (!x) return -1;
    /* only the script task appends and removes, so x stays put while unlocked */
    size_t quota = x->video ? VIDEO_QUOTA : AUDIO_QUOTA;
    if (x->bytes + len > quota) evict(x, play_pos, quota - (len < quota / 2 ? len : quota / 2));
    if (x->bytes + len > quota + (quota >> 3)) return -2;
    if (len > ACC_MAX || !put(&x->acc, &x->acc_len, &x->acc_cap, data, (u32)len)) return -2;
    bool ok = x->webm ? webm_feed(x) : mp4_feed(x);
    if (web_mse_log) {
        double r[8]; int n = web_mse_buffered(s, b, r, 4);
        web_log("mse: session %d buffer %d (%s%s%s) +%u bytes%s, %d segments, buffered %.2f-%.2f%s", s, b, x->webm ? "webm" : "mp4",
                x->video ? " video" : "", x->audio ? " audio" : "", (unsigned)len, ok ? "" : " REFUSED", x->nseg, n ? r[0] : 0.0, n ? r[2 * n - 1] : 0.0, n > 1 ? " (gaps)" : "");
    }
    if (!ok) { x->acc_len = 0; x->part_len = 0; x->part_moof = false; return -1; }
    return 0;
}

void web_mse_abort(int s, int b) {
    u64 f = lock();
    buf_t *x = buf(s, b);
    if (x) { x->acc_len = 0; x->part_len = 0; x->part_moof = false; x->in_init = false; x->webm_unknown_cluster = false; x->webm_cluster_at = 0; }
    unlock(f);
}

void web_mse_remove(int s, int b, double start, double end) {
    u64 f = lock();
    buf_t *x = buf(s, b);
    if (x) for (int i = 0; i < x->nseg; i++) {
        seg_t *g = &x->segs[i];
        /* whole segments go; one that straddles an edge stays (the page asked for a range, not the frames in it) */
        if (g->t0 >= start - 0.001 && g->t1 <= end + 0.05) { seg_drop(x, i); i--; }
    }
    unlock(f);
}

int web_mse_buffered(int s, int b, double *r, int max) {
    u64 f = lock();
    buf_t *x = buf(s, b);
    int n = 0;
    if (x) for (int i = 0; i < x->nseg; i++) {
        double t0 = x->segs[i].t0, t1 = x->segs[i].t1;
        if (n && t0 <= r[2 * n - 1] + 0.12) { if (t1 > r[2 * n - 1]) r[2 * n - 1] = t1; continue; }
        if (n >= max) break;
        r[2 * n] = t0; r[2 * n + 1] = t1; n++;
    }
    unlock(f);
    return n;
}

/* ---- reading (the player) ---- */

void web_mse_cursor_at(web_mse_cursor_t *c, double t) { memset(c, 0, sizeof *c); c->target = t; }

static int seg_index(buf_t *x, u32 id) { for (int i = 0; i < x->nseg; i++) if (x->segs[i].id == id) return i; return -1; }
static init_t *init_by(buf_t *x, u32 id) { for (int i = 0; i < MSE_INITS; i++) if (x->inits[i].data && x->inits[i].id == id) return &x->inits[i]; return NULL; }

int web_mse_read(int s, int b, web_mse_cursor_t *c, unsigned char *dst, int cap) {
    u64 f = lock();
    sess_t *ss = sess(s);
    buf_t *x = buf(s, b);
    int r = 0;
    if (!x) { unlock(f); return -1; }
    if (!c->started) {
        int i = 0;
        while (i < x->nseg && x->segs[i].t1 <= c->target + 0.001) i++;
        if (i < x->nseg && x->segs[i].t0 <= c->target + 2.0) {
            c->started = true; c->in_init = true; c->off = 0;
            c->init = x->segs[i].init; c->seg = x->segs[i].id; c->last_t1 = x->segs[i].t0;
        } else { r = (ss->ended && i >= x->nseg) ? -1 : 0; unlock(f); return r; }
    }
    if (c->in_init) {
        init_t *in = init_by(x, c->init);
        if (!in) { unlock(f); return -1; }
        u32 n = in->len - c->off;
        if (n > (u32)cap) n = (u32)cap;
        memcpy(dst, in->data + c->off, n);
        c->off += n;
        if (c->off >= in->len) { c->in_init = false; c->off = 0; }
        unlock(f);
        return (int)n;
    }
    int i = seg_index(x, c->seg);
    if (i < 0) {                                         /* removed under us: carry on from where it ended */
        int k = 0;
        while (k < x->nseg && x->segs[k].t0 < c->last_t1 - 0.05) k++;
        if (k >= x->nseg || x->segs[k].t0 > c->last_t1 + 1.0) { r = ss->ended && k >= x->nseg ? -1 : 0; unlock(f); return r; }
        if (x->segs[k].init != c->init) { c->target = x->segs[k].t0 + 0.001; c->started = false; unlock(f); return -2; }
        i = k; c->seg = x->segs[k].id; c->off = 0;
    }
    seg_t *g = &x->segs[i];
    if (c->off >= g->len) {                              /* this one is done: the next in time */
        c->last_t1 = g->t1;
        int k = i + 1;
        if (k >= x->nseg || x->segs[k].t0 > g->t1 + 1.0) { r = ss->ended && k >= x->nseg ? -1 : 0; unlock(f); return r; }
        if (x->segs[k].init != c->init) { c->target = x->segs[k].t0 + 0.001; c->started = false; unlock(f); return -2; }
        g = &x->segs[k]; c->seg = g->id; c->off = 0;
    }
    u32 n = g->len - c->off;
    if (n > (u32)cap) n = (u32)cap;
    memcpy(dst, g->data + c->off, n);
    c->off += n;
    unlock(f);
    return (int)n;
}
