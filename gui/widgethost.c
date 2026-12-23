/* gui/widgethost.c -- see widgethost.h.
 *
 * The compositor calls widgethost_tick() before each frame. It asks the sources what
 * has changed (wsource.c) and, if a widget shows any of it, has run() do the work in
 * CareShell: read files, run scripts, lay out, draw. What comes back is a picture
 * and the box in it that is new. */
#include "widgethost.h"
#include "wdraw.h"
#include "wsource.h"
#include "careshell.h"
#include "damage.h"
#include "perf.h"
#include "klog.h"
#include "fassoc.h"
#include "shellprefs.h"
#include "theme.h"
#include "pip/pip_chat.h"
#include "../apps/media_play.h"
#include "../kernel/carevm.h"
#include "../include/audio_mixer.h"

extern u8 _binary_widgets_builtin_bundle_start[];
extern u8 _binary_widgets_builtin_bundle_end[];
void shell_launch(app_id_t app, const char *name);             /* gui/taskbar.c */
const char *shell_app_name(app_id_t app);

#define SYS_DIR     "/system/widgets"
#define PATCH_PAD   24                  /* so a widget may grow a little without the desktop being made again */
#define SETTLE_MS   100u                /* after the last change to a file, before it is read */
#define SCRIPT_STEPS 20000u
#define SCRIPT_BYTES 65536u
#define STATE_MAX   16
#define EVENT_MAX   8
#define TYPED_MAX   96

/* A widget that is on. */
typedef struct {
    cw_t w;
    cw_scene_t scene[2]; u32 cur;
    cv_vm *vm;
    u32 used;                           /* its sources, one bit each */
    bool want, fresh;                   /* work it out again; nothing drawn yet */
    i32 again;                          /* this item looks different though nothing it shows changed (hover, typing), -1 */
    cw_budget_t time;
    u32 draws, sum_us;
    u8  role, anchor; i32 mt, mr, mb, ml;
    rect_t r;                           /* on the screen */
    u32 *px;                            /* its picture, r.w x r.h */
    rect_t patch; u32 *clean;           /* below the windows: the desktop without widgets around it */
    rect_t dirty;                       /* new since the compositor last looked, on the screen */
    bool moved;
    u32 told_ms;
    struct { char name[24]; cw_val v; } state[STATE_MAX];
    wimg_t img[WIMG_MAX];
} live_t;

typedef struct {
    char name[32], path[96];
    bool user, seen, on, paused;
    u32  hash;                          /* of the file as it was last read, 0: never */
    char err[112]; u32 err_line;
    live_t *g;
} entry_t;

static entry_t s_e[WH_MAX];
static u32  s_n;
static char s_user[32];
static bool s_scan = true, s_spatial, s_up;
static u32  s_changes, s_change_ms, s_first_ms, s_pending;
static u32  s_missed;                   /* sources that changed while a file was being read */
static rect_t s_free;
static volatile int s_running = -1;     /* whose turn it is, should the shell not come back */

typedef struct { int e; i16 node, prop, row; cw_val v; } event_t;
static event_t s_ev[EVENT_MAX];
static u32 s_nev;

static struct { int e, item; } s_hover = { -1, -1 }, s_drag = { -1, -1 };
static struct { int e; i16 node, row; } s_focus = { -1, -1, -1 };
static char s_typed[TYPED_MAX];
static bool s_focus_click;

static bool below(const live_t *g) { return g->role == LAYER_BACKGROUND || g->role == LAYER_BOTTOM; }
static cw_scene_t *shown(live_t *g) { return &g->scene[g->cur]; }
static rect_t join(rect_t a, rect_t b) {
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    i32 x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y, x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}
static rect_t cut(rect_t a, rect_t b) {
    i32 x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y, x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
}
static bool holds(rect_t a, rect_t b) { return b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h; }
static rect_t screen(void) { return rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H); }

/* ---- Files --------------------------------------------------------------------------- */
static void home_dir(char *out) { ksprintf(out, "/home/%s/Widgets", user_current_name()); }

void widgethost_start(void) {
    /* widgets/builtin.bundle: "=== name" and the file, one after the other (Makefile). */
    const char *b = (const char *)_binary_widgets_builtin_bundle_start, *end = (const char *)_binary_widgets_builtin_bundle_end;
    fs_node_t *sys = vfs_find(vfs_root(), "system");
    if (!sys) sys = vfs_mkdir(vfs_root(), "system");
    fs_node_t *dir = sys ? vfs_find(sys, "widgets") : NULL;
    if (sys && !dir) dir = vfs_mkdir(sys, "widgets");
    while (dir && b + 4 < end && !kstrncmp(b, "=== ", 4)) {
        char name[48]; u32 k = 0;
        for (b += 4; b < end && *b != '\n' && k < 38; b++) name[k++] = *b;
        name[k] = 0; kstrcat(name, ".cwidget");
        while (b < end && *b++ != '\n') { }
        const char *from = b;
        while (b < end && !(b + 4 < end && !kstrncmp(b, "=== ", 4) && b[-1] == '\n')) b++;
        fs_node_t *f = vfs_find(dir, name);
        if (!f) f = vfs_mkfile(dir, name);
        if (f) vfs_write(f, from, (u32)(b - from));
    }
    s_up = true;
}

