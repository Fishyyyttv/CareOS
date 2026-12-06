/* CareOS -- apps/app_script.c -- script apps: a Care v2 program running in a window.
 *
 * A package whose exec is a .cl file opens here instead of the terminal. The
 * script defines any of
 *     on_start()          once, after the file has run top to bottom
 *     on_draw()           every frame
 *     on_tick(ms)         every frame, before on_draw, with the ms since the last one
 *     on_key(name)        "a", " ", "enter", "backspace", "tab", "escape", "up", "down", ...
 *     on_click(x, y)      left button pressed, window coordinates
 *     on_drag(x, y)       left button held
 *     on_rclick(x, y)     right button pressed
 * and draws with rect/text/line/circle. The kernel's own sys_* natives are NOT
 * available here; a script app only gets what its manifest permissions grant:
 *     gui        draw, input, timers, alerts, Pip              (required)
 *     fs.read    load(name), exists(name), files()
 *     fs.write   save(name, text), remove_file(name)
 * File access is confined to the app's own folder, ~/.apps/<id>/. Every
 * callback runs under a step and memory budget, so a bug stops the app with a
 * message in its window instead of freezing CareOS. */
#include "apps_common.h"
#include "../gui/pip/pip.h"
#include "../kernel/carevm.h"

#define P_GUI    1u
#define P_READ   2u
#define P_WRITE  4u
#define CB_STEPS 300000u
#define CB_BYTES (2u << 20)

typedef struct {
    window_t *w;
    cv_vm    *vm;
    u32       perms;
    char      id[32];
    char      err[128];
    u32       err_line;
    u32       last_ms;
    i32       ox, oy;                 /* client origin of the window being drawn */
    bool      started, quit;
} sapp_t;

/* ---- permissions ----------------------------------------------------------- */
u32 app_script_parse_perms(const char *list) {
    u32 p = 0;
    for (const char *s = list; s && *s;) {
        const char *e = s; while (*e && *e != ',') e++;
        u32 n = (u32)(e - s);
        if (n == 3 && !kstrncmp(s, "gui", 3)) p |= P_GUI;
        else if (n == 7 && !kstrncmp(s, "fs.read", 7)) p |= P_READ;
        else if (n == 8 && !kstrncmp(s, "fs.write", 8)) p |= P_WRITE;
        s = *e ? e + 1 : e;
    }
    return p;
}
static bool need(cv_vm *vm, sapp_t *s, u32 perm, const char *name) {
    if (s->perms & perm) return true;
    char m[96];
    kstrcpy(m, name); kstrcat(m, perm == P_READ ? "() needs \"fs.read\" in permissions" : "() needs \"fs.write\" in permissions");
    return cv_fail(vm, m);
}

/* ---- natives ----------------------------------------------------------------- */
#define S(vm) ((sapp_t *)cv_host(vm))
static bool want_n(cv_vm *vm, const cv_val *a, u32 n, u32 lo, u32 hi, const char *name) {
    if (n < lo || n > hi) { char m[64]; kstrcpy(m, name); kstrcat(m, ": wrong number of arguments"); return cv_fail(vm, m); }
    return true;
}
static i32 num(const cv_val *a, u32 i, u32 n, i32 dflt) { return i < n && a[i].t == CV_INT ? a[i].i : dflt; }
static i32 clampi(i32 v, i32 lo, i32 hi) { return v < lo ? lo : v > hi ? hi : v; }
static u32 col(const cv_val *a, u32 i, u32 n) { return (u32)num(a, i, n, 0) & 0xFFFFFFu; }

