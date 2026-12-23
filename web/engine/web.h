/* web/engine/web.h -- CareOS native web engine ("Weave"), public API.
 *
 * Portable C: builds on the host (test harness) and freestanding inside CareOS.
 * The engine parses HTML (lexbor), runs the CSS cascade, lays the page out and
 * paints it into a caller-provided 0xFFRRGGBB canvas. Everything platform
 * specific (network, font bytes, logging) comes in through web_platform_t. */
#ifndef WEB_H
#define WEB_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

enum {
    WEB_FONT_SANS = 0, WEB_FONT_SANS_BOLD,
    WEB_FONT_MONO,     WEB_FONT_MONO_BOLD,
    WEB_FONT_FALLBACK,                     /* Unifont: glyphs the Plex faces lack (CJK, ...) */
    WEB_FONT_COUNT
};

struct web_media_info; struct web_req; struct web_resp;

typedef struct {
    void *ctx;
    /* Fetch a URL synchronously. Returns a malloc()ed body (the engine free()s
     * it) and its length, or NULL. May write the post-redirect URL into
     * final_url. content_type may be NULL. */
    unsigned char *(*fetch)(void *ctx, const char *url, size_t *len,
                            char *final_url, size_t final_cap);
    /* Raw TTF bytes for a WEB_FONT_* face (must stay valid forever). */
    const unsigned char *(*font_data)(void *ctx, int face, size_t *len);
    /* Monotonic milliseconds (timers, load budgets). May be NULL. */
    uint64_t (*now_ms)(void *ctx);
    void (*log)(void *ctx, const char *msg);   /* may be NULL */
    /* The fields below were added later and stay last, so an embedder that
     * fills this struct in order keeps working. */
    /* Optional. A request with a method and a body (POST from scripts); the
     * same contract as fetch. referer may be NULL. */
    unsigned char *(*request)(void *ctx, const char *method, const char *url, const char *content_type,
                              const unsigned char *body, size_t body_len, const char *referer,
                              size_t *len, char *final_url, size_t final_cap);
    /* Optional: document.cookie. cookie_get writes "a=1; b=2" for the page at
     * url; cookie_set takes one "name=value; attributes" string. */
    void (*cookie_get)(void *ctx, const char *url, char *out, size_t cap);
    void (*cookie_set)(void *ctx, const char *url, const char *text);
    /* Optional: n unpredictable bytes for crypto.getRandomValues. */
    void (*random)(void *ctx, unsigned char *out, size_t n);
    /* Optional: play (play = 1) the audio at url, or stop (play = 0, url NULL).
     * Only asked from a click or key handler. Returns whether it is playing. */
    bool (*media)(void *ctx, const char *url, int play);
    /* Optional: where the platform's player is (seconds) and whether it is
     * paused, for the element web_page_media_el() names. false if idle. */
    bool (*media_state)(void *ctx, double *pos, double *dur, int *paused);
    /* Optional: a lock around state the player task shares with the page
     * (Media Source buffers). lock returns what unlock wants back. */
    uint64_t (*lock)(void *ctx);
    void (*unlock)(void *ctx, uint64_t token);
    /* Optional: play a Media Source session (web_mse_*) from start seconds; kind as media's. */
    bool (*mse_play)(void *ctx, int session, int kind, double start);
    /* Optional: control the platform's player: WEB_MEDIA_PAUSE (v 1 / 0),
     * WEB_MEDIA_SEEK (seconds), WEB_MEDIA_VOLUME (0..1), WEB_MEDIA_MUTE (1 / 0),
     * WEB_MEDIA_STOP. */
    void (*media_ctl)(void *ctx, int op, double v);
    /* Optional: the player's state for scripts. false if idle. */
    bool (*media_info)(void *ctx, struct web_media_info *out);
    /* Optional: asynchronous requests (fetch / XMLHttpRequest). start returns a
     * handle > 0, or 0 when it cannot; poll returns 0 while pending, 1 when done
     * (filling *resp; the engine free()s resp->body and resp->headers), -1 for
     * an unknown handle. cancel forgets one. */
    int  (*net_start)(void *ctx, const struct web_req *req);
    int  (*net_poll)(void *ctx, int handle, struct web_resp *resp);
    void (*net_cancel)(void *ctx, int handle);
    /* Optional: the picture the platform's player shows now for the page's
     * playing <video> (web_page_media_el), wanted at want_w x want_h; ARGB,
     * valid until the next call; NULL if none. The engine paints it in the
     * element's box, under whatever the page draws on top (its controls). */
    const uint32_t *(*video_frame)(void *ctx, int want_w, int want_h, int *w, int *h);
    /* Optional: start fetching url in the background as fetch() would (a cacheable GET with the
     * browser's own headers); the answer comes through net_poll / net_cancel. 0 if it cannot.
     * The engine fetches the modules a module imports this way, several at once. */
    int  (*fetch_start)(void *ctx, const char *url);
    /* Optional: let other tasks run for a moment (the engine is waiting on a background fetch). */
    void (*wait)(void *ctx);
} web_platform_t;