/* ~/.widgets: "name on" or "name off" for each one the user decided about. 1, 0, -1: did not. */
static int choice(const char *name) {
    fs_node_t *f = carehub_home_file(".widgets", false);
    if (!f) return -1;
    const char *s = vfs_file_str(f); u32 n = (u32)kstrlen(name);
    while (*s) {
        if (!kstrncmp(s, name, n) && s[n] == ' ') return !kstrncmp(s + n + 1, "on", 2);
        while (*s && *s++ != '\n') { }
    }
    return -1;
}
static void choose(const char *name, bool on) {
    static char out[2048];
    u32 o = 0, n = (u32)kstrlen(name);
    fs_node_t *f = carehub_home_file(".widgets", false);
    for (const char *s = f ? vfs_file_str(f) : ""; *s;) {
        const char *e = s; while (*e && *e != '\n') e++;
        bool mine = !kstrncmp(s, name, n) && s[n] == ' ';
        if (!mine && e > s && o + (u32)(e - s) + 1 < sizeof out - 48) { kmemcpy(out + o, s, (size_t)(e - s)); o += (u32)(e - s); out[o++] = '\n'; }
        s = *e ? e + 1 : e;
    }
    o += (u32)ksprintf(out + o, "%s %s\n", name, on ? "on" : "off");
    home_file_write_atomic(".widgets", out, o);
}
/* Their own files show up as soon as they are there. Of the built-in ones the clock
 * belongs to the spatial desktop; the classic one stays as it was. */
static bool wanted(const entry_t *e) {
    int c = choice(e->name);
    return c >= 0 ? c == 1 : e->user || (s_spatial && !kstrcmp(e->name, "clock"));
}

static void toast(const char *s) { notify_push("Widgets", s, g_theme->warning); }
static void tell(entry_t *e) {
    char b[200];
    if (e->err_line) ksprintf(b, "%s.cwidget, line %u: %s", e->name, e->err_line, e->err); else ksprintf(b, "%s: %s", e->name, e->err);
    b[126] = 0;
    careshell_post_text(toast, b);
    klog(KLOG_NOTICE, "widget", "%s", b);
}

static void let_go(live_t *g) {
    if (!g) return;
    if (g->vm) cv_free(g->vm);
    if (g->px) kfree(g->px);
    if (g->clean) kfree(g->clean);
    wdraw_drop(g->img);
    kfree(g);
}
/* Takes a widget off the desktop. */
static void put_away(entry_t *e) {
    if (!e->g) return;
    int i = (int)(e - s_e);
    if (e->g->px) { if (below(e->g)) gfx_desktop_cache_invalidate(); gui_damage(e->g->r.x, e->g->r.y, e->g->r.w, e->g->r.h); }
    let_go(e->g); e->g = NULL;
    if (s_hover.e == i) s_hover.e = -1;
    if (s_drag.e == i) s_drag.e = -1;
    if (s_focus.e == i) s_focus.e = -1;
}

/* ---- What a widget can read ------------------------------------------------------------- */
static bool get(void *u, const char *name, i32 index, const char *field, cw_val *o) {
    live_t *g = (live_t *)u;
    if (!kstrncmp(name, "state.", 6)) {
        for (u32 i = 0; i < STATE_MAX; i++) if (g->state[i].name[0] && !kstrcmp(g->state[i].name, name + 6)) { *o = g->state[i].v; return true; }
        cw_set_text(o, "");
        return true;
    }
    return wsource_get(name, index, field, o);
}
typedef struct { live_t *g; const char *bad; char what[72]; } names_t;
static bool known(void *u, const char *name, const char *field) {
    names_t *n = (names_t *)u;
    int s = !kstrncmp(name, "state.", 6) && name[6] ? WS_STATE : wsource_of(name, field);
    if (s >= 0) { n->g->used |= 1u << s; return true; }
    ksprintf(n->what, "%s%s%s", name, field[0] ? "." : "", field);
    n->bad = n->what;
    return false;
}

/* ---- What a script can do ------------------------------------------------------------------
 * Only this. What reaches beyond the widget is done by the compositor, afterwards. */
static live_t *self(cv_vm *vm) { return (live_t *)cv_host(vm); }
static i32 arg_num(const cv_val *a, u32 n, u32 i) { return i < n && a[i].t == CV_INT ? a[i].i : 0; }
static void do_volume(u32 v, u32 b) { (void)b; audio_master_set((u8)(v > 100 ? 100 : v)); if (v) audio_master_set_muted(false); }
static void do_mute(u32 a, u32 b)   { (void)a; (void)b; audio_master_set_muted(!audio_master_muted()); }
static void do_media(u32 a, u32 b)  { (void)a; (void)b; media_toggle_pause(); }
static void do_seek(u32 s, u32 b)   { (void)b; media_seek_ms(s * 1000u); }
static void do_flow(u32 d, u32 b)   { (void)b; if (d < wm_desktop_count()) wm_switch_desktop(d); }
static void do_app(u32 a, u32 b)    { (void)b; shell_launch((app_id_t)a, shell_app_name((app_id_t)a)); }
static void do_dismiss(u32 i, u32 b) { (void)b; notify_dismiss(i); }
static void do_notify(const char *s) { notify_push("Widget", s, g_theme->ac); }