static bool n_clear(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 1, 1, "clear")) return false;
    sapp_t *s = S(vm); rect_t cr = wm_client_rect(s->w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, col(a, 0, n)); return true;
}
static bool n_rect(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 5, 5, "rect")) return false;
    sapp_t *s = S(vm);
    gfx_rect(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
             clampi(num(a, 2, n, 0), 0, 8192), clampi(num(a, 3, n, 0), 0, 8192), col(a, 4, n)); return true;
}
static bool n_rrect(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 6, 6, "rrect")) return false;
    sapp_t *s = S(vm);
    gfx_rect_rounded(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
                     clampi(num(a, 2, n, 0), 0, 8192), clampi(num(a, 3, n, 0), 0, 8192), clampi(num(a, 4, n, 0), 0, 256), col(a, 5, n)); return true;
}
static bool n_frame(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 5, 5, "frame")) return false;
    sapp_t *s = S(vm);
    gfx_rect_outline(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
                     clampi(num(a, 2, n, 0), 0, 8192), clampi(num(a, 3, n, 0), 0, 8192), col(a, 4, n)); return true;
}
static bool n_line(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 5, 5, "line")) return false;
    sapp_t *s = S(vm);
    gfx_line(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
             s->ox + clampi(num(a, 2, n, 0), -100000, 100000), s->oy + clampi(num(a, 3, n, 0), -100000, 100000), col(a, 4, n)); return true;
}
static bool n_circle(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 4, 4, "circle")) return false;
    sapp_t *s = S(vm);
    gfx_circle_fill(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
                    clampi(num(a, 2, n, 0), 0, 4096), col(a, 3, n)); return true;
}
static bool n_ring(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 4, 4, "ring")) return false;
    sapp_t *s = S(vm);
    gfx_circle(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
               clampi(num(a, 2, n, 0), 0, 4096), col(a, 3, n)); return true;
}
static bool draw_text(cv_vm *vm, const cv_val *a, u32 n, font_role_t role, const char *name) {
    if (!want_n(vm, a, n, 4, 6, name)) return false;
    if (a[2].t != CV_STR) return cv_fail(vm, "text needs a string as its third argument");
    sapp_t *s = S(vm);
    gfx_str_role(s->ox + clampi(num(a, 0, n, 0), -100000, 100000), s->oy + clampi(num(a, 1, n, 0), -100000, 100000),
                 cv_cstr(a[2]), col(a, 3, n), role, (u32)clampi(num(a, 4, n, 2), 0, 4),
                 num(a, 5, n, 0) ? FONT_W_BOLD : FONT_W_REGULAR);
    return true;
}
static bool n_text(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)r; return draw_text(vm, a, n, FONT_ROLE_UI, "text"); }
static bool n_mono(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)r; return draw_text(vm, a, n, FONT_ROLE_MONO, "mono"); }
static bool n_text_width(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    if (!want_n(vm, a, n, 1, 2, "text_width")) return false;
    if (a[0].t != CV_STR) return cv_fail(vm, "text_width needs a string");
    *r = cv_int(gfx_str_role_width(cv_cstr(a[0]), FONT_ROLE_UI, (u32)clampi(num(a, 1, n, 2), 0, 4), FONT_W_REGULAR)); return true;
}
static bool n_text_height(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    if (!want_n(vm, a, n, 0, 1, "text_height")) return false;
    *r = cv_int(gfx_role_line_h(FONT_ROLE_UI, (u32)clampi(num(a, 0, n, 2), 0, 4))); return true;
}
static bool n_width(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)a; (void)n; *r = cv_int(wm_client_rect(S(vm)->w).w); return true; }
static bool n_height(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)a; (void)n; *r = cv_int(wm_client_rect(S(vm)->w).h); return true; }
static bool n_rgb(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    if (!want_n(vm, a, n, 3, 3, "rgb")) return false;
    *r = cv_int((i32)rgb(clampi(num(a, 0, n, 0), 0, 255), clampi(num(a, 1, n, 0), 0, 255), clampi(num(a, 2, n, 0), 0, 255))); return true;
}
static bool n_ms(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)vm; (void)a; (void)n; *r = cv_int((i32)timer_ms()); return true; }
static bool n_title(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 1, 1, "title")) return false;
    if (a[0].t != CV_STR) return cv_fail(vm, "title needs a string");
    kstrncpy(S(vm)->w->title, cv_cstr(a[0]), 31); S(vm)->w->title[31] = '\0'; return true;
}
static bool n_alert(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 1, 1, "alert")) return false;
    if (a[0].t != CV_STR) return cv_fail(vm, "alert needs a string");
    notify_push(S(vm)->w->title, cv_cstr(a[0]), COL_ACCENT); return true;
}
static bool n_quit(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) { (void)a; (void)n; (void)r; S(vm)->quit = true; return true; }
static bool n_beep(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 1, 1, "beep")) return false;
    speaker_beep(clampi(num(a, 0, n, 440), 20, 8000), 120); return true;
}
static bool n_pip_say(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)r; if (!want_n(vm, a, n, 1, 1, "pip_say")) return false;
    if (a[0].t == CV_STR) pip_say(cv_cstr(a[0]), 4000); return true;
}
static bool n_pip_mood(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    if (!want_n(vm, a, n, 1, 1, "pip_mood")) return false;
    *r = cv_int(a[0].t == CV_STR && pip_script_mood(cv_cstr(a[0])) ? 1 : 0); return true;
}

