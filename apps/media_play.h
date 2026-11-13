/* apps/media_play.h -- the one media player behind the browser
 * (apps/media_play.c; FFmpeg side in apps/av_play.c). One thing plays at a
 * time: a new request replaces the old one. */
#ifndef CAREOS_MEDIA_PLAY_H
#define CAREOS_MEDIA_PLAY_H

typedef struct {
    bool active;                /* something is loaded (playing or paused) */
    bool loading;               /* fetching / opening it */
    bool paused;
    char title[96];
    u32  pos_s, len_s;          /* seconds played / in all (0: unknown) */
    char error[112];            /* the last failure, "" if none */
    u32  error_ms;              /* when it happened (timer_ms) */
    /* added for video */
    bool video;                 /* what plays has pictures */
    u32  vw, vh;                /* their size as decoded */
    u32  pos_ms, len_ms;        /* finer position / length (0: unknown) */
    bool seekable;
    bool muted;
    bool buffering;             /* playing, but waiting for the network */
    u32  token;                 /* which request this is (media_play_video's answer) */
    /* added for pages' own players (Media Source) */
    bool ended;                 /* the last thing played to its end */
    u8   volume;                /* 0..100 */
    int  mse;                   /* the Media Source session playing, -1 none */
} media_status_t;

/* Play a file already in memory. Takes data (kmalloc'd); it is freed when done. */
void media_play_buffer(u8 *data, u32 len, const char *title);
/* Fetch url (cookies and all, as the browser would) and play it. */
void media_play_url(const char *url, const char *title);
/* Stream a video (or any FFmpeg-readable file) from url as it plays. Returns
 * the request's token, which media_status() reports while it is the one
 * playing. muted: start without sound (a page's autoplay muted). */
u32  media_play_video(const char *url, const char *title, bool muted);
/* Play a page's Media Source session (web/engine/mse.c) from start_ms. Returns the token. */
u32  media_play_mse(int session, const char *title, bool muted, u32 start_ms);
void media_toggle_pause(void);
void media_set_paused(bool p);
void media_set_volume(u8 percent);
void media_counts(u32 *shown, u32 *dropped);
void media_stop(void);
void media_seek_ms(u32 ms);
void media_set_muted(bool m);
void media_status(media_status_t *out);

/* Pictures, for the GUI. */
void media_video_target(i32 w, i32 h);         /* the size the GUI draws them at */
bool media_video_due(void);                    /* a newer picture is ready to show */
/* The picture to show now, w x h ARGB; stays valid until the next call. NULL if none. */
const u32 *media_video_frame(u32 *w, u32 *h);

/* A short title from a URL: the file name, without its query. */
void media_title_from_url(const char *url, char *out, u32 cap);

#endif
