/* gui/careflow/careflow_runner.c -- CareFlow runner: file watching, clock, app launches,
 * and the VFS / desktop operations the rule actions need. */
#include "careflow_runner.h"
#include "gui.h"
#include "../../apps/apps_common.h"
#include "../pip/pip_chat.h"
#include "../pip/pip_assist.h"

static cf_set_t   g_set;
static cf_known_t g_known[CF_MAX_RULES];
static u32        g_known_folder[CF_MAX_RULES];
static bool       g_ready, g_running = true;
static u32        g_next_ms;
static u32        g_apps_seen;                  /* bitmask of pip_app_t that had a window last tick */
static bool       g_apps_primed;
static char       g_log[96];

cf_set_t *careflow_rules(void) { return &g_set; }
bool careflow_running(void) { return g_running; }
void careflow_set_running(bool on) { g_running = on; }
const char *careflow_last_log(void) { return g_log; }

static void say_log(const char *s) { kstrncpy(g_log, s, sizeof g_log - 1); g_log[sizeof g_log - 1] = '\0'; serial_write("[careflow] "); serial_write(s); serial_write("\n"); }

void careflow_downloads_path(char *out) { app_home_path(out); kstrcat(out, "/Downloads"); }
static void rules_path(char *out) { app_home_path(out); kstrcat(out, "/.careflow"); }

/* ---- VFS helpers -------------------------------------------------------------- */
fs_node_t *cf_vfs_mkdirp(const char *path) {
    if (!path || path[0] != '/') return NULL;
    fs_node_t *cur = vfs_root();
    char part[FS_NAME_MAX];
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        u32 n = 0;
        while (*p && *p != '/' && n < FS_NAME_MAX - 1) part[n++] = *p++;
        part[n] = '\0';
        if (!n) break;
        vfs_find(cur, "\x01");
        fs_node_t *next = vfs_find(cur, part);
        if (!next) next = vfs_mkdir(cur, part);
        if (!next || next->type != FS_DIR) return NULL;
        cur = next;
    }
    return cur;
}

bool cf_vfs_append_tail(const char *path, const char *text) {
    char dir[FS_PATH_MAX]; kstrncpy(dir, path, FS_PATH_MAX - 1); dir[FS_PATH_MAX - 1] = '\0';
    u32 n = (u32)kstrlen(dir);
    while (n && dir[n - 1] != '/') n--;
    if (n <= 1) return false;
    char leaf[FS_NAME_MAX]; kstrncpy(leaf, dir + n, FS_NAME_MAX - 1); leaf[FS_NAME_MAX - 1] = '\0';
    dir[n - 1] = '\0';
    fs_node_t *d = cf_vfs_mkdirp(dir);
    if (!d) return false;
    fs_node_t *f = vfs_find(d, leaf);
    if (!f) f = vfs_mkfile(d, leaf);
    if (!f) return false;
    static char buf[8192 + 256];
    u32 old = 0;
    const char *cur = vfs_file_str(f);
    u32 cl = f->size;
    const u32 keep = 8192;
    u32 tl = (u32)kstrlen(text);
    if (tl > 256) tl = 256;
    if (cl + tl > keep) { u32 drop = cl + tl - keep; cur += drop; cl -= drop; }
    for (; old < cl; old++) buf[old] = cur[old];
    for (u32 i = 0; i < tl; i++) buf[old + i] = text[i];
    vfs_write(f, buf, old + tl);
    return true;
}

/* ---- rule file ----------------------------------------------------------------- */
void careflow_save(void) {
    static char buf[CF_MAX_RULES * 600 + 64];
    u32 n = cf_save(&g_set, buf, sizeof buf);
    char path[80]; rules_path(path);
    char home[64]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) return;                                      /* guest session: nothing is saved */
    fs_node_t *f = vfs_resolve_path(path);
    if (!f) f = vfs_mkfile(h, ".careflow");
    if (f) vfs_write(f, buf, n);
}

static void now_ymd(rtc_time_t *t, u32 *day) { clock_read_local(t); *day = (u32)t->year * 10000u + (u32)t->month * 100u + t->day; }