/* ---- files, confined to ~/.apps/<id>/ ------------------------------------------ */
static fs_node_t *ensure_dir(fs_node_t *parent, const char *name) {
    fs_node_t *d = vfs_find(parent, name);
    return d ? d : vfs_mkdir(parent, name);
}
static fs_node_t *data_dir(sapp_t *s, bool create) {
    char home[64]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home); if (!h) return 0;
    fs_node_t *apps = create ? ensure_dir(h, ".apps") : vfs_find(h, ".apps"); if (!apps) return 0;
    return create ? ensure_dir(apps, s->id) : vfs_find(apps, s->id);
}
static bool good_name(const char *n) {
    u32 len = (u32)kstrlen(n);
    if (len == 0 || len > 31 || n[0] == '.') return false;
    for (u32 i = 0; i < len; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    }
    return true;
}
static bool n_save(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    sapp_t *s = S(vm);
    if (!need(vm, s, P_WRITE, "save") || !want_n(vm, a, n, 2, 2, "save")) return false;
    if (a[0].t != CV_STR || a[1].t != CV_STR) return cv_fail(vm, "save(name, text) needs two strings");
    if (!good_name(cv_cstr(a[0]))) return cv_fail(vm, "file names use letters, digits . _ - (max 31)");
    if (cv_strlen(a[1]) > 256u * 1024u) return cv_fail(vm, "save: text is over 256 KB");
    fs_node_t *d = data_dir(s, true); if (!d) { *r = cv_int(0); return true; }
    fs_node_t *f = vfs_find(d, cv_cstr(a[0]));
    if (!f) f = vfs_mkfile(d, cv_cstr(a[0]));
    *r = cv_int(f && vfs_write(f, cv_cstr(a[1]), cv_strlen(a[1])) >= 0); return true;
}
static bool n_load(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    sapp_t *s = S(vm);
    if (!need(vm, s, P_READ, "load") || !want_n(vm, a, n, 1, 1, "load")) return false;
    if (a[0].t != CV_STR || !good_name(cv_cstr(a[0]))) return cv_fail(vm, "load needs a file name string");
    fs_node_t *d = data_dir(s, false), *f = d ? vfs_find(d, cv_cstr(a[0])) : 0;
    if (!f || f->type != FS_FILE) { *r = cv_nil(); return true; }
    *r = cv_str(vm, vfs_file_str(f), f->size); return true;
}
static bool n_exists(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    sapp_t *s = S(vm);
    if (!need(vm, s, P_READ, "exists") || !want_n(vm, a, n, 1, 1, "exists")) return false;
    fs_node_t *d = data_dir(s, false);
    *r = cv_int(a[0].t == CV_STR && good_name(cv_cstr(a[0])) && d && vfs_find(d, cv_cstr(a[0])) ? 1 : 0); return true;
}
static bool n_remove_file(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    sapp_t *s = S(vm);
    if (!need(vm, s, P_WRITE, "remove_file") || !want_n(vm, a, n, 1, 1, "remove_file")) return false;
    fs_node_t *d = data_dir(s, false), *f = (d && a[0].t == CV_STR && good_name(cv_cstr(a[0]))) ? vfs_find(d, cv_cstr(a[0])) : 0;
    *r = cv_int(f && vfs_delete(f) == 0); return true;
}
static bool n_files(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)a; (void)n;
    sapp_t *s = S(vm);
    if (!need(vm, s, P_READ, "files")) return false;
    /* build "a\nb\nc" and split in script with split(files(), "\n") -- natives cannot make lists */
    char buf[1024]; u32 len = 0;
    fs_node_t *d = data_dir(s, false);
    for (u32 i = 0; d && i < d->child_count; i++) {
        u32 nl = (u32)kstrlen(d->children[i]->name);
        if (len + nl + 2 >= sizeof buf) break;
        if (len) buf[len++] = '\n';
        kmemcpy(buf + len, d->children[i]->name, nl); len += nl;
    }
    *r = cv_str(vm, buf, len); return true;
}

static const struct { const char *name; cv_native_fn fn; const char *sig; } NATIVES[] = {
    { "clear", n_clear, "clear(color)" }, { "rect", n_rect, "rect(x, y, w, h, color)" },
    { "rrect", n_rrect, "rrect(x, y, w, h, radius, color)" }, { "frame", n_frame, "frame(x, y, w, h, color)" },
    { "line", n_line, "line(x1, y1, x2, y2, color)" }, { "circle", n_circle, "circle(x, y, r, color)" },
    { "ring", n_ring, "ring(x, y, r, color)" },
    { "text", n_text, "text(x, y, s, color, size, bold)" }, { "mono", n_mono, "mono(x, y, s, color, size)" },
    { "text_width", n_text_width, "text_width(s, size)" }, { "text_height", n_text_height, "text_height(size)" },
    { "width", n_width, "width()" }, { "height", n_height, "height()" }, { "rgb", n_rgb, "rgb(r, g, b)" },
    { "ms", n_ms, "ms()" }, { "title", n_title, "title(s)" }, { "alert", n_alert, "alert(s)" },
    { "quit", n_quit, "quit()" }, { "beep", n_beep, "beep(hz)" },
    { "pip_say", n_pip_say, "pip_say(s)" }, { "pip_mood", n_pip_mood, "pip_mood(name)" },
    { "save", n_save, "save(name, text)" }, { "load", n_load, "load(name)" }, { "exists", n_exists, "exists(name)" },
    { "remove_file", n_remove_file, "remove_file(name)" }, { "files", n_files, "files()" },
};

