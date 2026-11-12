/* apps/media_play.c -- the one audio player behind the browser.
 *
 * A kernel task takes a file (in memory, or a URL it fetches itself), decodes
 * it with apps/audio_dec.c and feeds the mixer a little ahead of the speakers,
 * so pausing or stopping is heard at once. One thing plays at a time: a new
 * request replaces the old one. The GUI only reads media_status(). */
#include "apps_common.h"
#include "audio_dec.h"
#include "media_play.h"
#include "browser_fetch.h"
#include "../include/audio_mixer.h"

#define MP_URL_MAX   1024
#define MP_FETCH_MAX (48u << 20)        /* a long FLAC album track fits */
#define MP_CHUNK     1024               /* frames per write */
#define MP_AHEAD_MS  250                /* how far ahead of the speakers to stay */

static int s_task = -1;
static volatile bool s_wake, s_stop, s_pause;
/* the request (GUI -> task) */
static u8 *s_req_data; static u32 s_req_len;
static char s_req_url[MP_URL_MAX], s_req_title[96];
static volatile bool s_req;
/* what the GUI sees */
static media_status_t s_st;

static inline u64 irq_off(void) { u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_on(u64 f) { if (f & 0x200) __asm__ volatile ("sti" ::: "memory"); }

static void set_error(const char *msg, const char *title) {
    u64 f = irq_off();
    if (title && title[0]) ksprintf(s_st.error, "%s: %s", title, msg);
    else kstrncpy(s_st.error, msg, sizeof s_st.error - 1);
    s_st.error[sizeof s_st.error - 1] = '\0';
    s_st.error_ms = timer_ms();
    s_st.active = false; s_st.loading = false;
    irq_on(f);
    serial_write("[media] "); serial_write(s_st.error); serial_write("\n");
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
        set_error(why, title);
        if (a) kfree(a);
        if (pcm) kfree(pcm);
        return;
    }
    if (!audio_available()) { set_error("this computer has no sound device CareOS can use", title); adec_close(a); kfree(a); kfree(pcm); return; }
    int id = audio_stream_open(title, a->rate, (u8)a->out_ch, 16, AUDIO_KIND_MEDIA, s_task);
    if (id < 0) { set_error("the sound device is busy", title); adec_close(a); kfree(a); kfree(pcm); return; }
    u64 f = irq_off();
    s_st.active = true; s_st.loading = false; s_st.paused = false; s_pause = false;
    kstrncpy(s_st.title, title, sizeof s_st.title - 1);
    s_st.pos_s = 0; s_st.len_s = a->total && a->rate ? (u32)(a->total / a->rate) : 0;
    irq_on(f);
    { char b[160]; ksprintf(b, "[media] playing %s: %u Hz, %u ch, %u s\n", title, a->rate, a->out_ch, s_st.len_s); serial_write(b); }
    u32 ahead = a->rate * a->out_ch * 2 * MP_AHEAD_MS / 1000;      /* bytes of source audio to keep queued */
    u32 ring_bytes = audio_stream_free_bytes((u32)id);
    bool was_paused = false, finished = false;
    while (!s_stop && !s_req) {
        if (s_pause) {
            if (!was_paused) { audio_stream_stop((u32)id); was_paused = true; s_st.paused = true; serial_write("[media] paused\n"); }
            timer_wait(5);                                   /* paused: sleep, do not spin */
            continue;
        }
        if (was_paused) { was_paused = false; s_st.paused = false; ring_bytes = audio_stream_free_bytes((u32)id); serial_write("[media] resumed\n"); }
        u32 room = audio_stream_free_bytes((u32)id);
        if (ring_bytes > room && ring_bytes - room > ahead) { timer_wait(5); continue; }   /* far enough ahead */
        u32 got = adec_read(a, pcm, MP_CHUNK);
        if (!got) { finished = true; break; }
        if (audio_stream_write_all((u32)id, pcm, got * a->out_ch * 2, 3000) <= 0) { set_error("the sound device stopped", title); break; }
        s_st.pos_s = a->rate ? (u32)(a->done / a->rate) : 0;
    }
    if (finished) {                                           /* let the tail play out unless something replaces it */
        while (!audio_stream_drained((u32)id) && !s_stop && !s_req) timer_wait(5);
    }
    serial_write(finished && !s_stop && !s_req ? "[media] finished\n" : s_req ? "[media] replaced\n" : "[media] stopped\n");
    if (!finished || s_stop || s_req) audio_stream_stop((u32)id);
    audio_stream_close((u32)id, false);
    adec_close(a);
    kfree(a); kfree(pcm);
    f = irq_off();
    s_st.active = false; s_st.paused = false;
    irq_on(f);
}

static void worker(void) {
    for (;;) {
        task_block_unless(&s_wake);
        s_wake = false;
        if (!s_req) continue;
        u64 f = irq_off();
        u8 *data = s_req_data; u32 len = s_req_len;
        char url[MP_URL_MAX], title[96];
        kstrcpy(url, s_req_url); kstrcpy(title, s_req_title);
        s_req_data = NULL; s_req = false; s_stop = false;
        irq_on(f);
        if (!data && url[0]) {
            s_st.loading = true; s_st.active = false;
            kstrncpy(s_st.title, title, sizeof s_st.title - 1);
            size_t n = 0;
            data = browser_fetch_get(url, MP_FETCH_MAX, &n);
            len = (u32)n;
            s_st.loading = false;
            if (!data || !len) { if (data) kfree(data); set_error("it could not be downloaded", title); continue; }
            if (s_stop || s_req) { kfree(data); continue; }
        }
        if (data) { play_one(data, len, title); kfree(data); }
        if (s_req) s_wake = true;                          /* a newer request arrived while playing */
    }
}

static void request(u8 *data, u32 len, const char *url, const char *title) {
    if (s_task < 0) {
        s_task = task_create("media-player", worker);
        if (s_task < 0) { if (data) kfree(data); set_error("the player could not start", title); return; }
    }
    u64 f = irq_off();
    u8 *old = s_req_data;
    s_req_data = data; s_req_len = len;
    kstrncpy(s_req_url, url ? url : "", MP_URL_MAX - 1); s_req_url[MP_URL_MAX - 1] = '\0';
    kstrncpy(s_req_title, title && title[0] ? title : "Audio", sizeof s_req_title - 1);
    s_req = true; s_wake = true;
    s_st.error[0] = '\0';
    if (url && !data) { s_st.loading = true; kstrncpy(s_st.title, s_req_title, sizeof s_st.title - 1); }
    irq_on(f);
    if (old) kfree(old);
    task_wake(s_task);
}

void media_play_buffer(u8 *data, u32 len, const char *title) { request(data, len, NULL, title); }
void media_play_url(const char *url, const char *title) { request(NULL, 0, url, title); }
void media_toggle_pause(void) { if (s_st.active) s_pause = !s_pause; }
void media_stop(void) {
    u64 f = irq_off();
    s_stop = true; s_pause = false;
    u8 *old = s_req_data;
    s_req_data = NULL;
    s_req = false;
    s_st.loading = false;
    irq_on(f);
    if (old) kfree(old);
}
void media_status(media_status_t *out) {
    u64 f = irq_off();
    *out = s_st;
    irq_on(f);
}
