/* apps/browser_fetch.h -- background page loading for the browser.
 *
 * One kernel task performs fetches and builds pages with the native web
 * engine so the GUI loop never blocks on the network (a slow or unreachable
 * host used to freeze the whole desktop for the full connect timeout). One
 * request is in flight at a time; a newer submit supersedes an older one,
 * whose result is then dropped. After a page is taken, the same task keeps
 * loading its images in the background. */
#ifndef CAREOS_BROWSER_FETCH_H
#define CAREOS_BROWSER_FETCH_H
#include "pure.h"

typedef struct web_page web_page_t;

/* Install the engine's platform hooks (idempotent). */
void  browser_engine_init(void);
/* Viewport the next built page is laid out for (content area size). */
void  browser_fetch_set_viewport(int w, int h);
/* owner = the window's instance_id (non-zero); tab = the browser tab. */
void  browser_fetch_submit(u32 owner, u32 tab, const char *url);
/* browser_fetch_take reports n == -2 when the address was a file, not a page:
 * take it here (kmalloc'd; the caller kfree()s it) and save it. */
bool  browser_fetch_take_download(u8 **data, u32 *len);
void  browser_fetch_cancel(u32 owner);
/* True once when this owner/tab's latest request has finished. url_out gets
 * the final (post-redirect) URL, n_out the body size (<= 0 on failure) and
 * page_out the built page (NULL if building failed); the caller then owns the
 * page and must give it back with browser_fetch_release_page(). The first
 * BUFFER_SIZE bytes of the body are in browser_fetch_buffer(). */
bool  browser_fetch_take(u32 owner, u32 tab, char *url_out, u32 url_max, int *n_out,
                         web_page_t **page_out);
/* After take(): the scripted rebuild of that page, once, when ready. Swap it
 * in and release the old page. */
bool  browser_fetch_take_update(u32 owner, u32 tab, web_page_t **page_out);
/* Run fn(arg) on a dedicated large stack (JavaScript from the GUI task). */
void  browser_js_call(void (*fn)(void *), void *arg);
/* Free a page obtained from take() (safe while its images still load). */
void  browser_fetch_release_page(web_page_t *pg);
/* Fetch, in the background, the images a page's scripts added since load. */
void  browser_fetch_more_images(web_page_t *pg);
/* Is a request for this owner/tab pending, running or waiting to be taken? */
/* The cookie jar on disk (GUI task): read ~/.cookies at sign-in, write it a
 * moment after it changes, and at sign-out drop this user's cookies, cached
 * files, open connections and certificate exceptions. */
void  browser_cookies_load(void);
void  browser_cookies_save(void);
void  browser_cookies_tick(void);
void  browser_session_end(void);

/* A plain GET of url into a fresh kmalloc buffer of at most cap bytes, with
 * cookies, redirects and certificates as for pages. Any task. The caller kfree()s it. */
unsigned char *browser_fetch_get(const char *url, u32 cap, size_t *len);
/* Bytes [start, start+want) of url (a Range request), into a buffer of cap
 * bytes. *total: the file's size (0 unknown). *whole: the server ignored the
 * range and sent the file from byte 0. final_url: where redirects ended. */
/* The token of a video a page's script started since the last call, 0 if none. */
u32 browser_fetch_take_video_request(void);
unsigned char *browser_fetch_range(const char *url, u32 start, u32 want, u32 cap, size_t *len, u32 *total,
                                   bool *whole, char *final_url, size_t final_cap);
#define BF_DOC_LIMIT (4u << 20)          /* a document (or a linked file) is cut at this */

bool  browser_fetch_busy(u32 owner, u32 tab);
char *browser_fetch_buffer(void);
u32   browser_fetch_buffer_size(void);
u32   browser_fetch_elapsed_ms(void);

#endif
