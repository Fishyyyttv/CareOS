/* CareOS -- kernel/care_lang.c -- Care language: kernel bindings.
 * The language itself (lexer, parser, evaluator, built-in list/string/map
 * functions) is kernel/carevm.c, a pure module with host tests. This file
 * connects it to CareOS: the sys_* / pip_* natives, terminal or buffer output,
 * and the entry points the terminal, rc scripts, appdb and the editor use.
 *
 * Syntax: var x = expr;  print expr;  if (c) { } else if (c) { } else { }
 *         while (c) { }  for i in range(n) { }  func f(a, b) { return a; }
 * Values: numbers, strings, lists [1, 2], maps {name: "x"}, true/false/nil. */
#include "../gui/pip/pip.h"
#include "kernel.h"
#include "../gui/gui.h"
#include "carevm.h"
#include "native.h"
#include "care_lang.h"

/* ---- Output target (NULL = terminal_write, non-NULL = accumulate to buf) ---- */
typedef struct { char *buf; u32 max, len; } out_sink_t;

static void sink_terminal(void *u, const char *s, u32 n) {
    (void)u;
    char tmp[128];
    while (n) {
        u32 c = n < sizeof tmp - 1 ? n : (u32)sizeof tmp - 1;
        kmemcpy(tmp, s, c); tmp[c] = 0;
        terminal_write(tmp);
        s += c; n -= c;
    }
}
static void sink_buffer(void *u, const char *s, u32 n) {
    out_sink_t *o = (out_sink_t *)u;
    u32 room = o->max > o->len + 1 ? o->max - o->len - 1 : 0;
    u32 copy = n < room ? n : room;
    if (copy) kmemcpy(o->buf + o->len, s, copy);
    o->len += copy;
    o->buf[o->len] = '\0';
}

