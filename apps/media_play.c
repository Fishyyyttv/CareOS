/* apps/media_play.c -- the one media player behind the browser.
 *
 * A kernel task takes a request (a file in memory, a URL to fetch whole, or a
 * video URL to stream) and plays it. WAV, FLAC and MP3 are decoded here with
 * apps/audio_dec.c and fed to the mixer a little ahead of the speakers, so
 * pausing or stopping is heard at once; everything else (video, AAC, Opus,
 * Vorbis) goes to apps/av_play.c, which streams through FFmpeg. One thing
 * plays at a time: a new request replaces the old one. The GUI only reads
 * media_status() and, for video, media_video_frame(). */
#include "apps_common.h"
#include "audio_dec.h"
#include "media_int.h"
#include "browser_fetch.h"
#include "../include/audio_mixer.h"

#define MP_URL_MAX   1024
#define MP_FETCH_MAX (48u << 20)        /* a long FLAC album track fits */
#define MP_CHUNK     1024               /* frames per write */
#define MP_AHEAD_MS  250                /* how far ahead of the speakers to stay */

int mp_task = -1;
volatile bool mp_stop, mp_pause, mp_req, mp_muted;
volatile i32 mp_seek_ms = -1;
media_status_t mp_st;

static volatile bool s_wake;
/* the request (GUI -> task) */
static u8 *s_req_data; static u32 s_req_len;
static char s_req_url[MP_URL_MAX], s_req_title[96];
static bool s_req_video, s_req_muted;
static int s_req_mse = -1; static u32 s_req_start;
static u32 s_req_token, s_next_token = 1;

void mp_set_error(const char *msg, const char *title) {
    u64 f = mp_irq_off();
    if (title && title[0]) ksprintf(mp_st.error, "%s: %s", title, msg);
    else kstrncpy(mp_st.error, msg, sizeof mp_st.error - 1);
    mp_st.error[sizeof mp_st.error - 1] = '\0';
    mp_st.error_ms = timer_ms();
    mp_st.active = false; mp_st.loading = false; mp_st.video = false;
    mp_irq_on(f);
    serial_write("[media] "); serial_write(mp_st.error); serial_write("\n");
}

void media_title_from_url(const char *url, char *out, u32 cap) {
    const char *e = url;
    while (*e && *e != '?' && *e != '#') e++;
    const char *s = e;
    while (s > url && s[-1] != '/') s--;
    u32 n = 0;
    for (const char *c = s; c < e && n + 1 < cap; c++) {
        if (c[0] == '%' && c[1] == '2' && c[2] == '0') { out[n++] = ' '; c += 2; continue; }
        out[n++] = (*c == '_') ? ' ' : *c;
    }
    out[n] = '\0';
    if (!n) kstrncpy(out, "Audio", cap - 1);
}