static bool n_get(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    cw_val v; const char *name = n ? cv_cstr(a[0]) : "", *field = n > 2 ? cv_cstr(a[2]) : "";
    bool idx = n > 1 && a[1].t == CV_INT;
    if (kstrncmp(name, "state.", 6) && wsource_of(name, field) < 0) return cv_fail(vm, "get: there is no such name");
    if (!get(self(vm), name, idx ? a[1].i : -1, field, &v)) { *r = cv_nil(); return true; }
    *r = v.text ? cv_str(vm, v.s, (u32)kstrlen(v.s)) : cv_int(v.num);
    return true;
}
static bool n_set(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    live_t *g = self(vm); const char *name = n ? cv_cstr(a[0]) : "";
    (void)r;
    if (!name[0] || kstrlen(name) >= sizeof g->state[0].name || n < 2) return cv_fail(vm, "set needs a short name and a value");
    int at = -1;
    for (int i = STATE_MAX - 1; i >= 0; i--) { if (!kstrcmp(g->state[i].name, name)) { at = i; break; } if (!g->state[i].name[0]) at = i; }
    if (at < 0) return cv_fail(vm, "set: a widget can keep 16 values");
    kstrcpy(g->state[at].name, name);
    if (a[1].t == CV_INT) cw_set_num(&g->state[at].v, a[1].i); else cw_set_text(&g->state[at].v, cv_cstr(a[1]));
    g->want = true;
    return true;
}
static bool n_volume(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)  { (void)vm; (void)r; i32 v = arg_num(a, n, 0); careshell_post(do_volume, v < 0 ? 0 : (u32)v, 0); return true; }
static bool n_mute(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)    { (void)vm; (void)a; (void)n; (void)r; careshell_post(do_mute, 0, 0); return true; }
static bool n_media(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)   { (void)vm; (void)a; (void)n; (void)r; careshell_post(do_media, 0, 0); return true; }
static bool n_seek(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)    { (void)vm; (void)r; i32 v = arg_num(a, n, 0); careshell_post(do_seek, v < 0 ? 0 : (u32)v, 0); return true; }
static bool n_flow(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)    { (void)vm; (void)r; careshell_post(do_flow, (u32)arg_num(a, n, 0), 0); return true; }
static bool n_dismiss(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)vm; (void)r; u32 id = wsource_note_id((u32)arg_num(a, n, 0)); if (id) careshell_post(do_dismiss, id, 0); return true; }
static bool n_notify(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    live_t *g = self(vm); (void)r;
    if (!n || (g->told_ms && timer_ms() - g->told_ms < 2000u)) return true;      /* not a flood of them */
    g->told_ms = timer_ms() | 1u;
    careshell_post_text(do_notify, cv_cstr(a[0]));
    return true;
}
static bool n_ask(cv_vm *vm, const cv_val *a, u32 n, cv_val *r)     { (void)vm; (void)r; if (n && cv_cstr(a[0])[0]) careshell_post_text(pip_chat_submit, cv_cstr(a[0])); return true; }
static bool n_launch(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    const char *want = n ? cv_cstr(a[0]) : ""; (void)r;
    for (u32 i = 1; i <= APP_CALENDAR; i++) {
        const char *s = shell_app_name((app_id_t)i); u32 k = 0;
        while (s[k] && want[k] && (s[k] | 32) == (want[k] | 32)) k++;
        if (!s[k] && !want[k] && kstrcmp(s, "App")) { careshell_post(do_app, i, 0); return true; }
    }
    return cv_fail(vm, "launch: there is no such app");
}
static const struct { const char *name; cv_native_fn fn; const char *sig; } NATIVE[] = {
    { "get", n_get, "get(name)" }, { "set", n_set, "set(name, value)" }, { "launch", n_launch, "launch(app)" }, { "flow", n_flow, "flow(i)" },
    { "volume", n_volume, "volume(percent)" }, { "mute", n_mute, "mute()" }, { "media_toggle", n_media, "media_toggle()" }, { "media_seek", n_seek, "media_seek(seconds)" },
    { "notify", n_notify, "notify(text)" }, { "dismiss", n_dismiss, "dismiss(i)" }, { "pip_ask", n_ask, "pip_ask(text)" },
};

/* Where in the file a line of the script is: the events come after it, a line each. */
static u32 script_line(const cw_t *w, u32 line) {
    u32 own = 1;
    const char *s = w->pool + w->script, *ev = NULL;
    for (const char *p = s; *p; p++) if (!kstrncmp(p, "\nfunc on_", 9)) { ev = p; break; }
    for (const char *p = s; *p && p != ev; p++) own += *p == '\n';
    if (line <= own) return w->script_line + line - 1;
    for (u32 i = 0, k = own; i < w->nn; i++) for (int e = CP_ON_CLICK; e <= CP_ON_TICK; e++) if (w->n[i].prop[e] >= 0 && ++k == line) return w->n[i].line;
    return 0;
}
static void script_error(entry_t *e, live_t *g) {
    kstrncpy(e->err, cv_error(g->vm), sizeof e->err - 1);
    e->err_line = cv_error_line(g->vm) ? script_line(&g->w, cv_error_line(g->vm)) : 0;
}

/* ---- Reading a file -------------------------------------------------------------------------
 * The new version replaces the old one only if there is nothing wrong with it. */
