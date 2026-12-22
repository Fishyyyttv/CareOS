/* =============================================================================
 * CareOS gui/fassoc.c -- file association registry and opener
 * UI overlays (Open with / Default apps) live in fassoc_ui.c.
 * ============================================================================= */
#include "fassoc.h"
#include "clipboard.h"
#include "webopen.h"
#include "../apps/apps_common.h"
#ifdef CAREOS_QA_LINUX_TERM
#include "canvas.h"
#endif

window_t *app_photos_open(const char *path);

typedef struct {
    char        ext[8];
    const char *mime;
    const char *label;
    app_id_t    h[FASSOC_MAX_HANDLERS];
    u8          nh;
    app_id_t    user;          /* user-chosen default, APP_NONE = built-in */
} ftype_t;

static ftype_t s_types[FASSOC_MAX_TYPES];
static u32     s_ntypes = 0;
static bool    s_init = false, s_loaded = false;

static const char *const APP_NAMES[] = {
    [APP_NONE] = "None", [APP_TERMINAL] = "Terminal", [APP_NOTES] = "Notes", [APP_FILES] = "Files",
    [APP_SYSMON] = "System Monitor", [APP_CALC] = "Calculator", [APP_ABOUT] = "About", [APP_HELP] = "Help",
    [APP_BROWSER] = "Browser", [APP_SETTINGS] = "Settings", [APP_PKGMGR] = "Packages",
    [APP_EDITOR] = "Editor", [APP_PAINT] = "Paint", [APP_CLOCK] = "Clock", [APP_CALENDAR] = "Calendar", [APP_NETMON] = "Network", [APP_LINUX] = "Linux",
    [APP_USERS] = "Users", [APP_MAZE] = "Maze", [APP_3D] = "3D", [APP_DOOM] = "DOOM", [APP_PHOTOS] = "Photos",
};
#define N_APP_NAMES ((u32)(sizeof APP_NAMES / sizeof APP_NAMES[0]))