static void play_one(u8 *data, u32 len, const char *title) {
    adec_t *a = (adec_t *)kmalloc(sizeof(adec_t));
    i16 *pcm = (i16 *)kmalloc(MP_CHUNK * 2 * sizeof(i16));
    const char *why = "out of memory";
    if (!a || !pcm || !adec_open(a, data, len, &why)) {
        if (a) kfree(a);
        if (pcm) kfree(pcm);
        /* Ogg, AAC, MP4, WebM: FFmpeg reads these (not AIFF: no PCM decoders in that build) */
        if (!kstrncmp(why, "CareOS cannot play", 18) && kstrncmp(why, "CareOS cannot play AIFF", 23)) { av_play_mem(data, len, title); return; }
        mp_set_error(why, title);
        return;
    }
    if (!audio_available()) { mp_set_error("this computer has no sound device CareOS can use", title); adec_close(a); kfree(a); kfree(pcm); return; }
    int id = audio_stream_open(title, a->rate, (u8)a->out_ch, 16, AUDIO_KIND_MEDIA, mp_task);
    if (id < 0) { mp_set_error("the sound device is busy", title); adec_close(a); kfree(a); kfree(pcm); return; }
    if (mp_muted) audio_stream_set_muted((u32)id, true);
    u64 f = mp_irq_off();
    mp_st.active = true; mp_st.loading = false; mp_st.paused = false; mp_pause = false;
    mp_st.video = false; mp_st.seekable = false; mp_st.muted = mp_muted;
    kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
    mp_st.pos_s = 0; mp_st.len_s = a->total && a->rate ? (u32)(a->total / a->rate) : 0;
    mp_st.pos_ms = 0; mp_st.len_ms = a->total && a->rate ? (u32)(a->total * 1000 / a->rate) : 0;
    mp_irq_on(f);
    { char b[160]; ksprintf(b, "[media] playing %s: %u Hz, %u ch, %u s\n", title, a->rate, a->out_ch, mp_st.len_s); serial_write(b); }
    u32 ahead = a->rate * a->out_ch * 2 * MP_AHEAD_MS / 1000;      /* bytes of source audio to keep queued */
    u32 ring_bytes = audio_stream_free_bytes((u32)id);
    bool was_paused = false, finished = false;
    while (!mp_stop && !mp_req) {
        mp_seek_ms = -1;                                     /* not seekable */
        if (mp_muted != mp_st.muted) { mp_st.muted = mp_muted; audio_stream_set_muted((u32)id, mp_muted); }
        if (mp_pause) {
            if (!was_paused) { audio_stream_stop((u32)id); was_paused = true; mp_st.paused = true; serial_write("[media] paused\n"); }
            timer_wait(5);                                   /* paused: sleep, do not spin */
            continue;
        }
        if (was_paused) { was_paused = false; mp_st.paused = false; ring_bytes = audio_stream_free_bytes((u32)id); serial_write("[media] resumed\n"); }
        u32 room = audio_stream_free_bytes((u32)id);
        if (ring_bytes > room && ring_bytes - room > ahead) { timer_wait(5); continue; }   /* far enough ahead */
        u32 got = adec_read(a, pcm, MP_CHUNK);
        if (!got) { finished = true; break; }
        if (audio_stream_write_all((u32)id, pcm, got * a->out_ch * 2, 3000) <= 0) { mp_set_error("the sound device stopped", title); break; }
        mp_st.pos_s = a->rate ? (u32)(a->done / a->rate) : 0;
        mp_st.pos_ms = a->rate ? (u32)(a->done * 1000 / a->rate) : 0;
    }
    if (finished) {                                           /* let the tail play out unless something replaces it */
        while (!audio_stream_drained((u32)id) && !mp_stop && !mp_req) timer_wait(5);
    }
    serial_write(finished && !mp_stop && !mp_req ? "[media] finished\n" : mp_req ? "[media] replaced\n" : "[media] stopped\n");
    if (!finished || mp_stop || mp_req) audio_stream_stop((u32)id);
    audio_stream_close((u32)id, false);
    adec_close(a);
    kfree(a); kfree(pcm);
    f = mp_irq_off();
    mp_st.active = false; mp_st.paused = false;
    mp_irq_on(f);
}