static void load(entry_t *e, const char *src, u32 len) {
    live_t *g = (live_t *)kmalloc(sizeof *g);
    e->err[0] = 0; e->err_line = 0;
    if (!g) { kstrcpy(e->err, "there is no memory for it"); tell(e); return; }
    kmemset(g, 0, sizeof *g);
    g->again = -1; g->want = g->fresh = true;
    if (!cw_parse(&g->w, src, len)) { kstrcpy(e->err, g->w.err); e->err_line = g->w.err_line; }
    else {
        names_t n = { g, NULL, "" };
        u32 line = cw_names(&g->w, known, &n);
        if (n.bad) { ksprintf(e->err, "there is no ${%s}", n.bad); e->err_line = line; }
    }
    if (!e->err[0] && g->w.script) {
        g->vm = cv_new(g);
        if (!g->vm) kstrcpy(e->err, "there is no memory for its script");
        else {
            for (u32 i = 0; i < sizeof NATIVE / sizeof NATIVE[0]; i++) cv_register(g->vm, NATIVE[i].name, NATIVE[i].fn, NATIVE[i].sig);
            cv_set_limits(g->vm, SCRIPT_STEPS, SCRIPT_BYTES);
            const char *s = g->w.pool + g->w.script;
            if (e->g) kmemcpy(g->state, e->g->state, sizeof g->state);          /* what it had kept stays */
            if (!cv_load(g->vm, s, (u32)kstrlen(s)) || !cv_run(g->vm)) script_error(e, g);
        }
    }
    if (e->err[0]) { let_go(g); tell(e); return; }
    g->used |= 1u << WS_THEME;                                                  /* everything has some colour */
    s_missed |= wsource_poll(g->used, timer_ms());                              /* its first values */
    if (e->g) put_away(e);
    e->g = g; e->paused = false;
    char b[96]; ksprintf(b, "[widget] %s: read, %u elements, %u values\n", e->name, g->w.nn, g->w.ne); serial_write(b);
}

static void scan_dir(const char *dir, bool user) {
    fs_node_t *d = vfs_resolve_path(dir);
    if (!d || d->type != FS_DIR) return;
    if (d->inode_num && !d->children_loaded) vfs_find(d, ".");                 /* reads the folder */
    for (u32 i = 0; i < d->child_count; i++) {
        fs_node_t *f = d->children[i]; u32 n = (u32)kstrlen(f->name);
        if (f->type != FS_FILE || n <= 8 || n >= 8 + sizeof s_e[0].name || kstrcmp(f->name + n - 8, ".cwidget") || f->name[0] == '.') continue;
        char name[32]; kmemcpy(name, f->name, n - 8); name[n - 8] = 0;
        int at = widgethost_find(name);
        if (at < 0) {
            if (s_n == WH_MAX) continue;
            at = (int)s_n++;
            kmemset(&s_e[at], 0, sizeof s_e[0]);
            kstrcpy(s_e[at].name, name);
        }
        entry_t *e = &s_e[at];
        if (e->seen && e->user && !user) continue;                             /* their own one goes first */
        if (e->user != user) e->hash = 0;
        e->user = user; e->seen = true;
        ksprintf(e->path, "%s/%s", dir, f->name);
    }
}
static void scan(void) {
    static char buf[CW_FILE_MAX + 2];
    char home[96]; home_dir(home);
    for (u32 i = 0; i < s_n; i++) if (!s_e[i].seen && !s_e[i].g) {              /* gone since the last time: the rest move up */
        for (u32 k = i--; k + 1 < s_n; k++) s_e[k] = s_e[k + 1];
        s_n--; s_nev = 0;
        s_hover.e = s_drag.e = s_focus.e = -1;
    }
    for (u32 i = 0; i < s_n; i++) s_e[i].seen = false;
    scan_dir(home, true);
    scan_dir(SYS_DIR, false);
    for (u32 i = 0; i < s_n; i++) {
        entry_t *e = &s_e[i];
        e->on = e->seen && wanted(e);
        if (!e->on) { put_away(e); e->hash = 0; e->err[0] = 0; e->paused = false; continue; }
        fs_node_t *f = vfs_resolve_path(e->path);
        int n = f ? vfs_read(f, buf, sizeof buf - 1) : -1;
        if (n < 0) continue;
        u32 h = 2166136261u;
        for (int k = 0; k < n; k++) h = (h ^ (u8)buf[k]) * 16777619u;
        h |= 1u;
        if (h == e->hash) continue;
        e->hash = h; buf[n] = 0;
        s_running = (int)i;
        load(e, buf, (u32)n);
        s_running = -1;
    }
}