void careflow_session_start(void) {
    char path[80]; rules_path(path);
    fs_node_t *f = vfs_resolve_path(path);
    g_set.n = 0;
    for (u32 i = 0; i < CF_MAX_RULES; i++) cf_known_reset(&g_known[i]);
    if (f) cf_load(&g_set, vfs_file_str(f), f->size);
    rtc_time_t t; u32 day; now_ymd(&t, &day);
    cf_time_prime(&g_set, t.hour, t.minute, day);
    g_ready = true; g_apps_primed = false; g_next_ms = timer_ms() + 3000;
}
void careflow_session_end(void) { g_ready = false; g_set.n = 0; }

void careflow_rule_changed(u32 idx) { if (idx < CF_MAX_RULES) cf_known_reset(&g_known[idx]); }

/* ---- operations given to cf_execute ---------------------------------------------- */
static fs_node_t *folder_node(const char *path) {
    fs_node_t *d = vfs_resolve_path(path);
    if (d && d->type == FS_DIR) { vfs_find(d, "\x01"); return d; }
    return NULL;
}

static bool xfer(const char *folder, const char *file, const char *dest_dir, bool move) {
    fs_node_t *src_dir = folder_node(folder);
    if (!src_dir) return false;
    fs_node_t *src = vfs_find(src_dir, file);
    if (!src || src->type != FS_FILE) return false;
    fs_node_t *dst = cf_vfs_mkdirp(dest_dir);
    if (!dst || dst == src_dir) return false;
    char name[FS_NAME_MAX];
    kstrncpy(name, file, FS_NAME_MAX - 1); name[FS_NAME_MAX - 1] = '\0';
    for (u32 i = 2; vfs_find(dst, name) && i < 100; i++) {          /* never overwrite */
        char num[8]; kutoa(i, num, 10);
        const char *dot = NULL;
        for (const char *q = file; *q; q++) if (*q == '.') dot = q;
        u32 stem = dot && dot != file ? (u32)(dot - file) : (u32)kstrlen(file);
        if (stem > 40) stem = 40;
        kmemcpy(name, file, stem); name[stem] = '\0';
        kstrcat(name, " ("); kstrcat(name, num); kstrcat(name, ")");
        if (dot && dot != file) kstrcat(name, dot);
    }
    if (vfs_find(dst, name)) return false;
    if (vfs_copy(src, dst, name) != 0) return false;
    if (move && vfs_delete(src) != 0) return false;
    return true;
}
static bool op_move(const char *f, const char *n, const char *d, void *c) { (void)c; return xfer(f, n, d, true); }
static bool op_copy(const char *f, const char *n, const char *d, void *c) { (void)c; return xfer(f, n, d, false); }
static void op_notify(const char *t, void *c) { (void)c; notify_push("CareFlow", t, g_theme->info); }

static i32 app_by_name(const char *name) {
    for (u32 i = 0; i < PA_COUNT; i++) if (cf_ieq(pip_app_name(i), name)) return (i32)i;
    for (u32 i = 0; i < PA_COUNT; i++) if (cf_icontains(pip_app_name(i), name)) return (i32)i;
    return -1;
}
bool cf_open_app_named(const char *name) {
    if (cf_ieq(name, "CareFlow")) {
        window_t *w = wm_find_app(APP_CAREFLOW);
        if (w) { if (w->minimized) wm_minimize(w); wm_focus(w); return true; }
        i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
        app_default_size(APP_CAREFLOW, sw, sh, &ww, &wh);
        return wm_open(APP_CAREFLOW, "CareFlow", (sw - ww) / 2, (sh - wh) / 2 - 10, ww, wh) != NULL;
    }
    i32 a = app_by_name(name);
    if (a < 0 || a == PA_DOOM) return false;                 /* never launch games unattended */
    return pip_open_app((u32)a) != NULL;
}
static bool op_open(const char *name, void *c) { (void)c; return cf_open_app_named(name); }
static const cf_ops_t OPS = { op_move, op_copy, op_notify, op_open, NULL };

/* ---- one pass ------------------------------------------------------------------------ */
#define BATCH 12
static u32 fire(cf_rule_t *r, const cf_event_t *e) {
    char home[64]; app_home_path(home);
    u32 n = cf_execute(r, e, &OPS, home);
    r->fired++;
    char m[96]; kstrcpy(m, r->name); kstrcat(m, ": ran ");
    char d[12]; kutoa(n, d, 10); kstrcat(m, d); kstrcat(m, " action(s)");
    say_log(m);
    return n;
}

