/* CareOS gui/webopen.c -- see webopen.h. */
#include "webopen.h"
#include "weburl.h"
#include "fassoc.h"
#include "shellprefs.h"
#include "wl/wl_apps.h"
#include "../apps/usearch.h"
#include "../kernel/linux/lx.h"

#define WISHES 8
#define TEXT   1024
enum { W_OPEN = 1, W_FILE, W_WINDOW };
typedef struct { u8 kind; char s[TEXT]; } wish_t;
static wish_t s_q[WISHES], s_now;             /* those that wait; the one Firefox was started with */
static u32 s_nq, s_ses, s_t0, s_closing;      /* s_ses: the Firefox that opened the first window */
static bool s_starting;
u32 webopen_limit = 90000;                    /* slow computers take their time */
#ifdef CAREOS_QA_WL
char webopen_qa_prog[64];                     /* started in Firefox's place */
#endif

u32 webopen_firefox(void) { static u32 s; if (!s) s = wl_prog_installed("firefox-esr"); return s; }
bool webopen_is_firefox(void) { return !shellprefs_own_browser() && webopen_firefox(); }
bool webopen_starting(void) { return s_starting; }
void webopen_session_end(void) { u64 f = lx_irq_save(); s_nq = 0; s_starting = false; s_ses = s_closing = 0; lx_irq_restore(f); }

static bool wish(u8 kind, const char *s) {
    bool ok = kstrlen(s) < TEXT;
    u64 f = lx_irq_save();
    bool more = s[0] || (!s_starting && !s_nq);           /* it is on its way: no need to say so twice */
    if (ok && more && s_nq < WISHES) { s_q[s_nq].kind = kind; kstrcpy(s_q[s_nq++].s, s); } else if (more) ok = false;
    lx_irq_restore(f);
    if (!ok) serial_write("[browser] too many or too long: not opened\n");
    return ok;
}
void webopen(const char *text) { wish(W_OPEN, text ? text : ""); }
bool webopen_file(const char *path) { return webopen_is_firefox() && wish(W_FILE, path); }
void webopen_new_window(void) { wish(W_WINDOW, ""); }

/* The Firefox window to bring forward: the one in front, else one of this Flow, else any. */
static window_t *window(void) {
    window_t *best = 0; u32 ff = webopen_firefox(); int most = 0;
    for (int i = 0; ff && i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->app != APP_LINUX || w->prog != ff || w->anim_kind == WM_ANIM_CLOSE) continue;
        if (w->wl_close && timer_ms() - w->wl_close_at < 5000) continue;              /* about to go: what it is given now would go with it. Later: it asked something and stayed */
        int v = w->focused ? 4 : wm_on_current_desktop(w) ? w->minimized ? 2 : 3 : 1;
        if (v > most) { most = v; best = w; }
    }
    return best;
}
static void own(const wish_t *w) {
    if (w->kind == W_FILE) { fassoc_chooser_open(w->s); return; }                 /* it cannot show files */
    shell_launch_own(APP_BROWSER, "Browser");
    window_t *b = w->s[0] ? wm_find_app(APP_BROWSER) : 0;
    if (b) app_browser_open_url(b, w->s);
}
/* The first of those that wait becomes s_now. */
static bool next(void) {
    u64 f = lx_irq_save(); bool any = s_nq != 0;
    if (any) { s_now = s_q[0]; s_nq--; for (u32 i = 0; i < s_nq; i++) s_q[i] = s_q[i + 1]; }
    lx_irq_restore(f);
    return any;
}
/* w did not open in Firefox: neither will what waits behind it. */
static void fell(const wish_t *w, const char *why) {
    serial_write("[browser] Firefox did not start: "); serial_write(why); serial_write("\n");
    notify_push_ex(APP_BROWSER, "Firefox did not start", w->kind == W_FILE ? "Pick another app for the page." : "CareOS's own browser is open instead.", 0, 0, 0);
    own(w);
    while (next()) own(&s_now);
}
void webopen_tick(void) {
    char why[64]; u32 now = timer_ms();
    if (!s_starting && !s_nq) return;
    window_t *w = window();
    if (s_starting) {
        bool runs = linux_session_alive(s_ses), late = now - s_t0 > webopen_limit;
        if (!w && runs && !late && webopen_is_firefox()) return;
        s_starting = false;
        if (!w && (!runs || late)) {
            ksprintf(why, late ? "no window after %u ms" : "it ended after %u ms", now - s_t0);
            if (runs) linux_session_kill(s_ses);
            s_ses = 0; fell(&s_now, why); return;
        }
    }
    if (!s_nq) return;
    if (!w && s_ses && linux_session_alive(s_ses) && webopen_is_firefox()) {      /* its last window is gone, it is still tidying up */
        if (!s_closing) s_closing = now ? now : 1;
        if (now - s_closing < 10000) return;
    }
    s_closing = 0;
    if (!next()) return;

    if (s_now.kind != W_WINDOW && !webopen_is_firefox()) { own(&s_now); return; }
    bool here = w && wm_on_current_desktop(w);            /* one it has in another Flow stays there: this Flow gets its own */
    if (s_now.kind != W_WINDOW && here) { shell_show(w); if (!s_now.s[0]) return; }      /* in front first: that is where Firefox puts the page */
    static char url[TEXT * 3 + 32]; bool ok = true; u32 ses = 0;
    url[0] = 0;
    if (s_now.s[0]) ok = s_now.kind == W_FILE ? weburl_from_path(s_now.s, url, sizeof url) : weburl_from_text(s_now.s, url, sizeof url);
    if (!ok) return;                                      /* blanks only */
    int e = wl_prog_run(webopen_firefox(), w && !here && url[0] ? "--new-window" : 0, url[0] ? url : 0, &ses);
    if (e) { ksprintf(why, "error %d", e); fell(&s_now, why); return; }
    if (w) return;                                        /* the running one takes it over */
    s_starting = true; s_ses = ses; s_t0 = now;
    serial_write("[browser] Firefox starts\n");
}

/* ---- Universal Search ---- */
static void search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    static const char *const WORDS[] = { "CareOS Browser", "built-in browser", "web", 0 };
    i32 score = q->text[0] && webopen_is_firefox() ? us_match_any(q->text, WORDS) : 0;
    if (score <= 0) return;
    us_result_t r; us_result_init(&r, US_K_APP);
    us_set(r.title, sizeof r.title, "CareOS Browser"); us_set(r.subtitle, sizeof r.subtitle, "The small browser CareOS brings along");
    r.score = score / 2; r.id = (u32)APP_BROWSER + 1u;
    us_emit(out, &r);
}
static bool activate(const us_result_t *r, u32 act, void *ctx) { (void)r; (void)act; (void)ctx; shell_launch_own(APP_BROWSER, "Browser"); return true; }
void webopen_register(void) { us_register_provider(&(us_provider_t){ "own-browser", US_K_APP, 60, search, activate, NULL }); }