/* ---- Working a widget out and drawing it ------------------------------------------------------ */
static void where(live_t *g) {
    cw_val v; i32 m[4] = { 0, 0, 0, 0 }; u32 k = 0;
    const cw_node_t *N = &g->w.n[0];
    g->role = LAYER_BACKGROUND; g->anchor = 0;
    if (N->prop[CP_LAYER] >= 0) {
        cw_eval(&g->w, N->prop[CP_LAYER], -1, get, g, &v);
        g->role = !kstrcmp(v.s, "overlay") ? LAYER_OVERLAY : !kstrcmp(v.s, "top") ? LAYER_TOP : !kstrcmp(v.s, "bottom") ? LAYER_BOTTOM : LAYER_BACKGROUND;
    }
    if (N->prop[CP_ANCHOR] >= 0) {
        static const struct { const char *s; u8 at; } A[] = { { "top", LAYER_AT_TOP }, { "bottom", LAYER_AT_BOTTOM }, { "left", LAYER_AT_LEFT }, { "right", LAYER_AT_RIGHT } };
        cw_eval(&g->w, N->prop[CP_ANCHOR], -1, get, g, &v);
        for (const char *s = v.s; *s; s++) for (u32 i = 0; i < 4; i++) if (!kstrncmp(s, A[i].s, kstrlen(A[i].s))) g->anchor |= A[i].at;
    }
    if (N->prop[CP_MARGIN] >= 0) {
        cw_eval(&g->w, N->prop[CP_MARGIN], -1, get, g, &v);
        if (!v.text) m[k++] = v.num;
        for (const char *s = v.s; *s && k < 4;) {
            cw_val one;
            while (*s == ' ') s++;
            if (!*s) break;
            cw_set_text(&one, s); m[k++] = cw_num(&one);
            while (*s && *s != ' ') s++;
        }
    }
    if (k == 1) m[1] = m[2] = m[3] = m[0];
    if (k == 2 || k == 3) { m[2] = m[0]; m[3] = m[1]; }
    for (u32 i = 0; i < 4; i++) m[i] = m[i] < 0 ? 0 : m[i] > 4000 ? 4000 : m[i];
    g->mt = m[0]; g->mr = m[1]; g->mb = m[2]; g->ml = m[3];
}
static rect_t room(const live_t *g) { return g->role == LAYER_OVERLAY ? screen() : s_free; }

static void work(int i) {
    entry_t *e = &s_e[i]; live_t *g = e->g;
    u64 t0 = perf_now_us();
    bool was_below = below(g);
    rect_t f;
    cw_scene_t *now = &g->scene[!g->cur], *old = shown(g);
    g->want = false;
    where(g);
    f = room(g);
    cw_layout(&g->w, now, f.w - g->ml - g->mr, f.h - g->mt - g->mb, get, wdraw_measure, g);
    layer_t l = { .on = true, .input = true, .role = g->role, .anchor = g->anchor, .w = now->w, .h = now->h, .mt = g->mt, .mr = g->mr, .mb = g->mb, .ml = g->ml };
    layer_rect_t at = layer_place(&l, f.w, f.h);
    rect_t r = cut(rect_make(f.x + at.x, f.y + at.y, now->w, now->h), screen()), box = { 0, 0, 0, 0 };
    if (r.w < now->w || r.h < now->h) { now->w = r.w; now->h = r.h; }           /* margins that push it off the screen */

    if (g->px && (r.w != g->r.w || r.h != g->r.h)) { kfree(g->px); g->px = NULL; }
    if (!g->px && r.w > 0 && r.h > 0) {
        g->px = (u32 *)kmalloc((size_t)(u32)r.w * (u32)r.h * 4u);
        if (!g->px) return;
        kmemset(g->px, 0, (size_t)(u32)r.w * (u32)r.h * 4u);
        box = rect_make(0, 0, r.w, r.h);
    } else if (g->fresh) box = rect_make(0, 0, r.w, r.h);
    else {
        i32 bx, by, bw, bh;
        if (cw_diff(old, now, &bx, &by, &bw, &bh)) box = rect_make(bx, by, bw, bh);
        if (g->again >= 0 && g->again < (i32)now->n) { const cw_item_t *t = &now->it[g->again]; box = join(box, rect_make(t->x, t->y, t->w, t->h)); }
    }
    g->again = -1;
    u32 load_us = 0;
    if (box.w > 0 && box.h > 0 && g->px) {
        int focus = -1;
        if (s_focus.e == i) for (u32 k = 0; k < now->n; k++) if (now->it[k].node == s_focus.node && now->it[k].row == s_focus.row) focus = (int)k;
        wdraw_t d = { now, s_hover.e == i ? s_hover.item : -1, focus, s_typed, g->img, 0 };
        /* A rounded edge or a shadow may reach a pixel over its box, a letter as much as an eighth of its height. */
        i32 over = 1 + box.h / 8;
        box = rect_make(box.x - over, box.y - over, box.w + 2 * over, box.h + 2 * over);
        wdraw_box(&d, box, g->px);
        load_us = d.load_us;
        box = cut(box, rect_make(0, 0, r.w, r.h));
        g->dirty = join(g->dirty, rect_make(r.x + box.x, r.y + box.y, box.w, box.h));
    }
    if (r.x != g->r.x || r.y != g->r.y || r.w != g->r.w || r.h != g->r.h || (was_below != below(g) && !g->fresh)) {
        g->dirty = join(join(g->dirty, g->r), r);
        g->moved = true;
    }
    g->r = r; g->cur = !g->cur; g->fresh = false;
    u32 us = (u32)(perf_now_us() - t0) - load_us;
    g->draws++; g->sum_us += us;
    if (cw_spent(&g->time, us)) {
        e->paused = true;
        ksprintf(e->err, "paused: it takes %u.%u ms each time", us / 1000, us / 100 % 10); e->err_line = 0;
        tell(e);
    }
}