const char *fassoc_app_name(app_id_t app) {
    return ((u32)app < N_APP_NAMES && APP_NAMES[app]) ? APP_NAMES[app] : "App";
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool ieq(const char *a, const char *b) {
    while (*a && *b) { if (lower(*a) != lower(*b)) return false; a++; b++; }
    return *a == *b;
}

app_id_t fassoc_app_from_name(const char *name) {
    if (!name) return APP_NONE;
    for (u32 i = 1; i < N_APP_NAMES; i++) if (APP_NAMES[i] && ieq(APP_NAMES[i], name)) return (app_id_t)i;
    return APP_NONE;
}

static ftype_t *find_ext(const char *ext) {
    for (u32 i = 0; i < s_ntypes; i++) if (ieq(s_types[i].ext, ext)) return &s_types[i];
    return NULL;
}

static const char *ext_of(const char *name) {
    const char *dot = name ? kstrrchr(name, '.') : NULL;
    return (dot && dot[1]) ? dot + 1 : NULL;
}

bool fassoc_register(const char *ext, const char *mime, const char *label, app_id_t handler) {
    if (!ext || !ext[0] || kstrlen(ext) >= sizeof(((ftype_t *)0)->ext)) return false;
    if (*ext == '.') ext++;
    ftype_t *t = find_ext(ext);
    if (!t) {
        if (s_ntypes >= FASSOC_MAX_TYPES) return false;
        t = &s_types[s_ntypes++];
        kmemset(t, 0, sizeof *t);
        for (u32 i = 0; ext[i] && i < sizeof t->ext - 1; i++) t->ext[i] = lower(ext[i]);
        t->mime = mime ? mime : "application/octet-stream";
        t->label = label ? label : "File";
    }
    if (handler != APP_NONE) {
        for (u32 i = 0; i < t->nh; i++) if (t->h[i] == handler) return true;
        if (t->nh >= FASSOC_MAX_HANDLERS) return false;
        t->h[t->nh++] = handler;
    }
    return true;
}

static void init_builtin(void) {
    static const struct { const char *ext, *mime, *label; app_id_t a, b; } T[] = {
        { "txt",  "text/plain",       "Text file",       APP_EDITOR, APP_NOTES },
        { "md",   "text/markdown",    "Markdown note",   APP_NOTES,  APP_EDITOR },
        { "log",  "text/plain",       "Log file",        APP_EDITOR, APP_NOTES },
        { "cfg",  "text/plain",       "Config file",     APP_EDITOR, APP_NONE },
        { "ini",  "text/plain",       "Config file",     APP_EDITOR, APP_NONE },
        { "conf", "text/plain",       "Config file",     APP_EDITOR, APP_NONE },
        { "json", "application/json", "JSON data",       APP_EDITOR, APP_NOTES },
        { "csv",  "text/csv",         "CSV table",       APP_EDITOR, APP_NOTES },
        { "c",    "text/x-csrc",      "C source",        APP_EDITOR, APP_NONE },
        { "h",    "text/x-chdr",      "C header",        APP_EDITOR, APP_NONE },
        { "sh",   "text/x-shellscript", "Shell script",  APP_EDITOR, APP_TERMINAL },
        { "css",  "text/css",         "Stylesheet",      APP_EDITOR, APP_NONE },
        { "js",   "text/javascript",  "JavaScript",      APP_EDITOR, APP_NONE },
        { "html", "text/html",        "Web page",        APP_BROWSER, APP_EDITOR },
        { "htm",  "text/html",        "Web page",        APP_BROWSER, APP_EDITOR },
        { "cl",   "text/x-care",      "Care script",     APP_EDITOR, APP_TERMINAL },
        { "care", "text/x-care",      "Care script",     APP_EDITOR, APP_TERMINAL },
        { "cwidget", "text/x-cwidget", "Widget",         APP_EDITOR, APP_NONE },
        { "deb",  "application/vnd.debian.binary-package", "App package", APP_TERMINAL, APP_NONE },
        { "png",  "image/png",        "PNG image",       APP_PHOTOS, APP_NONE },
        { "bmp",  "image/bmp",        "Bitmap image",    APP_PHOTOS, APP_NONE },
        { "tga",  "image/x-tga",      "TGA image",       APP_PHOTOS, APP_NONE },
        { "qoi",  "image/x-qoi",      "QOI image",       APP_PHOTOS, APP_NONE },
        { "cri",  "image/x-cri",      "CareOS image",    APP_PHOTOS, APP_NONE },
    };
    for (u32 i = 0; i < sizeof T / sizeof T[0]; i++) {
        fassoc_register(T[i].ext, T[i].mime, T[i].label, T[i].a);
        if (T[i].b != APP_NONE) fassoc_register(T[i].ext, T[i].mime, T[i].label, T[i].b);
    }
}

/* -- Persistence: "<home>/.fassoc" lines "ext=App Name" ---------------------- */
static fs_node_t *conf_node(bool create) {
    char home[64]; app_home_path(home);
    fs_node_t *d = vfs_resolve_path(home);
    if (!d) return NULL;
    fs_node_t *f = vfs_find(d, ".fassoc");
    if (!f && create) f = vfs_mkfile(d, ".fassoc");
    return f;
}

static void load_user(void) {
    s_loaded = true;
    fs_node_t *f = conf_node(false);
    if (!f || !f->size) return;
    const char *p = vfs_file_str(f);
    while (*p) {
        char ext[8], nm[24]; u32 e = 0, n = 0;
        while (*p && *p != '=' && *p != '\n') { if (e < sizeof ext - 1) ext[e++] = *p; p++; }
        ext[e] = '\0';
        if (*p == '=') {
            p++;
            while (*p && *p != '\n') { if (n < sizeof nm - 1) nm[n++] = *p; p++; }
            nm[n] = '\0';
            ftype_t *t = find_ext(ext);
            app_id_t a = fassoc_app_from_name(nm);
            if (t && a != APP_NONE) t->user = a;
        }
        while (*p == '\n') p++;
    }
}

static void save_user(void) {
    char buf[FASSOC_MAX_TYPES * 40]; u32 o = 0;
    for (u32 i = 0; i < s_ntypes; i++) {
        if (s_types[i].user == APP_NONE) continue;
        const char *nm = fassoc_app_name(s_types[i].user);
        u32 need = (u32)(kstrlen(s_types[i].ext) + kstrlen(nm) + 2);
        if (o + need >= sizeof buf) break;
        kstrcpy(buf + o, s_types[i].ext); o += (u32)kstrlen(s_types[i].ext);
        buf[o++] = '=';
        kstrcpy(buf + o, nm); o += (u32)kstrlen(nm);
        buf[o++] = '\n';
    }
    fs_node_t *f = conf_node(true);
    if (f) vfs_write(f, buf, o);
}

static void ensure(void) {
    if (!s_init) { s_init = true; init_builtin(); }
    if (!s_loaded && user_current_name()[0]) load_user();
}

/* -- Queries --------------------------------------------------------------- */
static ftype_t *type_of(const char *filename) {
    ensure();
    const char *e = ext_of(filename);
    return e ? find_ext(e) : NULL;
}

const char *fassoc_mime_for(const char *filename) {
    ftype_t *t = type_of(filename);
    return t ? t->mime : "application/octet-stream";
}
const char *fassoc_label_for(const char *filename) {
    ftype_t *t = type_of(filename);
    return t ? t->label : "File";
}
static app_id_t opener(const ftype_t *t) {
    if (!t->nh) return APP_NONE;
    app_id_t a = t->user != APP_NONE ? t->user : t->h[0];
    if (a == APP_BROWSER && !webopen_is_firefox()) a = t->nh > 1 ? t->h[1] : APP_NONE;     /* CareOS's own shows no files */
    return a;
}
app_id_t fassoc_default_app(const char *filename) {
    ftype_t *t = type_of(filename);
    return t ? opener(t) : APP_NONE;
}
u32 fassoc_handlers(const char *filename, app_id_t *out, u32 max) {
    ftype_t *t = type_of(filename);
    u32 n = 0;
    if (!t) return 0;
    for (u32 i = 0; i < t->nh && n < max; i++) if (t->h[i] != APP_BROWSER || webopen_is_firefox()) out[n++] = t->h[i];
    return n;
}
bool fassoc_set_default(const char *ext, app_id_t app) {
    ensure();
    if (ext && *ext == '.') ext++;
    ftype_t *t = ext ? find_ext(ext) : NULL;
    if (!t) return false;
    t->user = app;
    save_user();
    return true;
}
u32 fassoc_type_count(void) { ensure(); return s_ntypes; }
bool fassoc_type_at(u32 i, const char **ext, const char **mime, const char **label, app_id_t *def) {
    ensure();
    if (i >= s_ntypes) return false;
    ftype_t *t = &s_types[i];
    if (ext) *ext = t->ext;
    if (mime) *mime = t->mime;
    if (label) *label = t->label;
    if (def) *def = opener(t);
    return true;
}

/* -- Opening ---------------------------------------------------------------- */
static window_t *open_app(app_id_t app, const char *title, i32 wpct, i32 hpct) {
    window_t *w = wm_find_app(app);
    if (w) {
        if (w->minimized) wm_minimize(w);
        wm_focus(w);
        return w;
    }
    w = wm_open(app, title, 60, 40, (i32)SCREEN_W * wpct / 100, (i32)SCREEN_H * hpct / 100);
    return w && w->app == app ? w : NULL;       /* for an app that is not installed CareHub opens instead */
}

bool fassoc_line(char *out, u32 cap, const char *before, const char *path) {
    u32 o = (u32)kstrlen(before);
    if (o + 2 > cap) return false;
    kstrcpy(out, before);
    for (const char *q = path; *q; q++) {
        if ((u8)*q < 32 || o + 4 > cap) return false;
        if (*q == '"' || *q == '\\') out[o++] = '\\';
        out[o++] = *q;
    }
    out[o++] = '"'; out[o] = '\0';
    return true;
}

bool fassoc_open_with(const char *path, app_id_t app) {
    if (!path || !path[0]) return false;
    fs_node_t *f = vfs_resolve_path(path);
    if (!f || f->type != FS_FILE) return false;
    switch (app) {
    case APP_EDITOR: {
        window_t *w = open_app(APP_EDITOR, "Editor", 65, 70);
        return w && app_editor_open_path(w, path);
    }
    case APP_NOTES: {
        window_t *w = open_app(APP_NOTES, "Notes", 60, 70);
        if (!w) return false;
        clip_override_text(CLIP_TEXT, vfs_file_str(f), f->size);
        wm_handle_key(0x16, w);
        clip_override_end();
        return true;
    }
    case APP_PHOTOS:
        return app_photos_open(path) != NULL;
    case APP_BROWSER:
        return webopen_file(path);
    case APP_TERMINAL: {
        char cmd[FS_PATH_MAX + 8];
        const char *e = ext_of(f->name);
        if (e && ieq(e, "deb")) {                                      /* an app: the installer asks for the password */
            char line[256];
            if (!fassoc_line(line, sizeof line, "care install \"/careos", path)) return false;        /* CareOS's file, not one of that name on the Linux disk */
            window_t *tw = open_app(APP_TERMINAL, "Terminal", 55, 60);
            if (tw) app_terminal_run(tw, line);
            return tw != NULL;
        }
        if (e && (ieq(e, "cl") || ieq(e, "care"))) { if (!fassoc_line(cmd, sizeof cmd, "care \"", path)) return false; }
        else { kstrcpy(cmd, "cat "); kstrncpy(cmd + 4, path, FS_PATH_MAX - 1); }
        window_t *tw = open_app(APP_TERMINAL, "Terminal", 55, 60);
        if (!tw) return false;
        app_terminal_run(tw, cmd);
        return true;
    }
    default:
        return false;
    }
}

bool fassoc_open(const char *path) {
    if (!path) return false;
    const char *nm = kstrrchr(path, '/');
    nm = nm ? nm + 1 : path;
    app_id_t a = fassoc_default_app(nm);
    if (a == APP_NONE) return false;
    if (!fassoc_open_with(path, a)) return false;
    shell_recent_note(path);                       /* Home: "Jump back in" */
    return true;
}

#ifdef CAREOS_QA_LINUX_TERM
/* QA: a Terminal that has run Linux busybox pipelines and Debian's python3 (phase 2 and 3 screenshots). */
void qa_linux_term(void) {
    static const char *const cmds[] = {
        "linux busybox sh -c \"ls /careos/System | sort -r | head -n 3\"",
        "linux busybox sh -c \"echo hello from a pipe | wc -c\"",
        "linux hello_dyn",
        "linux python3 -c \"print('hi')\"",
        "linux curl -sSI https://example.com",
    };
    window_t *tw = open_app(APP_TERMINAL, "Terminal", 60, 70);
    if (!tw) return;
    for (u32 i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        /* The same command once more with its output on serial, so a failure is readable. */
        extern void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap);
        static char out[4096];
        char line[128]; kstrncpy(line, cmds[i], sizeof line - 1); line[sizeof line - 1] = 0;
        extern int linux_split_args(char *line, char **argv, int max);
        char *argv[16]; int argc = linux_split_args(line, argv, 16);
        linux_command(NULL, argc, argv, out, sizeof out);
        serial_write("[linux-term] $ "); serial_write(cmds[i]); serial_write("\n");
        serial_write(out);
        app_terminal_run(tw, cmds[i]);
    }
#ifdef CAREOS_QA_WEB
    /* eight seconds of download while CareOS's own browser opens a page (qa/linux/netserver.py) */
    app_terminal_run(tw, "linux curl -sSk --limit-rate 1M -o /dev/null -w %{size_download}/%{http_code} https://10.0.2.2:18443/big");
#endif
    canvas_reveal(tw);
    serial_write("[linux-test] terminal shown\n");
}
#endif