/* ---- lifecycle ------------------------------------------------------------------- */
static void fail_from_vm(sapp_t *s) {
    kstrncpy(s->err, cv_error(s->vm), sizeof s->err - 1); s->err[sizeof s->err - 1] = '\0';
    if (!s->err[0]) kstrcpy(s->err, "the script stopped");
    s->err_line = cv_error_line(s->vm);
    serial_write("[script] "); serial_write(s->id); serial_write(": "); serial_write(s->err); serial_write("\n");
}
static void call(sapp_t *s, const char *fn, const cv_val *args, u32 n) {
    if (!s->vm || s->err[0] || !cv_has_func(s->vm, fn)) return;
    cv_set_limits(s->vm, CB_STEPS, CB_BYTES);
    if (!cv_call(s->vm, fn, args, n, 0)) fail_from_vm(s);
}

/* Opens a script app window. src is copied. Returns the window or NULL (with a toast). */
static window_t *open_at(const char *title, const char *id, const char *src, u32 len, u32 perms, i32 x, i32 y, i32 ww, i32 wh) {
    if (!(perms & P_GUI)) { notify_push(title, "Needs the \"gui\" permission to open a window", COL_RED); return 0; }
    window_t *w = wm_open(APP_SCRIPT, title, x, y, ww, wh);
    if (!w) return 0;
    sapp_t *s = (sapp_t *)kmalloc(sizeof *s);
    if (!s) { wm_close(w); return 0; }
    kmemset(s, 0, sizeof *s);
    s->w = w; s->perms = perms; s->last_ms = timer_ms();
    kstrncpy(s->id, id, sizeof s->id - 1);
    w->app_state = s;
    s->vm = cv_new(s);
    if (!s->vm) { kstrcpy(s->err, "out of memory"); return w; }
    for (u32 i = 0; i < sizeof NATIVES / sizeof NATIVES[0]; i++) cv_register(s->vm, NATIVES[i].name, NATIVES[i].fn, NATIVES[i].sig);
    cv_set_limits(s->vm, 2000000u, CB_BYTES);
    if (!cv_load(s->vm, src, len) || !cv_run(s->vm)) { fail_from_vm(s); return w; }
    call(s, "on_start", 0, 0);
    s->started = true;
    return w;
}

window_t *app_script_open_src(const char *title, const char *id, const char *src, u32 len, u32 perms) {
    i32 scrw = (i32)SCREEN_W, scrh = (i32)SCREEN_H;
    i32 ww = scrw * 55 / 100, wh = scrh * 60 / 100;
    return open_at(title, id, src, len, perms, (scrw - ww) / 2, (scrh - wh) / 2, ww, wh);
}

void app_script_close(window_t *w) {
    sapp_t *s = (sapp_t *)w->app_state;
    if (s && s->vm) { cv_free(s->vm); s->vm = 0; }
}

void app_script_init(window_t *w) { (void)w; }   /* state is attached by app_script_open_src */

void app_script_draw(window_t *w) {
    sapp_t *s = (sapp_t *)w->app_state;
    rect_t cr = wm_client_rect(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->surface);
    if (!s) return;
    s->ox = cr.x; s->oy = cr.y;
    u32 now = timer_ms(), dt = now - s->last_ms; s->last_ms = now;
    if (dt > 100) dt = 100;
    if (s->started && !s->err[0]) {
        cv_val d = cv_int((i32)dt);
        call(s, "on_tick", &d, 1);
        call(s, "on_draw", 0, 0);
    }
    if (s->err[0]) {
        gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->surface);
        gfx_str_role(cr.x + 20, cr.y + 20, "This app stopped", COL_RED, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        char line[160]; kstrcpy(line, s->err);
        if (s->err_line) { char nb[16]; kutoa(s->err_line, nb, 10); kstrcat(line, "  (line "); kstrcat(line, nb); kstrcat(line, ")"); }
        gfx_str_role_fit(cr.x + 20, cr.y + 64, cr.w - 40, line, g_theme->ink, FONT_ROLE_MONO, 2, FONT_W_REGULAR);
        gfx_str_role_fit(cr.x + 20, cr.y + 96, cr.w - 40, "Fix the script and run it again. CareOS itself is fine.", g_theme->muted, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    }
    if (s->quit) wm_close(w);
}

void app_script_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    sapp_t *s = (sapp_t *)w->app_state;
    if (!s || !s->started) return;
    cv_val a[2] = { cv_int(x - s->ox), cv_int(y - s->oy) };
    if (m && m->right_clicked) call(s, "on_rclick", a, 2);
    else if (m && m->left_clicked) call(s, "on_click", a, 2);
    else if (m && m->left) call(s, "on_drag", a, 2);
}