static void happen(const event_t *v) {
    entry_t *e = &s_e[v->e]; live_t *g = e->g;
    if (!g || !g->vm || e->paused || !cw_has(&g->w, v->node, (cw_prop_t)v->prop)) return;
    char fn[32]; ksprintf(fn, "on_%d_%d", (int)v->node, (int)v->prop);
    cv_val a[2] = { v->v.text ? cv_str(g->vm, v->v.s, (u32)kstrlen(v->v.s)) : cv_int(v->v.num), cv_int(v->row < 0 ? 0 : v->row) }, ret;
    u64 t0 = perf_now_us();
    bool ok = cv_call(g->vm, fn, a, 2, &ret);
    u32 us = (u32)(perf_now_us() - t0);
    if (!ok) { script_error(e, g); e->paused = true; tell(e); return; }         /* it would fail again and again */
    if (cw_spent(&g->time, us)) { e->paused = true; ksprintf(e->err, "paused: its script takes %u ms", us / 1000); e->err_line = 0; tell(e); }
}

/* In CareShell. */
static void run(void *a) {
    (void)a;
    if (s_scan) { s_scan = false; scan(); }
    for (u32 i = 0; i < s_nev; i++) { s_running = s_ev[i].e; happen(&s_ev[i]); }
    s_nev = 0;
    for (u32 i = 0; i < s_n; i++) {
        if (!s_e[i].g || !s_e[i].g->want || s_e[i].paused) continue;
        s_running = (int)i;
        work((int)i);
    }
    s_running = -1;
}

/* ---- On the desktop ----------------------------------------------------------------------------- */
static void blend(const live_t *g) { if (g->px) gfx_blend_argb(g->r.x, g->r.y, g->px, g->r.w, g->r.h); }
static void each(u8 role) { for (u32 i = 0; i < s_n; i++) if (s_e[i].g && s_e[i].g->role == role) blend(s_e[i].g); }

void widgethost_bake(void) {
    if (!gfx_frame_partial())
        for (u32 i = 0; i < s_n; i++) {
            live_t *g = s_e[i].g;
            if (!g || !below(g) || !g->px) continue;
            rect_t p = cut(rect_make(g->r.x - PATCH_PAD, g->r.y - PATCH_PAD, g->r.w + 2 * PATCH_PAD, g->r.h + 2 * PATCH_PAD), screen());
            if (!g->clean || p.w != g->patch.w || p.h != g->patch.h) {
                if (g->clean) kfree(g->clean);
                g->clean = (u32 *)kmalloc((size_t)(u32)p.w * (u32)p.h * 4u);
            }
            g->patch = p;
            if (g->clean) gfx_snapshot_rect(p.x, p.y, p.w, p.h, g->clean);
        }
    each(LAYER_BACKGROUND); each(LAYER_BOTTOM);
}
void widgethost_draw(bool overlay) { each(overlay ? LAYER_OVERLAY : LAYER_TOP); }

/* The desktop picture, where g has changed: the desktop as it is without widgets, then every widget there. */
static bool mend(live_t *g) {
    rect_t b = g->dirty;
    if (!gfx_desktop_cache_valid() || !g->clean || !holds(g->patch, b)) return false;
    u32 *px = (u32 *)kmalloc((size_t)(u32)b.w * (u32)b.h * 4u);
    if (!px) return false;
    for (i32 y = 0; y < b.h; y++) kmemcpy(px + (u32)(y * b.w), g->clean + (size_t)(u32)(b.y + y - g->patch.y) * (u32)g->patch.w + (u32)(b.x - g->patch.x), (size_t)(u32)b.w * 4u);
    gfx_buffer_t t = { px, (u32)b.w, (u32)b.h, (u32)b.w * 4u, b.x, b.y };
    gfx_ctx_t saved;
    gfx_target_begin(&t, &saved);
    each(LAYER_BACKGROUND); each(LAYER_BOTTOM);
    gfx_target_end(&saved);
    gfx_desktop_cache_put(b.x, b.y, b.w, b.h, px);
    kfree(px);
    return true;
}

/* Under windows on all sides: it can wait until some of it can be seen. */
static bool hidden(const live_t *g) { return below(g) && !g->fresh && !wm_backdrop_seen(g->r); }

static void hover(int e, int item);
static void blur(void) {
    if (s_focus.e < 0) return;
    live_t *g = s_e[s_focus.e].g;
    if (g) for (u32 k = 0; k < shown(g)->n; k++) if (shown(g)->it[k].node == s_focus.node && shown(g)->it[k].row == s_focus.row) { g->again = (i32)k; g->want = true; }
    s_focus.e = -1; s_typed[0] = 0;
}

