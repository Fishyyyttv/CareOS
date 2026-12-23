/* CareOS kernel/linux/lx_sound.c -- see lx_sound.h. */
#include "lx_sound.h"
#include "lx_kio.h"
#include "lx_sock.h"
#include "lx_vfs.h"
#include "pulse.h"
#include "audio_mixer.h"

#define CONS 24
typedef struct { struct lx_sock *s; pl_client_t *c; } con_t;
static con_t s_con[CONS];
static struct lx_sock *volatile s_listen, *volatile s_old;  /* s_old: another user's, for the task to close */
static u32 s_uid; static char s_path[64], s_old_path[64];

static i64  o_send(void *io, const u8 *b, u32 n) { return lxk_send(((con_t *)io)->s, b, n < 32768 ? n : 32768, 0, 0); }
static int  o_open(const char *name, u32 rate, u32 ch) { return audio_stream_open(name, rate, (u8)ch, 16, AUDIO_KIND_APP, 0); }
static u32  o_write(int v, const i16 *p, u32 frames) {
    audio_stream_info_t i;
    if (!audio_stream_info((u32)v, &i) || !i.active) return frames;
    int n = audio_stream_write((u32)v, p, frames * i.channels * 2u);
    return n > 0 ? (u32)n / (i.channels * 2u) : 0;
}
static u32  o_queued(int v) { return audio_stream_queued_ms((u32)v); }
static u32  o_behind(int v) { return audio_stream_queued_ms((u32)v) + audio_lead_ms(); }
static void o_stop(int v) { audio_stream_stop((u32)v); }
static void o_close(int v) {
    audio_stream_close((u32)v, true);
}
static void o_level(int v, u32 pct, bool muted) { audio_stream_set_volume((u32)v, (u8)pct); audio_stream_set_muted((u32)v, muted); }
static u32  o_master(bool *muted) { *muted = audio_master_muted(); return audio_master_get(); }
static u64  o_now(void) { return lx_realtime_ms() * 1000; }
static const pl_ops_t OPS = { o_send, o_open, o_write, o_queued, o_behind, o_stop, o_close, o_level, o_master, o_now };

static void serve(con_t *k) {
    static u8 buf[32768];
    for (u32 turn = 0; turn < 32 && !pl_client_dead(k->c); turn++) {
        lx_fd_t *f = 0; u32 nf = 0;
        i64 r = lxk_recv(k->s, buf, sizeof buf, &f, &nf);
        if (f) lx_fds_release(f, nf);                      /* nobody sends any */
        if (r < 0) goto gone;
        if (!r) break;
        pl_client_input(k->c, buf, (u32)r);
    }
    pl_client_run(k->c);
    if (!pl_client_dead(k->c)) return;
gone:
    pl_client_free(k->c); lxk_close(k->s);
    k->c = 0; k->s = 0;
}
static void sound(void) {
    for (;;) {
        bool any = false;
        if (s_old) { lxk_unlisten(s_old, s_old_path); s_old = 0; }
        for (u32 i = 0; i < CONS; i++) {
            con_t *k = &s_con[i];
            if (!k->s && s_listen) {
                u32 ses; struct lx_sock *s = lxk_accept(s_listen, &ses);
                if (s) { k->s = s; if (!(k->c = pl_client_new(k))) { lxk_close(s); k->s = 0; } }
            }
            if (k->s) { serve(k); any = true; }
        }
        /* Who asks is answered at once: Spotify waits for answers while it hands its music over, and at one
         * a turn of the timer it fell behind the music. */
        struct lx_sock *w[CONS + 1]; w[CONS] = s_listen;
        for (u32 i = 0; i < CONS; i++) w[i] = s_con[i].s;
        lxk_wait(w, CONS + 1, timer_ms() + (any ? 4 : 40));
    }
}
void lx_sound_start(const char *run, u32 uid, u32 gid) {
    static bool up;
    if (!audio_available() || (s_listen && s_uid == uid) || s_old) return;
    if (!up) { pl_init(&OPS); int t = task_create("linux-sound", sound); if (t < 0) return; up = true; task_set_high_priority(t); }
    struct lx_sock *was = s_listen;
    kstrcpy(s_old_path, s_path);
    char dir[56]; ksprintf(dir, "%s/pulse", run); lx_vfs_mkdir_owned(dir, 0700, uid, gid);
    ksprintf(s_path, "%s/native", dir);
    s_listen = lxk_listen(s_path, uid, gid); s_uid = uid;
    s_old = was;
    if (!s_listen) serial_write("[linux] no socket for sound\n");
}