void app_script_key(window_t *w, char c) {
    sapp_t *s = (sapp_t *)w->app_state;
    if (!s || !s->started || !s->vm) return;
    const char *name = 0; char one[2] = { c, 0 };
    switch ((u8)c) {
    case '\n': case '\r': name = "enter"; break;
    case 8: name = "backspace"; break;
    case 9: name = "tab"; break;
    case 27: name = "escape"; break;
    case KEY_NAV_UP: name = "up"; break;       case KEY_NAV_DOWN: name = "down"; break;
    case KEY_NAV_LEFT: name = "left"; break;   case KEY_NAV_RIGHT: name = "right"; break;
    case KEY_NAV_HOME: name = "home"; break;   case KEY_NAV_END: name = "end"; break;
    case KEY_NAV_PGUP: name = "pgup"; break;   case KEY_NAV_PGDN: name = "pgdn"; break;
    case KEY_NAV_DELETE: name = "delete"; break;
    default: if ((u8)c >= 32 && (u8)c < 127) name = one; break;
    }
    if (!name || !cv_has_func(s->vm, "on_key")) return;
    cv_set_limits(s->vm, CB_STEPS, CB_BYTES);
    if (s->err[0]) return;
    cv_val a = cv_str(s->vm, name, (u32)kstrlen(name));
    call(s, "on_key", &a, 1);
}

#ifdef CAREOS_QA_SCRIPTAPP
/* QA only (make QA_SCRIPTAPP=1): opens a sample script app on boot so a headless run can see it. */
static const char QA_SRC[] =
    "var count = 0; var t = 0; var note = \"nothing saved yet\";\n"
    "func on_start() { title(\"Counter\"); var s = load(\"count.txt\"); if s != nil { note = \"loaded \" + s; } }\n"
    "func on_tick(dt) { t += dt; }\n"
    "func on_click(x, y) { if x > 40 && x < 200 && y > 120 && y < 170 { count += 1; save(\"count.txt\", str(count)); note = \"saved \" + count; } }\n"
    "func on_key(k) { if k == \"up\" { count += 1; } if k == \"down\" { count -= 1; } }\n"
    "func on_draw() {\n"
    "  clear(rgb(24, 28, 48));\n"
    "  text(40, 30, \"Count: \" + count, rgb(255, 255, 255), 4, 1);\n"
    "  text(40, 76, note, rgb(160, 170, 210), 2);\n"
    "  rrect(40, 120, 160, 50, 12, rgb(255, 120, 80));\n"
    "  text(80, 135, \"Add one\", rgb(255, 255, 255), 3, 1);\n"
    "  circle(320 + (t / 10) % 120, 200, 18, rgb(120, 220, 160));\n"
    "  line(40, 260, 400, 260, rgb(90, 100, 140));\n"
    "  mono(40, 276, \"ms=\" + ms(), rgb(200, 200, 220), 2);\n"
    "}\n";
void app_script_qa_autostart(void) {
    /* The Terminal opens right after this hook; keep both visible side by side. */
    open_at("Counter", "qa-counter", QA_SRC, (u32)sizeof QA_SRC - 1, P_GUI | P_READ | P_WRITE, 8, 60, 440, 420);
    static const char BAD[] = "func on_draw() { text(10, 10, \"before\", 0xFFFFFF); print undefined_name; }\n";
    open_at("Broken", "qa-broken", BAD, (u32)sizeof BAD - 1, P_GUI, 8, 500, 440, 300);
}
#endif

/* For CareStudio's docs panel: the names an app window gets on top of the language's own. */
u32 app_script_native_count(void) { return (u32)(sizeof NATIVES / sizeof NATIVES[0]); }
const char *app_script_native_name(u32 i) { return i < app_script_native_count() ? NATIVES[i].name : ""; }
const char *app_script_native_sig(u32 i)  { return i < app_script_native_count() ? NATIVES[i].sig : ""; }