int widgethost_tick(const mouse_t *m, u32 now) {
    static u32 beat, second;
    if (!s_up) return WH_IDLE;
    if (m->left_clicked && !s_focus_click) blur();
    s_focus_click = false;
    if (now / GUI_FRAME_MIN_MS == beat && !s_nev) return WH_IDLE;
    beat = now / GUI_FRAME_MIN_MS;
    if (s_hover.e >= 0 && s_drag.e < 0 && s_e[s_hover.e].g &&                   /* the pointer has gone to a window */
        (!rect_contains(s_e[s_hover.e].g->r, m->x, m->y) || (below(s_e[s_hover.e].g) && wm_pointer_owner(m->x, m->y)))) hover(-1, -1);

    /* Another user, another look of the desktop, another file. */
    if (kstrcmp(s_user, user_current_name())) {
        for (u32 i = 0; i < s_n; i++) put_away(&s_e[i]);
        s_n = 0; s_nev = 0; s_focus.e = s_hover.e = s_drag.e = -1;
        kstrncpy(s_user, user_current_name(), sizeof s_user - 1);
        wsource_forget();
        s_scan = true;
    }
    if (s_spatial != shellprefs_spatial()) { s_spatial = !s_spatial; s_scan = true; }
    u32 ch = vfs_changes();
    if (ch != s_changes) { if (!s_pending) s_first_ms = now; s_pending = 1; s_changes = ch; s_change_ms = now; }
    if (s_pending && (now - s_change_ms >= SETTLE_MS || now - s_first_ms >= 1000u)) { s_pending = 0; s_scan = true; }
    rect_t f = shell_free();
    bool room_new = f.x != s_free.x || f.y != s_free.y || f.w != s_free.w || f.h != s_free.h;
    s_free = f;

    u32 used = 0;
    for (u32 i = 0; i < s_n; i++) if (s_e[i].g && !s_e[i].paused) used |= s_e[i].g->used;
    u32 news = (used ? wsource_poll(used, now) : 0) | s_missed;
    s_missed = 0;
    bool tock = now - second >= 1000u, any = s_scan || s_nev;
    if (tock) second = now;
    for (u32 i = 0; i < s_n; i++) {
        live_t *g = s_e[i].g;
        if (!g || s_e[i].paused) continue;
        if ((g->used & news) || room_new) g->want = true;
        if (tock) for (u32 k = 0; k < g->w.nn && s_nev < EVENT_MAX; k++) if (g->w.n[k].prop[CP_ON_TICK] >= 0) {
            s_ev[s_nev] = (event_t){ .e = (int)i, .node = (i16)k, .prop = CP_ON_TICK, .row = -1 };
            cw_set_num(&s_ev[s_nev++].v, (i32)(now / 1000u));
            any = true;
        }
        if (g->want && !hidden(g)) any = true;
    }
    if (!any) return WH_IDLE;
    /* A widget under windows keeps its wish for later. */
    u32 later = 0;
    for (u32 i = 0; i < s_n; i++) if (s_e[i].g && s_e[i].g->want && hidden(s_e[i].g)) { later |= 1u << i; s_e[i].g->want = false; }
    if (!careshell_call(run, NULL)) {
        s_nev = 0;
        if (s_running >= 0) {
            entry_t *e = &s_e[s_running];
            /* Whatever it was in the middle of is left alone: its memory is lost, not used again. */
            e->g = NULL; e->paused = true; e->err_line = 0; kstrcpy(e->err, "stopped: the desktop's bars broke down while it was being drawn");
            s_running = s_hover.e = s_drag.e = s_focus.e = -1;
            gfx_desktop_cache_invalidate(); gui_damage_full();
            tell(e);
        }
    }
    careshell_flush();

    int out = WH_IDLE;
    for (u32 i = 0; i < s_n; i++) {
        live_t *g = s_e[i].g;
        if (!g) continue;
        if (later >> i & 1) g->want = true;
        if (g->dirty.w <= 0 || g->dirty.h <= 0) { g->moved = false; continue; }
        if (g->moved && s_hover.e == (int)i) s_hover.e = -1;
        if (out == WH_IDLE) out = WH_PART;
        if (below(g) && !mend(g)) { gfx_desktop_cache_invalidate(); out = WH_WHOLE; }
        else if (g->moved && !below(g) && g->clean) { kfree(g->clean); g->clean = NULL; gfx_desktop_cache_invalidate(); out = WH_WHOLE; }    /* it has come up from below the windows */
        gui_damage(g->dirty.x, g->dirty.y, g->dirty.w, g->dirty.h);
        g->dirty.w = g->dirty.h = 0; g->moved = false;
    }
    if (!gfx_desktop_cache_valid()) out = WH_WHOLE;
    else if (g_damage.n && out == WH_IDLE) out = WH_PART;                        /* one was put away */
    return out;
}

/* ---- The pointer and the keyboard ------------------------------------------------------------------ */
static void event(int e, int item, cw_prop_t prop, const cw_val *v) {
    const cw_item_t *t = &shown(s_e[e].g)->it[item];
    if (s_nev == EVENT_MAX || !cw_has(&s_e[e].g->w, t->node, prop)) return;
    s_ev[s_nev] = (event_t){ .e = e, .node = t->node, .prop = (i16)prop, .row = t->row };
    if (v) s_ev[s_nev].v = *v; else cw_set_num(&s_ev[s_nev].v, 0);
    s_nev++;
}
static void hover(int e, int item) {
    if (s_hover.e == e && s_hover.item == item) return;
    if (s_hover.e >= 0 && s_e[s_hover.e].g) { s_e[s_hover.e].g->again = s_hover.item; s_e[s_hover.e].g->want = true; }
    if (e >= 0) {
        live_t *g = s_e[e].g;
        if (e == s_hover.e) g->fresh = true;                                    /* two items of one widget change at once */
        g->again = item; g->want = true;
    }
    s_hover.e = e; s_hover.item = item;
}
bool widgethost_dragging(void) { return s_drag.e >= 0; }

static void slide(const mouse_t *m) {
    live_t *g = s_e[s_drag.e].g;
    if (!g || s_drag.item >= (int)shown(g)->n) { s_drag.e = -1; return; }
    const cw_item_t *t = &shown(g)->it[s_drag.item];
    static i32 last = -1;
    i32 v = cw_slider_at(t, m->x - g->r.x);
    if (m->left_clicked) last = -1;
    if (v != last && v != t->num) { cw_val n; cw_set_num(&n, v); event(s_drag.e, s_drag.item, CP_ON_CHANGE, &n); }
    last = v;
    if (!m->left) s_drag.e = -1;
}