enum { WEB_MEDIA_PAUSE = 1, WEB_MEDIA_SEEK, WEB_MEDIA_VOLUME, WEB_MEDIA_MUTE, WEB_MEDIA_STOP };

typedef struct web_media_info {
    double pos, dur;            /* seconds */
    bool paused, buffering, ended, active;
    int vw, vh;                 /* the video's size, 0 when unknown */
    double volume;              /* 0..1 */
    bool muted;
    unsigned dropped, shown;    /* pictures */
} web_media_info_t;

typedef struct web_req {
    const char *method, *url;
    const char *headers;        /* "Name: value\r\n" lines, may be NULL */
    const unsigned char *body; size_t body_len;
    const char *referer;        /* may be NULL */
} web_req_t;

typedef struct web_resp {
    int status;                 /* 0: network error */
    unsigned char *body; size_t len;   /* malloc()ed */
    char final_url[1024];
    char content_type[128];
    char *headers;              /* malloc()ed "name: value\r\n" lines, or NULL */
} web_resp_t;

/* ---- Media Source Extensions: what pages append, for the player ---- */
/* Script side (js.c) */
int  web_mse_create(void);                               /* a session, or -1 */
void web_mse_free(int s);
int  web_mse_add(int s, const char *mime);               /* a buffer index, or -1 */
/* 0 appended, -1 not media CareOS can read, -2 full (QuotaExceededError) */
int  web_mse_append(int s, int b, const unsigned char *data, size_t len, double play_pos);
void web_mse_remove(int s, int b, double start, double end);
void web_mse_abort(int s, int b);
int  web_mse_buffered(int s, int b, double *ranges, int max_pairs);   /* pairs written */
/* has an init segment; the video's size and the kinds of track in it */
bool web_mse_info(int s, int b, int *w, int *h, bool *video, bool *audio);
void web_mse_set_duration(int s, double d);
void web_mse_set_ended(int s, bool ended);
/* Player side (any task) */
int    web_mse_buffers(int s);                           /* 0 for a dead session */
double web_mse_duration(int s);
bool   web_mse_ended(int s);
typedef struct { double target, last_t1; uint32_t init, seg, off; bool started, in_init; } web_mse_cursor_t;
void web_mse_cursor_at(web_mse_cursor_t *c, double t);
/* > 0 bytes read; 0 nothing yet (wait); -1 the end of the stream; -2 the
 * next part needs a different init segment (start a new reader: the cursor
 * was moved there) */
int  web_mse_read(int s, int b, web_mse_cursor_t *c, unsigned char *dst, int cap);
/* media play values: 1 audio, 2 video, 3 video without sound (muted) */

typedef struct web_page web_page_t;