static void worker(void) {
    for (;;) {
        task_block_unless(&s_wake);
        s_wake = false;
        if (!mp_req) continue;
        u64 f = mp_irq_off();
        u8 *data = s_req_data; u32 len = s_req_len;
        char url[MP_URL_MAX], title[96];
        kstrcpy(url, s_req_url); kstrcpy(title, s_req_title);
        bool video = s_req_video;
        int mse = s_req_mse; u32 start = s_req_start;
        mp_st.mse = mse; mp_st.ended = false;
        mp_muted = s_req_muted;
        mp_st.token = s_req_token;
        s_req_data = NULL; mp_req = false; mp_stop = false; mp_seek_ms = -1; mp_pause = false;
        mp_irq_on(f);
        if (mse >= 0) {
            mp_st.loading = true; mp_st.active = false;
            kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
            av_play_mse(mse, title, start);
            mp_st.loading = false;
        } else if (video && url[0]) {
            mp_st.loading = true; mp_st.active = false;
            kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
            av_play_url(url, title);
            mp_st.loading = false;
        } else {
            if (!data && url[0]) {
                mp_st.loading = true; mp_st.active = false;
                kstrncpy(mp_st.title, title, sizeof mp_st.title - 1);
                size_t n = 0;
                data = browser_fetch_get(url, MP_FETCH_MAX, &n);
                len = (u32)n;
                mp_st.loading = false;
                if (!data || !len) { if (data) kfree(data); mp_set_error("it could not be downloaded", title); continue; }
                if (mp_stop || mp_req) { kfree(data); continue; }
            }
            if (data) { play_one(data, len, title); kfree(data); }
        }
        if (mp_req) s_wake = true;                           /* a newer request arrived while playing */
    }
}

static u32 request_ex(u8 *data, u32 len, const char *url, const char *title, bool video, bool muted, int mse, u32 start) {
    if (mp_task < 0) {
        mp_task = task_create("media-player", worker);
        if (mp_task < 0) { if (data) kfree(data); mp_set_error("the player could not start", title); return 0; }
    }
    u64 f = mp_irq_off();
    u8 *old = s_req_data;
    s_req_data = data; s_req_len = len;
    kstrncpy(s_req_url, url ? url : "", MP_URL_MAX - 1); s_req_url[MP_URL_MAX - 1] = '\0';
    kstrncpy(s_req_title, title && title[0] ? title : "Audio", sizeof s_req_title - 1);
    s_req_video = video; s_req_muted = muted; s_req_mse = mse; s_req_start = start;
    u32 token = s_req_token = s_next_token++;
    mp_req = true; s_wake = true;
    mp_st.error[0] = '\0';
    if ((url && !data) || mse >= 0) { mp_st.loading = true; mp_st.token = token; kstrncpy(mp_st.title, s_req_title, sizeof mp_st.title - 1); }
    mp_irq_on(f);
    if (old) kfree(old);
    task_wake(mp_task);
    return token;
}

static u32 request(u8 *data, u32 len, const char *url, const char *title, bool video, bool muted) {
    return request_ex(data, len, url, title, video, muted, -1, 0);
}
u32  media_play_mse(int session, const char *title, bool muted, u32 start_ms) { return request_ex(NULL, 0, NULL, title, true, muted, session, start_ms); }
void media_set_paused(bool p) { if (mp_st.active || mp_st.loading) mp_pause = p; }
void media_set_volume(u8 v) { mp_volume = v > 100 ? 100 : v; }
void media_counts(u32 *shown, u32 *dropped) { *shown = mp_shown; *dropped = mp_dropped; }
void media_play_buffer(u8 *data, u32 len, const char *title) { request(data, len, NULL, title, false, false); }
void media_play_url(const char *url, const char *title) { request(NULL, 0, url, title, false, false); }
u32  media_play_video(const char *url, const char *title, bool muted) { return request(NULL, 0, url, title, true, muted); }
void media_toggle_pause(void) { if (mp_st.active) mp_pause = !mp_pause; }
void media_seek_ms(u32 ms) { if ((mp_st.active && mp_st.seekable) || (mp_st.loading && mp_st.mse >= 0)) mp_seek_ms = (i32)ms; }
void media_set_muted(bool m) { mp_muted = m; }
void media_stop(void) {
    u64 f = mp_irq_off();
    mp_stop = true; mp_pause = false;
    u8 *old = s_req_data;
    s_req_data = NULL;
    mp_req = false;
    mp_st.loading = false;
    mp_irq_on(f);
    if (old) kfree(old);
}
void media_status(media_status_t *out) {
    u64 f = mp_irq_off();
    *out = mp_st;
    mp_irq_on(f);
}
