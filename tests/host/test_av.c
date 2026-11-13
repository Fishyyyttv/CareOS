/* tests/host/test_av.c -- apps/av_play.c on the host, under AddressSanitizer.
 *   test_av <file> [seconds] [--range] [--seek ms] [--size WxH]
 * Plays the file through the real player code: the decoder in one thread (the
 * "player task"), pieces fetched in another (--range: like a server that
 * streams; otherwise the file is handed over whole), and this thread as the
 * GUI, taking pictures by the clock. The sound goes nowhere but is drained in
 * real time. Prints what played and a checksum of the 20th picture. */
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include "av_host.h"
#include "../../apps/media_int.h"

volatile bool mp_stop, mp_pause, mp_req, mp_muted;
volatile i32 mp_seek_ms = -1;
media_status_t mp_st;
int mp_task = 1;
void mp_set_error(const char *msg, const char *title) {
    snprintf(mp_st.error, sizeof mp_st.error, "%s: %s", title, msg);
    mp_st.active = false; mp_st.loading = false;
    fprintf(stderr, "[media] %s\n", mp_st.error);
}
void media_title_from_url(const char *url, char *out, u32 cap) { snprintf(out, cap, "%s", url); }

static struct timespec t0;
u32 timer_ms(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (u32)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
}
void timer_wait(u32 ms) { usleep(ms * 1000); }
static void *thr(void *fn) { ((void (*)(void))fn)(); return NULL; }
int task_create(const char *name, void (*fn)(void)) {
    (void)name; pthread_t t; pthread_create(&t, NULL, thr, (void *)fn); pthread_detach(t); return 7;
}
void task_wake(int idx) { (void)idx; }

/* sound: a 64 KB ring drained at the stream's rate */
static u32 s_rate, s_bpf; static u64 s_written, s_start_ms; static bool s_open;
#define RING 65536u
static u64 drained_bytes(void) { return s_open ? (u64)(timer_ms() - s_start_ms) * s_rate / 1000 * s_bpf : 0; }
static u32 queued(void) { u64 d = drained_bytes(); return s_written > d ? (u32)(s_written - d) : 0; }
bool audio_available(void) { return true; }
int audio_stream_open(const char *n, u32 rate, u8 ch, u8 bits, u8 kind, int tid) {
    (void)n; (void)bits; (void)kind; (void)tid;
    s_rate = rate; s_bpf = ch * 2u; s_written = 0; s_start_ms = timer_ms(); s_open = true; return 0;
}
int audio_stream_write_all(u32 id, const void *pcm, u32 len, u32 to) {
    (void)id; (void)to;
    volatile const u8 *p = pcm; u8 x = 0;
    for (u32 i = 0; i < len; i += 97) x ^= p[i];                  /* ASan: the whole buffer is readable */
    (void)x; if (len) x ^= p[len - 1];
    while (queued() + len > RING) usleep(1000);
    if (!queued()) { s_written = drained_bytes(); }               /* ran dry: restart the count from now */
    s_written += len;
    return (int)len;
}
u32 audio_stream_free_bytes(u32 id) { (void)id; return RING - queued(); }
bool audio_stream_drained(u32 id) { (void)id; return queued() == 0; }
int audio_stream_close(u32 id, bool d) { (void)id; (void)d; s_open = false; return 0; }
void audio_stream_stop(u32 id) { (void)id; s_written = drained_bytes(); }
int audio_stream_set_muted(u32 id, bool m) { (void)id; (void)m; return 0; }

/* the network: ranges of a local file */
static u8 *s_file; static u32 s_flen; static bool s_ranges;
unsigned char *browser_fetch_range(const char *url, u32 start, u32 want, u32 cap, size_t *len, u32 *total,
                                   bool *whole, char *final_url, size_t final_cap) {
    (void)url;
    if (final_url && final_cap) final_url[0] = 0;
    usleep(20000);                                                /* a little network time */
    *total = s_flen; *whole = !s_ranges;
    u32 from = s_ranges ? start : 0, n = s_ranges ? want : s_flen;
    if (from >= s_flen) { *len = 0; return NULL; }
    if (from + n > s_flen) n = s_flen - from;
    if (n > cap) n = cap;
    u8 *d = malloc(n + 1); memcpy(d, s_file + from, n); *len = n;
    return d;
}
unsigned char *browser_fetch_get(const char *url, u32 cap, size_t *len) {
    (void)url; (void)cap;
    u8 *d = malloc(s_flen); memcpy(d, s_file, s_flen); *len = s_flen; return d;
}

static void *player(void *arg) {
    const char *file = arg;
    if (s_ranges) av_play_url(file, "test");
    else { av_play_mem(s_file, s_flen, "test"); }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    double secs = 4; int seek = -1, tw = 640, th = 360;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--range")) s_ranges = true;
        else if (!strcmp(argv[i], "--seek") && i + 1 < argc) seek = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &tw, &th);
        else secs = atof(argv[i]);
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("no file\n"); return 1; }
    fseek(f, 0, SEEK_END); s_flen = (u32)ftell(f); fseek(f, 0, SEEK_SET);
    s_file = malloc(s_flen); if (fread(s_file, 1, s_flen, f) != s_flen) return 1; fclose(f);
    media_video_target(tw, th);
    pthread_t pt; pthread_create(&pt, NULL, player, argv[1]);
    u32 shown = 0, fw = 0, fh = 0; u64 sum20 = 0; bool started = false, seeked = false;
    u32 end_ms = (u32)(secs * 1000);
    while (timer_ms() < end_ms + 3000) {
        usleep(8000);
        if (mp_st.active) started = true;
        if (started && !mp_st.active && !mp_st.loading) break;
        if (timer_ms() > end_ms) { mp_stop = true; }
        if (seek >= 0 && !seeked && timer_ms() > 1500 && mp_st.active) { mp_seek_ms = seek; seeked = true; }
        if (media_video_due()) {
            const u32 *px = media_video_frame(&fw, &fh);
            if (px) {
                shown++;
                volatile u32 acc = 0;
                for (u32 i = 0; i < fw * fh; i++) acc += px[i];   /* ASan: whole picture readable */
                if (shown == 20) {
                    sum20 = acc;
                    const char *dp = getenv("AV_DUMP");
                    FILE *o = dp ? fopen(dp, "wb") : NULL;
                    if (o) { fprintf(o, "P6 %u %u 255\n", fw, fh); for (u32 i = 0; i < fw * fh; i++) { u8 c[3] = { (u8)(px[i] >> 16), (u8)(px[i] >> 8), (u8)px[i] }; fwrite(c, 1, 3, o); } fclose(o); }
                }
            }
        }
    }
    mp_stop = true;
    pthread_join(pt, NULL);
    printf("%s: %s, pictures shown %u (%ux%u), position %u ms of %u, video %d, picture 20 sum %llx%s\n",
           argv[1], mp_st.error[0] ? mp_st.error : "ok", shown, fw, fh, mp_st.pos_ms, mp_st.len_ms, mp_st.video,
           (unsigned long long)sum20, seeked ? " (seeked)" : "");
    return mp_st.error[0] ? 1 : 0;
}