/* After a click or key returned WEB_ACT_NAVIGATE for a method="post" form:
 * the urlencoded body to send to that URL (malloc()ed, the caller free()s it)
 * and the page it came from. NULL for every other navigation. Taking it clears it. */
char *web_take_post_body(char *referer, size_t cap);

/* Install the platform once (fonts are loaded lazily from it). */
void web_init(const web_platform_t *p);

/* Parse `html` (UTF-8) fetched from `url`, fetch and apply its stylesheets,
 * build the box tree and lay it out for a viewport_w x viewport_h viewport.
 * Images are NOT fetched here; see web_page_load_images(). Never returns NULL
 * unless out of memory. */
web_page_t *web_page_load(const char *url, const char *html, size_t len,
                          int viewport_w, int viewport_h);

/* Progressive loading: build with WEB_LOAD_NO_SCRIPTS to show the page fast,
 * then -- if web_page_has_scripts() -- build it again with scripts and swap.
 * Scripts (and the stylesheets/images they need) run inside the load call. */
enum { WEB_LOAD_NO_SCRIPTS = 1 };
web_page_t *web_page_load_ex(const char *url, const char *html, size_t len,
                             int viewport_w, int viewport_h, unsigned flags);
/* True for a page loaded with WEB_LOAD_NO_SCRIPTS whose document has scripts. */
bool web_page_has_scripts(web_page_t *pg);

/* Fetch up to `max_images` pending images (0 = all). Returns how many are still
 * pending. Safe to call from a background task while the UI thread paints, as
 * long as the UI thread calls web_page_relayout_if_needed() before painting. */
int  web_page_load_images(web_page_t *pg, int max_images);
/* Images not fetched yet (scripts add them after load: YouTube's thumbnails). */
int  web_page_images_pending(web_page_t *pg);

/* Re-run layout if the viewport changed or images arrived. Returns true if the
 * layout changed. */
bool web_page_relayout_if_needed(web_page_t *pg, int viewport_w, int viewport_h);

int         web_page_height(web_page_t *pg);       /* document height, px */
/* Changes whenever a repaint could produce different pixels (an image
 * arrived, layout changed). Lets callers cache the painted viewport. */
uint32_t    web_page_generation(web_page_t *pg);
int         web_page_width(web_page_t *pg);        /* document width, px  */
const char *web_page_title(web_page_t *pg);
int         web_page_blocked(web_page_t *pg);      /* trackers/ads refused on this page */
const char *web_page_url(web_page_t *pg);

/* From now on paint z times as large: canvases and rx, ry below are in those pixels,
 * scroll positions and everything else stay the document's. */
void web_page_zoom(web_page_t *pg, float z);
/* Paint the document region starting at (scroll_x, scroll_y) into canvas
 * (cw x ch pixels, `stride` pixels per row). */
void web_page_paint(web_page_t *pg, uint32_t *canvas, int cw, int ch, int stride,
                    int scroll_x, int scroll_y);

/* Link under a document-space point; writes the absolute URL. */
bool web_page_link_at(web_page_t *pg, int x, int y, char *href, size_t cap);

/* Interaction. Coordinates are document space. A WEB_ACT_NAVIGATE result
 * wrote the URL to load into `url` (link, or a submitted GET form). */
enum { WEB_ACT_NONE = 0, WEB_ACT_NAVIGATE, WEB_ACT_REPAINT };
enum { WEB_KEY_BACKSPACE = 0x110000, WEB_KEY_ENTER, WEB_KEY_TAB, WEB_KEY_ESCAPE };
int  web_page_click(web_page_t *pg, int x, int y, char *url, size_t cap);
/* An <audio> (1) or <video> (2) under the point, and its address in url (the
 * <source> CareOS is likeliest to play); 0 if none. *el (may be NULL) gets the
 * element, for web_page_element_rect(). */