/* ---- Natives ----------------------------------------------------------------- */
static bool nat_sys_alert(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n > 0 && a[0].t == CV_STR) notify_push("CareLang", cv_cstr(a[0]), COL_PRIMARY);
    return true;
}
static bool nat_sys_window(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n >= 1 && a[0].t == CV_STR) wm_open(APP_NONE, cv_cstr(a[0]), 100, 100, 400, 300);
    return true;
}
static bool nat_sys_beep(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n >= 1 && a[0].t == CV_INT) speaker_beep(a[0].i, 200);
    return true;
}
static bool nat_sys_exec(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n >= 1 && a[0].t == CV_INT) wm_open((app_id_t)a[0].i, "App", 150, 150, 600, 400);
    return true;
}
static bool nat_sys_launch(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm;
    *r = cv_int(0);
    if (n < 1 || a[0].t != CV_STR) return true;
    static const struct { const char *name; app_id_t app; const char *title; } table[] = {
        { "terminal", APP_TERMINAL, "Terminal" },
        { "notes",    APP_NOTES,    "Notes" },
        { "files",    APP_FILES,    "Files" },
        { "sysmon",   APP_SYSMON,   "Monitor" },
        { "calc",     APP_CALC,     "Calculator" },
        { "about",    APP_ABOUT,    "About" },
        { "help",     APP_HELP,     "Help" },
        { "browser",  APP_BROWSER,  "Browser" },
        { "settings", APP_SETTINGS, "Settings" },
        { "pkgmgr",   APP_PKGMGR,   "CareHub" },
        { "editor",   APP_EDITOR,   "Editor" },
        { "paint",    APP_PAINT,    "Paint" },
        { "photos",   APP_PHOTOS,   "Photos" },
        { "clock",    APP_CLOCK,    "Clock" },
        { "calendar", APP_CALENDAR, "Calendar" },
        { "netmon",   APP_NETMON,   "NetMon" },
        { "users",    APP_USERS,    "Users" },
        { "maze",     APP_MAZE,     "Maze" },
        { "3d",       APP_3D,       "3D Demo" },
        { "doom",     APP_DOOM,     "DOOM" },
        { "pip",      APP_PIP,      "Pip" },
    };
    for (u32 i = 0; i < sizeof(table)/sizeof(table[0]); i++) {
        if (kstrcmp(cv_cstr(a[0]), table[i].name) == 0) {
            if (table[i].app == APP_BROWSER) { extern void shell_launch(app_id_t app, const char *name); shell_launch(APP_BROWSER, table[i].title); *r = cv_int(1); return true; }   /* the user's */
            i32 scrw = (i32)SCREEN_W, scrh = (i32)SCREEN_H, ww, wh;
            app_default_size(table[i].app, scrw, scrh, &ww, &wh);
            wm_open(table[i].app, table[i].title, (scrw - ww) / 2, (scrh - wh) / 2, ww, wh);
            *r = cv_int(1);
            return true;
        }
    }
    return true;
}
static bool nat_sys_set_theme(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n >= 1 && a[0].t == CV_INT) {
        settings_set_theme((u32)a[0].i);
        theme_switch((u32)a[0].i == 0);  /* 0 = dark, matches gui_init's default */
    }
    return true;
}
static bool nat_sys_set_wallpaper(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    if (n >= 1 && a[0].t == CV_INT) settings_set_wallpaper((u32)a[0].i);
    return true;
}
static bool nat_sys_get_setting(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm;
    *r = cv_int(0);
    if (n < 1 || a[0].t != CV_STR) return true;
    const careos_settings_t *cfg = settings_get();
    if (!cfg) return true;
    const char *k = cv_cstr(a[0]);
    if (kstrcmp(k, "theme") == 0)             *r = cv_int((i32)cfg->theme);
    if (kstrcmp(k, "wallpaper") == 0)         *r = cv_int((i32)cfg->wallpaper);
    if (kstrcmp(k, "clock_24h") == 0)         *r = cv_int((i32)cfg->clock_24h);
    if (kstrcmp(k, "taskbar_centered") == 0)  *r = cv_int((i32)cfg->taskbar_centered);
    if (kstrcmp(k, "mouse_sensitivity") == 0) *r = cv_int((i32)cfg->mouse_sensitivity);
    return true;
}
static bool nat_sys_username(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)a; (void)n;
    const char *u = user_current_name();
    *r = cv_str(vm, u, (u32)kstrlen(u));
    return true;
}
static bool nat_sys_is_root(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)a; (void)n;
    *r = cv_int(user_is_root() ? 1 : 0);
    return true;
}
static bool nat_sys_first_run(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)a; (void)n;
    char marker_path[64];
    ksprintf(marker_path, "/home/%s/.welcomed", user_current_name());
    if (vfs_resolve_path(marker_path)) { *r = cv_int(0); return true; }
    char home_path[48];
    ksprintf(home_path, "/home/%s", user_current_name());
    fs_node_t *home = vfs_resolve_path(home_path);
    if (home) vfs_mkfile(home, ".welcomed");
    *r = cv_int(1);
    return true;
}

/* Counts script calls to Pip, so the Editor's own run reaction never
 * talks over what the script asked him to do. */
static u32 s_pip_calls;
u32 care_lang_pip_calls(void) { return s_pip_calls; }
static bool nat_pip_mood(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm;
    s_pip_calls++;
    *r = cv_int(n >= 1 && a[0].t == CV_STR && pip_script_mood(cv_cstr(a[0])) ? 1 : 0);
    return true;
}
static bool nat_pip_say(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; (void)r;
    s_pip_calls++;
    if (n >= 1 && a[0].t == CV_STR) pip_say(cv_cstr(a[0]), 4000);
    return true;
}