bool widgethost_mouse(mouse_t *m, bool under) {
    if (s_drag.e >= 0) { slide(m); return true; }
    for (int role = under ? LAYER_BOTTOM : LAYER_OVERLAY; role >= (under ? LAYER_BACKGROUND : LAYER_TOP); role--)
        for (int i = (int)s_n - 1; i >= 0; i--) {
            live_t *g = s_e[i].g;
            if (!g || g->role != role || !g->px || s_e[i].paused || !rect_contains(g->r, m->x, m->y)) continue;
            i32 x = m->x - g->r.x, y = m->y - g->r.y;
            int it = cw_hit(&g->w, shown(g), x, y);
            if (it < 0) {
                if (under || g->px[(size_t)(u32)y * (u32)g->r.w + (u32)x] >> 24 < 64) continue;       /* see-through: for what is below */
                hover(-1, -1);
                return true;
            }
            hover(i, it);
            if (m->left_clicked) {
                const cw_item_t *t = &shown(g)->it[it];
                if (t->kind == CK_SLIDER) { s_drag.e = i; s_drag.item = it; slide(m); }
                else if (t->kind == CK_INPUT) {
                    if (s_focus.e != i || s_focus.node != t->node || s_focus.row != t->row) { blur(); s_focus.e = i; s_focus.node = t->node; s_focus.row = t->row; }
                    s_focus_click = true; g->again = it; g->want = true;
                } else event(i, it, CP_ON_CLICK, NULL);
            }
            return true;
        }
    if (s_hover.e >= 0 && s_e[s_hover.e].g && below(s_e[s_hover.e].g) == under) hover(-1, -1);
    return false;
}

bool widgethost_key(char c) {
    if (s_focus.e < 0) return false;
    live_t *g = s_e[s_focus.e].g;
    int it = -1;
    if (g) for (u32 k = 0; k < shown(g)->n; k++) if (shown(g)->it[k].node == s_focus.node && shown(g)->it[k].row == s_focus.row) it = (int)k;
    if (it < 0 || s_e[s_focus.e].paused) { s_focus.e = -1; return false; }
    u32 n = (u32)kstrlen(s_typed);
    if (c == 0x1B) { blur(); return true; }
    if (c == '\n' || c == '\r') {
        cw_val v; cw_set_text(&v, s_typed);
        if (n) event(s_focus.e, it, CP_ON_SUBMIT, &v);
        s_typed[0] = 0;
    } else if (c == '\b' || c == 127) { if (n) s_typed[n - 1] = 0; }
    else if (c >= 32 && c < 127 && n + 1 < TYPED_MAX) { s_typed[n] = c; s_typed[n + 1] = 0; }
    g->again = it; g->want = true;
    return true;
}

/* ---- Settings and the Terminal ------------------------------------------------------------------------ */
u32 widgethost_count(void) { return s_n; }
int widgethost_find(const char *name) { for (u32 i = 0; i < s_n; i++) if (!kstrcmp(s_e[i].name, name)) return (int)i; return -1; }
bool widgethost_info(u32 i, wh_info_t *o) {
    if (i >= s_n || !s_e[i].seen) return false;
    const entry_t *e = &s_e[i];
    kmemset(o, 0, sizeof *o);
    kstrcpy(o->name, e->name); kstrcpy(o->path, e->path); kstrcpy(o->err, e->err);
    kstrcpy(o->title, e->g ? e->g->w.name : e->name);
    o->user = e->user; o->on = e->on; o->shown = e->g != NULL; o->paused = e->paused; o->err_line = e->err_line;
    if (e->g) { o->draws = e->g->draws; o->mean_us = e->g->draws ? e->g->sum_us / e->g->draws : 0; o->worst_us = e->g->time.worst; }
    return true;
}
void widgethost_set(u32 i, bool on) {
    if (i >= s_n) return;
    choose(s_e[i].name, on);
    if (on) { s_e[i].hash = 0; s_e[i].paused = false; }                          /* read it again */
    s_scan = true;
}
void widgethost_reload(void) { for (u32 i = 0; i < s_n; i++) s_e[i].hash = 0; s_scan = true; }
const char *widgethost_edit(u32 i) {
    if (i >= s_n) return "There is no such widget";
    entry_t *e = &s_e[i];
    char dir[96], path[128];
    kstrcpy(path, e->path);
    if (!e->user) {
        fs_node_t *from = vfs_resolve_path(e->path), *home = carehub_home_file(".widgets", true), *d;
        if (!from || !home || !home->parent) return "Widgets can be changed once you have an account";    /* a guest has no home folder */
        d = vfs_find(home->parent, "Widgets");
        if (!d) d = vfs_mkdir(home->parent, "Widgets");
        fs_node_t *to = d ? vfs_find(d, from->name) : NULL;
        if (d && !to) to = vfs_mkfile(d, from->name);
        if (!to || vfs_write(to, vfs_file_str(from), from->size) < 0) return "It could not be copied to your Widgets folder";
        home_dir(dir);
        ksprintf(path, "%s/%s", dir, from->name);
        choose(e->name, true);
        s_scan = true;
    }
    return fassoc_open_with(path, APP_EDITOR) ? NULL : "The file is in your Widgets folder. Get CareStudio from CareHub to edit it";
}
