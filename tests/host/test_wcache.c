/* tests/host/test_wcache.c -- when does a window have to redraw its surface? */
#include "wcache.h"
#include <assert.h>

static wcache_query_t base(void) {
    wcache_query_t q;
    memset(&q, 0, sizeof q);
    q.w = 400; q.h = 300; q.now_ms = 10000; q.theme_id = 1;
    return q;
}

int main(void) {
    wcache_state_t st; memset(&st, 0, sizeof st);
    wcache_query_t q = base();

    assert(wcache_decide(&st, &q) == WC_MUST);              /* never drawn */
    wcache_captured(&st, &q);
    q.now_ms += 100;
    assert(wcache_decide(&st, &q) == WC_KEEP);

    /* What is on show would be wrong: it cannot wait for a later frame. */
    q.w += 10;       assert(wcache_decide(&st, &q) == WC_MUST); wcache_captured(&st, &q);
    q.theme_id = 2;  assert(wcache_decide(&st, &q) == WC_MUST); wcache_captured(&st, &q);
    q.font_id = 5;   assert(wcache_decide(&st, &q) == WC_MUST); wcache_captured(&st, &q);
    q.focused = true; assert(wcache_decide(&st, &q) == WC_MUST); wcache_captured(&st, &q);
    assert(wcache_decide(&st, &q) == WC_KEEP);              /* focus alone does not redraw */

    /* Something may have changed inside: the focused window now, others soon. */
    q.touch++;       assert(wcache_decide(&st, &q) == WC_MUST); wcache_captured(&st, &q);
    q.focused = false; wcache_captured(&st, &q);
    q.touch++;       assert(wcache_decide(&st, &q) == WC_WANT); wcache_captured(&st, &q);
    q.live = true;   assert(wcache_decide(&st, &q) == WC_WANT);
    q.live = false;  assert(wcache_decide(&st, &q) == WC_KEEP);

    /* Nobody tells us about output from other tasks: look again now and then. */
    q.now_ms += WCACHE_REFRESH_MS - 1;   assert(wcache_decide(&st, &q) == WC_KEEP);
    q.now_ms += 1;                       assert(wcache_decide(&st, &q) == WC_WANT);
    q.stagger_ms = 200;                  assert(wcache_decide(&st, &q) == WC_KEEP);
    q.now_ms += 200;                     assert(wcache_decide(&st, &q) == WC_WANT);
    q.focused = true; wcache_captured(&st, &q);
    q.now_ms += WCACHE_FOCUS_MS - 1;     assert(wcache_decide(&st, &q) == WC_KEEP);
    q.now_ms += 1;                       assert(wcache_decide(&st, &q) == WC_WANT);

    st.valid = false;                    assert(wcache_decide(&st, &q) == WC_MUST);
    q.now_ms = 0xFFFFFFF0u; wcache_captured(&st, &q);       /* the clock wraps */
    q.now_ms = 0x10u;                    assert(wcache_decide(&st, &q) == WC_KEEP);
    puts("wcache: ok");
    return 0;
}
