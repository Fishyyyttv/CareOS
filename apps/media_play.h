/* apps/media_play.h -- the one audio player behind the browser (apps/media_play.c). */
#ifndef CAREOS_MEDIA_PLAY_H
#define CAREOS_MEDIA_PLAY_H

typedef struct {
    bool active;                /* something is loaded (playing or paused) */
    bool loading;               /* fetching it */
    bool paused;
    char title[96];
    u32  pos_s, len_s;          /* seconds played / in all (0: unknown) */
    char error[112];            /* the last failure, "" if none */
    u32  error_ms;              /* when it happened (timer_ms) */
} media_status_t;

/* Play a file already in memory. Takes data (kmalloc'd); it is freed when done. */
void media_play_buffer(u8 *data, u32 len, const char *title);
/* Fetch url (cookies and all, as the browser would) and play it. */
void media_play_url(const char *url, const char *title);
void media_toggle_pause(void);
void media_stop(void);
void media_status(media_status_t *out);

/* A short title from a URL: the file name, without its query. */
void media_title_from_url(const char *url, char *out, u32 cap);

#endif
