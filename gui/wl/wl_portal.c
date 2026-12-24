/* CareOS gui/wl/wl_portal.c -- "choose a file" and "save as" in a Linux program
 * open CareOS's own picker. The program asks on its message bus
 * (kernel/linux/portal.h); CareOS's folders are /careos/... to it. */
#include "wl_careos.h"
#include "pickfile.h"
#include "../../kernel/linux/portal.h"
#include "../../kernel/linux/lx_kio.h"
#include "../../kernel/linux/lx_dl.h"
#include "../../kernel/linux/lx_sock.h"

#define ASKS 4
static struct lx_sock *s_bus; static char s_path[64]; static u32 s_uid, s_try;
static po_ask_t s_ask[ASKS]; static u32 s_n; static u32 s_shown;       /* the one the picker is open for */

static i64 o_send(const u8 *b, u32 n) { return s_bus ? lxk_send(s_bus, b, n, 0, 0) : -1; }
static void o_ask(const po_ask_t *a) { if (s_n < ASKS) s_ask[s_n++] = *a; else po_answer(a->id, 0); }
static void o_gone(u32 id) {
    if (id == s_shown) s_shown = 0;
    for (u32 i = 0; i < s_n; i++) if (s_ask[i].id == id) { for (u32 k = i + 1; k < s_n; k++) s_ask[k - 1] = s_ask[k]; s_n--; return; }
}
static const po_ops_t OPS = { o_send, o_ask, o_gone };

static void hang_up(void) { if (s_bus) lxk_close(s_bus); s_bus = 0; s_n = s_shown = 0; }
static void pump(void) {
    static u8 b[4096];
    for (u32 k = 0; s_bus && k < 64; k++) {
        lx_fd_t *f = 0; u32 nf = 0;
        i64 r = lxk_recv(s_bus, b, sizeof b, &f, &nf);
        if (f) lx_fds_release(f, nf);
        if (r > 0) po_input(b, (u32)r);
        if (r < 0 || po_dead()) { hang_up(); return; }
        if (!r) break;
    }
    po_run();
}
static void call(void) {
    s_try = timer_ms();
    if (!(s_bus = lxk_connect(s_path, s_uid, s_uid))) return;
    po_start(&OPS, s_uid);
}
/* Programs look once, as they start: wait until it can be found. */
void wl_portal_start(const char *bus, u32 uid) {
    hang_up();
    kstrncpy(s_path, bus, sizeof s_path - 1); s_uid = uid;
    call();
    for (u32 t0 = timer_ms(); s_bus && !po_ready() && timer_ms() - t0 < 1000;) { task_sleep_until(timer_ms() + 4); pump(); }
    if (!s_bus || !po_ready()) serial_write("[linux] the file picker is not on the bus\n");
}
void wl_portal_stop(void) { hang_up(); s_path[0] = 0; }

static bool over(void) {
    wl_win_pump();                                          /* programs go on meanwhile */
    pump();
    return !s_shown || !user_session_active();
}
static void show(const po_ask_t *a) {
    static char got[8192], out[8192 + 32 * 8]; char home[96], dir[FS_PATH_MAX]; const char *u = user_current_name();
    static char s_last[FS_PATH_MAX];                        /* where the last file was: the next one is likely there, too */
    s_shown = a->id;
    ksprintf(home, "/home/%s", u && kstrlen(u) < 40 ? u : "");
    ksprintf(dir, "%s/%s", home, a->save ? "Downloads" : "Pictures");
    if (!a->save && s_last[0] && !kstrncmp(s_last, home, (u32)kstrlen(home))) kstrcpy(dir, s_last);
    else if (!a->save && !po_fits(a->pats, "x.png", "image/png")) kstrcpy(dir, home);
    bool ours = !kstrncmp(a->at, "/careos/home/", 13) && kstrlen(a->at) < FS_PATH_MAX;      /* it works in CareOS's folders */
    if (ours) { fs_node_t *d = vfs_resolve_path(a->at + 7); if (d && d->type == FS_DIR) kstrcpy(dir, a->at + 7); else ours = false; }
    static char title[64]; u32 tn = 0;                      /* "File Upload - what the page is called - Mozilla Firefox": the first part will do */
    for (const char *t = a->title; *t && tn < sizeof title - 1 && !(t != a->title && t[0] == ' ' && (t[1] == '-' || (u8)t[1] == 0xE2)); t++) title[tn++] = *t;
    title[tn] = 0;
    const pick_t p = { .title = title, .accept = a->accept, .dir = dir, .name = a->name, .pats = a->pats, .kind = a->kind, .save = a->save, .many = a->many, .folder = a->folder, .over = over };
    bool ok = pickfile(&p, got, sizeof got);
    u32 id = a->id;
    if (!s_shown) return;                                   /* it does not wait any more */
    s_shown = 0;
    out[0] = 0;
    if (ok && !a->save) {
        u32 n = 0;
        for (const char *q = got; *q && n + FS_PATH_MAX + 16 < sizeof out;) { kmemcpy(out + n, "/careos", 7); n += 7; while (*q && *q != '\n') out[n++] = *q++; if (*q) out[n++] = *q++; }
        out[n] = 0;
        u32 e = 0; for (u32 i = 0; got[i] && got[i] != '\n'; i++) if (got[i] == '/') e = i;
        if (!a->folder && e && e < sizeof s_last) { kmemcpy(s_last, got, e); s_last[e] = 0; }
    } else if (ok && ours && !kstrncmp(got, home, (u32)kstrlen(home)) && got[kstrlen(home)] == '/') {      /* it saves there itself */
        ksprintf(out, "/careos%s", got);
    } else if (ok) {
        char *s = kstrrchr(got, '/');
        if (s) { *s = 0; if (!lx_dl_save(s_uid, got[0] ? got : "/", s + 1, out, sizeof out)) { out[0] = 0; notify_push_ex(APP_NONE, "Not saved", "There is no Linux disk to save through.", 0, 0, 0); } }
    }
#ifdef CAREOS_QA_WL
    serial_write("[wl-qa] picked: "); serial_write(out[0] ? out : "nothing"); serial_write("\n");
#endif
    po_answer(id, out[0] ? out : 0);
}
void wl_portal_tick(void) {
    if (!s_path[0]) return;
    if (!s_bus && timer_ms() - s_try > 2000) call();
    pump();
    if (!s_n || s_shown || !user_session_active()) return;
    static po_ask_t a; a = s_ask[0];
    for (u32 k = 1; k < s_n; k++) s_ask[k - 1] = s_ask[k];
    s_n--;
    show(&a);
}
