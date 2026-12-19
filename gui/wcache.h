/* gui/wcache.h -- when a window redraws its surface (pure; host-tested).
 *
 * The compositor shows a window's last picture until something could have
 * changed it: input to that window, its size, focus, the theme, or an app that
 * moves on its own. Output that arrives from other tasks is not announced, so a
 * window also looks again a few times a second. */
#ifndef CAREOS_WCACHE_H
#define CAREOS_WCACHE_H
#include "pure.h"

#define WCACHE_REFRESH_MS 500u   /* background windows still update at ~2 Hz */
#define WCACHE_FOCUS_MS   250u   /* the focused one at 4 Hz (carets blink at 2) */

typedef struct {
    bool valid;
    bool focused;
    i32  w, h;                   /* as drawn */
    u32  captured_ms;
    u32  theme_id, font_id, touch;
} wcache_state_t;

typedef struct {
    bool focused;
    bool live;                   /* changes by itself every frame or two (video, games, a clock) */
    i32  w, h;
    u32  now_ms, theme_id, font_id;
    u32  touch;                  /* counts everything that may have changed the content */
    bool hidden;                 /* outside the screen */
    u32  min_ms;                 /* drawn small: no refresh sooner than this */
    u32  stagger_ms;             /* per-window offset so refreshes don't coincide */
} wcache_query_t;

/* KEEP: the picture is right. WANT: redraw when there is time left in this
 * frame. MUST: redraw before the next frame, what is on show is wrong. */
typedef enum { WC_KEEP = 0, WC_WANT, WC_MUST } wcache_action_t;

wcache_action_t wcache_decide(const wcache_state_t *st, const wcache_query_t *q);
/* Record that the window was just drawn. */
void wcache_captured(wcache_state_t *st, const wcache_query_t *q);

#endif