static void native_output(const char *s);
static bool nat_app_install(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; *r = cv_int(-1);
    if (n != 2 || a[0].t != CV_STR || a[1].t != CV_STR) return true;
    int rc = native_install(cv_cstr(a[0]), cv_cstr(a[1]));
    if (rc < 0) { native_output(native_error(rc)); native_output("\n"); }
    *r = cv_int(rc); return true;
}
static bool nat_app_run(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; *r = cv_int(-1);
    if (n < 1 || n > 2 || a[0].t != CV_STR || (n == 2 && a[1].t != CV_STR)) return true;
    char output[4096];
    int rc = native_run(cv_cstr(a[0]), n == 2 ? cv_cstr(a[1]) : "", output, sizeof output);
    native_output(output);
    if (rc < 0) { native_output(native_error(rc)); native_output("\n"); }
    *r = cv_int(rc); return true;
}
static bool nat_app_remove(cv_vm *vm, const cv_val *a, u32 n, cv_val *r) {
    (void)vm; *r = cv_int(-1);
    if (n != 1 || a[0].t != CV_STR) return true;
    *r = cv_int(native_remove(cv_cstr(a[0]))); return true;
}

/* The host built-ins, in one table: registered for every run and listed by the
 * Editor's docs panel (care_lang_builtin_name), so the two can't drift. */
static const struct { const char *name; cv_native_fn fn; const char *sig; } CL_NATIVES[] = {
    { "sys_alert",         nat_sys_alert,         "sys_alert(text)" },
    { "sys_window",        nat_sys_window,        "sys_window(title)" },
    { "sys_beep",          nat_sys_beep,          "sys_beep(hz)" },
    { "sys_exec",          nat_sys_exec,          "sys_exec(app_id)" },
    { "sys_launch",        nat_sys_launch,        "sys_launch(\"files\")" },
    { "sys_set_theme",     nat_sys_set_theme,     "sys_set_theme(0|1)" },
    { "sys_set_wallpaper", nat_sys_set_wallpaper, "sys_set_wallpaper(n)" },
    { "sys_get_setting",   nat_sys_get_setting,   "sys_get_setting(name)" },
    { "sys_username",      nat_sys_username,      "sys_username()" },
    { "sys_is_root",       nat_sys_is_root,       "sys_is_root()" },
    { "sys_first_run",     nat_sys_first_run,     "sys_first_run()" },
    { "pip_mood",          nat_pip_mood,          "pip_mood(\"happy\")" },
    { "pip_say",           nat_pip_say,           "pip_say(\"hi!\")" },
    { "app_install",       nat_app_install,       "app_install(source_path, name)" },
    { "app_run",           nat_app_run,           "app_run(name_or_path, optional_input)" },
    { "app_remove",        nat_app_remove,        "app_remove(name)" },
};
#define CL_NATIVE_COUNT ((u32)(sizeof(CL_NATIVES) / sizeof(CL_NATIVES[0])))

void care_lang_register_host(cv_vm *vm) {
    for (u32 i = 0; i < CL_NATIVE_COUNT; i++) cv_register(vm, CL_NATIVES[i].name, CL_NATIVES[i].fn, CL_NATIVES[i].sig);
}

/* Built-in listing for the docs panel: a VM that only exists to be asked. */
static cv_vm *g_catalog;
static cv_vm *catalog(void) {
    if (!g_catalog) {
        g_catalog = cv_new(0);
        if (g_catalog) care_lang_register_host(g_catalog);
    }
    return g_catalog;
}
u32 care_lang_builtin_count(void) { cv_vm *c = catalog(); return c ? cv_native_count(c) : 0; }
const char *care_lang_builtin_name(u32 i) { cv_vm *c = catalog(); return c ? cv_native_name(c, i) : ""; }
const char *care_lang_builtin_sig(u32 i)  { cv_vm *c = catalog(); return c ? cv_native_sig(c, i) : ""; }

/* 1-based line where the last failed run stopped (0 after a clean run) and why. */
static u32  g_cl_err_line;
static char g_cl_err_msg[128];
u32 care_lang_last_error_line(void) { return g_cl_err_line; }
const char *care_lang_last_error(void) { return g_cl_err_msg; }

/* ---- Public entry points ---------------------------------------------------- */
#define CL_RUN_STEPS (2u * 1000u * 1000u)