int  web_page_media_at(web_page_t *pg, int x, int y, char *url, size_t cap, void **el);
/* Where an element's content box is now, in document coordinates. */
bool web_page_element_rect(web_page_t *pg, void *el, int *x, int *y, int *w, int *h);
/* The first <video autoplay> with a source CareOS can play. */
bool web_page_autoplay_video(web_page_t *pg, char *url, size_t cap, void **el, bool *muted);
/* The media element the page last played from script (or the platform said
 * it plays), and setting it. */
void *web_page_media_el(web_page_t *pg);
/* The Media Source session the page plays through the platform, -1 none. */
int   web_page_media_mse(web_page_t *pg);
/* The n-th <video> of the document (0-based) and back. */
int   web_page_video_index(web_page_t *pg, void *el);
void *web_page_video_at(web_page_t *pg, int idx);
bool  web_page_el_has_attr(web_page_t *pg, void *el, const char *name);
void  web_page_set_media_el(web_page_t *pg, void *el);
/* Key for the focused control: a Unicode code point or WEB_KEY_*. */
int  web_page_key(web_page_t *pg, uint32_t key, char *url, size_t cap);
bool web_page_focused(web_page_t *pg);
/* A key with no control focused: to the page's body (keydown, keyup). */
int  web_page_key_unfocused(web_page_t *pg, uint32_t key, char *url, size_t cap);
void web_page_blur(web_page_t *pg);

/* JavaScript timer/mutation step; returns true if canvas changed. */
bool web_page_step(web_page_t *pg);
int web_page_take_scroll(web_page_t *pg); /* requested document Y, or -1 */
/* Takes pending script navigation (location.href = ...); writes destination. */
bool web_page_take_navigation(web_page_t *pg, char *url, size_t cap);

/* Document y of an element id (for #fragment navigation), or -1. */
int  web_page_anchor_y(web_page_t *pg, const char *id);

/* Repaint only the rectangle (rx, ry, cw x ch) of the viewport scrolled to
 * scroll, into px (stride pixels a row, px pointing at the rectangle's corner):
 * a video's new picture without repainting the page. */
void web_page_paint_region(web_page_t *pg, uint32_t *px, int cw, int ch, int stride, int rx, int ry, int scroll);
/* A mouse-wheel turn at document point (x, y), dy pixels (down > 0): 1 if the page scrolled one of its
   own scroll boxes or a script took it, 0 if the browser should scroll the page itself. */
int  web_page_wheel(web_page_t *pg, int x, int y, int dy);
/* The pointer is over document point (x, y): :hover and mouse over/out/enter/leave/move. 1: repaint. */
int  web_page_hover(web_page_t *pg, int x, int y);
/* The page asked for full screen (element.requestFullscreen()) and has not left it. */
bool web_page_fullscreen(web_page_t *pg);
/* Leave it (Esc): the page hears fullscreenchange. */
void web_page_exit_fullscreen(web_page_t *pg);

/* Debugging: run src in the page and get the result as text. */
void web_page_eval(web_page_t *pg, const char *src, char *out, size_t cap);

size_t web_page_js_bytes(web_page_t *pg);   /* memory the page's scripts hold */
void web_page_free(web_page_t *pg);

/* Decode PNG/JPEG/GIF/BMP bytes to a malloc()ed top-down 0xAARRGGBB buffer
 * (NULL if unsupported). Large images are box-shrunk; *shrink is the divisor.
 * Free with web_image_free(). Used by the Photos app. */
uint32_t *web_image_decode(const unsigned char *data, size_t len,
                           int *w, int *h, int *shrink);
void      web_image_free(uint32_t *px);

/* A gzip, zlib or bare deflate body into out; its length, or -1 (bad data, or
 * larger than cap). */
int web_gunzip(const unsigned char *in, size_t n, unsigned char *out, size_t cap);

/* Debug: one line per box (tag, display, document geometry). */
void web_page_dump(web_page_t *pg, void (*out)(const char *line));

#endif
