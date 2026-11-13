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
} web_platform_t;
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
/* The n-th <video> of the document (0-based) and back. */
int   web_page_video_index(web_page_t *pg, void *el);
void *web_page_video_at(web_page_t *pg, int idx);
bool  web_page_el_has_attr(web_page_t *pg, void *el, const char *name);
void  web_page_set_media_el(web_page_t *pg, void *el);
/* Key for the focused control: a Unicode code point or WEB_KEY_*. */
int  web_page_key(web_page_t *pg, uint32_t key, char *url, size_t cap);
bool web_page_focused(web_page_t *pg);
void web_page_blur(web_page_t *pg);

/* JavaScript timer/mutation step; returns true if canvas changed. */
bool web_page_step(web_page_t *pg);
int web_page_take_scroll(web_page_t *pg); /* requested document Y, or -1 */
/* Takes pending script navigation (location.href = ...); writes destination. */
bool web_page_take_navigation(web_page_t *pg, char *url, size_t cap);

/* Document y of an element id (for #fragment navigation), or -1. */
int  web_page_anchor_y(web_page_t *pg, const char *id);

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