static out_sink_t *g_cur_out;
static void native_output(const char *s) {
    if (g_cur_out) sink_buffer(g_cur_out, s, (u32)kstrlen(s)); else sink_terminal(0, s, (u32)kstrlen(s));
}

static int run_script(const char *src, u32 len, out_sink_t *buf) {
    g_cl_err_line = 0; g_cl_err_msg[0] = '\0';
    cv_vm *vm = cv_new(0);
    if (!vm) return -1;
    care_lang_register_host(vm);
    cv_set_limits(vm, CL_RUN_STEPS, 0);
    if (buf) cv_set_print(vm, sink_buffer, buf); else cv_set_print(vm, sink_terminal, 0);
    out_sink_t *prev_out = g_cur_out; g_cur_out = buf;
    bool ok = cv_load(vm, src, len) && cv_run(vm);
    g_cur_out = prev_out;
    if (!ok) {
        g_cl_err_line = cv_error_line(vm);
        kstrncpy(g_cl_err_msg, cv_error(vm), sizeof g_cl_err_msg - 1);
        g_cl_err_msg[sizeof g_cl_err_msg - 1] = '\0';
        char line[24];
        const char *pre = g_cl_err_line ? "error, line " : "error";
        char msg[160];
        kstrcpy(msg, pre);
        if (g_cl_err_line) { kutoa(g_cl_err_line, line, 10); kstrcat(msg, line); }
        kstrcat(msg, ": "); kstrcat(msg, g_cl_err_msg); kstrcat(msg, "\n");
        if (buf) sink_buffer(buf, msg, (u32)kstrlen(msg)); else sink_terminal(0, msg, (u32)kstrlen(msg));
    }
    cv_free(vm);
    return ok ? 0 : -1;
}

/* Output goes to terminal_write (VGA text console / kernel shell) */
int care_lang_exec(const char *src, u32 len) {
    if (!src || len == 0) return -1;
    return run_script(src, len, 0);
}

/* Output is accumulated into out[0..out_max-1] (for GUI terminal win_append) */
int care_lang_exec_buf(const char *src, u32 len, char *out, u32 out_max) {
    if (!src || len == 0 || !out || out_max == 0) return -1;
    out[0] = '\0';
    out_sink_t o = { out, out_max, 0 };
    return run_script(src, len, &o);
}

/* Boot self-test: proves the interpreter works inside the kernel (not just in host tests). */
void care_lang_selftest(void) {
    static const char src[] =
        "func fib(n) { if n < 2 { return n; } return fib(n - 1) + fib(n - 2); }\n"
        "var l = []; for i in range(6) { push(l, fib(i)); }\n"
        "var m = {name: \"care\"}; m.v = len(l);\n"
        "print join(l, \",\") + \" \" + upper(m.name) + m.v;\n";
    char out[64];
    int rc = care_lang_exec_buf(src, (u32)sizeof src - 1, out, sizeof out);
    bool ok = rc == 0 && kstrcmp(out, "0,1,1,2,3,5 CARE6\n") == 0;
    serial_write(ok ? "[care] language self-test ok\n" : "[care] language self-test FAILED\n");
}

/* Syntax check only: parses src and reports the first error, runs nothing. */
int care_lang_check(const char *src, u32 len) {
    g_cl_err_line = 0; g_cl_err_msg[0] = '\0';
    if (!src || len == 0) return -1;
    cv_vm *vm = cv_new(0);
    if (!vm) return -1;
    care_lang_register_host(vm);
    bool ok = cv_load(vm, src, len);
    if (!ok) {
        g_cl_err_line = cv_error_line(vm);
        kstrncpy(g_cl_err_msg, cv_error(vm), sizeof g_cl_err_msg - 1);
        g_cl_err_msg[sizeof g_cl_err_msg - 1] = '\0';
    }
    cv_free(vm);
    return ok ? 0 : -1;
}