static void scan_folder_rule(u32 ri, bool run_all, u32 *total) {
    cf_rule_t *r = &g_set.rules[ri];
    fs_node_t *d = folder_node(r->targ);
    if (!d) return;
    cf_known_t *k = &g_known[ri];
    u32 fh = cf_hash(r->targ);
    if (g_known_folder[ri] != fh) { cf_known_reset(k); g_known_folder[ri] = fh; }
    char names[BATCH][FS_NAME_MAX]; u32 sizes[BATCH]; u32 nn = 0;
    bool first = !k->primed;
    for (u32 i = 0; i < d->child_count && nn < BATCH; i++) {
        fs_node_t *c = d->children[i];
        if (!c || c->type != FS_FILE) continue;
        bool fresh = cf_known_new(k, c->name);
        if (run_all ? true : (fresh && !first)) {
            kstrncpy(names[nn], c->name, FS_NAME_MAX - 1); names[nn][FS_NAME_MAX - 1] = '\0';
            sizes[nn++] = c->size;
        }
    }
    k->primed = true;
    for (u32 i = 0; i < nn; i++) {
        cf_event_t e = { .trig = CFT_FILE_APPEARS, .folder = r->targ, .file = names[i], .size = sizes[i] };
        if (cf_match(r, &e)) *total += fire(r, &e);
    }
}

void careflow_tick(void) {
    if (!g_ready || !g_running || timer_ms() < g_next_ms) return;
    g_next_ms = timer_ms() + 2000;
    u32 total = 0;
    rtc_time_t t; u32 day; now_ymd(&t, &day);
    /* which apps have a window now */
    u32 mask = 0;
    for (u32 i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window((int)i);
        if (!w || !w->active) continue;
        i32 a = pip_app_of_window(w);
        if (a >= 0) mask |= 1u << a;
    }
    u32 launched = g_apps_primed ? (mask & ~g_apps_seen) : 0;
    g_apps_seen = mask; g_apps_primed = true;
    for (u32 ri = 0; ri < g_set.n; ri++) {
        cf_rule_t *r = &g_set.rules[ri];
        if (!r->enabled) continue;
        if (r->trig == CFT_FILE_APPEARS) scan_folder_rule(ri, false, &total);
        else if (r->trig == CFT_TIME_DAILY) {
            cf_event_t e = { .trig = CFT_TIME_DAILY, .hour = t.hour, .minute = t.minute, .day = day };
            if (cf_match(r, &e)) total += fire(r, &e);
        } else if (r->trig == CFT_APP_LAUNCHED && launched) {
            for (u32 a = 0; a < PA_COUNT; a++) if (launched & (1u << a)) {
                cf_event_t e = { .trig = CFT_APP_LAUNCHED, .app = pip_app_name(a) };
                if (cf_match(r, &e)) total += fire(r, &e);
            }
        }
    }
}

u32 careflow_run_now(u32 idx, char *report, u32 cap) {
    if (idx >= g_set.n) { kstrncpy(report, "No such rule.", cap - 1); return 0; }
    cf_rule_t *r = &g_set.rules[idx];
    u32 total = 0;
    if (r->trig == CFT_FILE_APPEARS) {
        if (!folder_node(r->targ)) { kstrncpy(report, "That folder doesn't exist yet.", cap - 1); return 0; }
        bool was = r->enabled; r->enabled = true;
        scan_folder_rule(idx, true, &total);
        r->enabled = was;
    } else if (r->trig == CFT_TIME_DAILY) {
        total = cf_execute(r, &(cf_event_t){ .trig = CFT_TIME_DAILY }, &OPS, "/");
        r->fired++;
    } else if (r->trig == CFT_APP_LAUNCHED) {
        total = cf_execute(r, &(cf_event_t){ .trig = CFT_APP_LAUNCHED, .app = r->targ }, &OPS, "/");
        r->fired++;
    }
    char d[12]; kutoa(total, d, 10);
    kstrcpy(report, "Ran "); kstrcat(report, d); kstrcat(report, " action(s).");
    return total;
}
