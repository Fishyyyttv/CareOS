/* gui/wcache.c -- when a window redraws its surface (pure; host-tested). */
#include "wcache.h"

wcache_action_t wcache_decide(const wcache_state_t *st, const wcache_query_t *q) {
    if (q->hidden) return WC_KEEP;
    if (!st->valid || st->w != q->w || st->h != q->h || st->focused != q->focused ||
        st->theme_id != q->theme_id || st->font_id != q->font_id) return WC_MUST;
    if ((u32)(q->now_ms - st->captured_ms) < q->min_ms) return WC_KEEP;
    if (st->touch != q->touch) return q->focused ? WC_MUST : WC_WANT;
    if (q->live) return WC_WANT;
    u32 every = q->focused ? WCACHE_FOCUS_MS : WCACHE_REFRESH_MS + q->stagger_ms;
    return (u32)(q->now_ms - st->captured_ms) >= every ? WC_WANT : WC_KEEP;
}

void wcache_captured(wcache_state_t *st, const wcache_query_t *q) {
    st->valid = true;
    st->focused = q->focused;
    st->w = q->w; st->h = q->h;
    st->captured_ms = q->now_ms;
    st->theme_id = q->theme_id; st->font_id = q->font_id;
    st->touch = q->touch;
}
