/* CareOS -- gui/launcher.c: Home (CareOS Next)
 *
 * One surface for search, Flows, recent work and every app. It opens once
 * after login, from the Shelf's Home button and on the Care key (Super, or
 * Ctrl+Space inside a virtual machine). The desktop behind it dims and blurs
 * -- the one place CareOS uses blur -- and the sheet rises 14 px.
 *
 *   browsing   greeting + "Resume <Flow>", the Flows as you left them, what is
 *              open across them ("Jump back in"), all apps
 *   searching  apps, files, settings and actions in one ranked list, from the
 *              Universal Search core (apps/usearch.h); Enter opens the first
 *              result, Esc closes Home
 *
 * The file keeps the launcher_* entry points the frame loop already calls.
 */
#include "kernel.h"
#include "textglue.h"
#include "appdb.h"
#include "canvas.h"
#include "careshell.h"
#include "gui.h"
#include "wl/wl_apps.h"
#include "ui.h"
#include "tokens.h"
#include "icon.h"
#include "glass.h"
#include "desktops.h"
#include "fassoc.h"
#include "spring.h"
#include "webopen.h"
#include "../apps/usearch.h"
#include "../apps/search_core.h"
#include "damage.h"

static rect_t s_field_dmg;                               /* search field, set as it is drawn */

void shell_launch(app_id_t app, const char *name);       /* gui/taskbar.c */
void usearch_register(void);                             /* gui/usearch_ui.c: the built-in providers */

const char *shell_app_name(app_id_t app);                /* gui/taskbar.c */

#define HOME_ROW_H   44
#define HOME_ROWS    8
#define HOME_HEAD_H  28                                  /* a result group's header */
#define HOME_CARD_H  (12 + 104 + 10 + 18 + 12)
#define HOME_APP_W   86                                  /* .happ: 86 wide, 2 px grid gap */
#define HOME_APP_GAP 2
#define HOME_APP_ICON 42
#define HOME_APP_H   (8 + HOME_APP_ICON + 8 + 18 + 8)
#define HOME_ADD_W   120

/* Home's Apps grid holds the main apps only, in the canvas's order. Every other
 * app (games, About, Help, packages) is one search away. */
static const struct { app_id_t app; const char *token; const char *label; } HOME_APPS[] = {
    { APP_FILES,    "files",      "Files"      }, { APP_TERMINAL, "terminal",   "Terminal"   },
    { APP_EDITOR,   "studio",     "Editor"     }, { APP_NOTES,    "notes",      "Notes"      },
    { APP_BROWSER,  "browser",    "Browser"    }, { APP_CALENDAR, "calendar",   "Calendar"   },
    { APP_CLOCK,    "clock",      "Clock"      }, { APP_CALC,     "calculator", "Calculator" },
    { APP_PHOTOS,   "photos",     "Photos"     }, { APP_PKGMGR,   "packages",   "Packages"   },
    { APP_SYSMON,   "sysmon",     "Monitor"    }, { APP_SETTINGS, "settings",   "Settings"   },
};
#define HOME_NAPPS ((u32)(sizeof HOME_APPS / sizeof HOME_APPS[0]))

typedef struct { const char *token; app_id_t app; } launcher_token_t;

/* exec "builtin:<token>" -> window to open. */
static const launcher_token_t launcher_apps[] = {
    { "terminal",   APP_TERMINAL }, { "files",    APP_FILES    },
    { "studio",     APP_EDITOR   }, { "browser",  APP_BROWSER  },
    { "netmon",     APP_NETMON   }, { "settings", APP_SETTINGS },
    { "sysmon",     APP_SYSMON   }, { "users",    APP_USERS    },
    { "packages",   APP_PKGMGR   }, { "calculator", APP_CALC   },
    { "clock",      APP_CLOCK    }, { "notes",    APP_NOTES    },
    { "calendar",   APP_CALENDAR },
    { "paint",      APP_PAINT    }, { "about",    APP_ABOUT    },
    { "photos",     APP_PHOTOS   },
    { "timeline",   APP_TIMELINE }, { "themes",   APP_THEMESTUDIO },
    { "help",       APP_HELP     }, { "maze",     APP_MAZE     },
    { "3d",         APP_3D       }, { "doom",     APP_DOOM     },
    { "pip",        APP_PIP      }, { "careflow",  APP_CAREFLOW },
};

/* icon token -> glyph, for registry entries that are not builtins. */
static const launcher_token_t launcher_icons[] = {
    { "terminal", APP_TERMINAL }, { "files",    APP_FILES    },
    { "editor",   APP_EDITOR   }, { "browser",  APP_BROWSER  },
    { "netmon",   APP_NETMON   }, { "settings", APP_SETTINGS },
    { "sysmon",   APP_SYSMON   }, { "users",    APP_USERS    },
    { "packages", APP_PKGMGR   }, { "calc",     APP_CALC     },
    { "clock",    APP_CLOCK    }, { "notes",    APP_NOTES    },
    { "calendar", APP_CALENDAR },
    { "paint",    APP_PAINT    }, { "about",    APP_ABOUT    },
    { "photos",   APP_PHOTOS   },
    { "timeline", APP_TIMELINE }, { "themes",   APP_THEMESTUDIO },
    { "help",     APP_HELP     }, { "generic",  APP_PKGMGR   },
    { "pip",      APP_PIP      }, { "careflow", APP_CAREFLOW },
};

static app_id_t launcher_lookup(const launcher_token_t *table, u32 n, const char *token, app_id_t fallback) {
    if (!token) return fallback;
    for (u32 i = 0; i < n; i++)
        if (kstrcmp(table[i].token, token) == 0) return table[i].app;
    return fallback;
}

static app_id_t launcher_app_id(const app_entry_t *e) {
    return launcher_lookup(launcher_apps, sizeof(launcher_apps) / sizeof(launcher_apps[0]),
                           appdb_builtin_token(e), APP_NONE);
}

static app_id_t launcher_icon_id(const app_entry_t *e) {
    return launcher_lookup(launcher_icons, sizeof(launcher_icons) / sizeof(launcher_icons[0]),
                           e->icon, APP_PKGMGR);
}

/* Shared with Universal Search (gui/usearch_ui.c). */
app_id_t launcher_entry_app(const app_entry_t *e) { return launcher_app_id(e); }

/* ---- State ------------------------------------------------------------------------- */
static char        s_q[US_QUERY_MAX];
static u32         s_qcaret, s_qanchor;       /* caret and selection in the find field */
static struct tundo *s_qundo;
static u32         s_qlen = 0;
static us_result_t s_res[US_MAX_RESULTS];
static u32         s_nres = 0;
static int         s_sel = 0;
static sc_group_t  s_grp[SC_GROUP_MAX];       /* the results under headers (apps/search_core.c) */
static u32         s_ngrp = 0;
static u32         s_shown = HOME_ROWS;       /* rows that fit, from the last draw */
static bool        prev_open = false;
static i32         s_app_scroll = 0;          /* rows scrolled in the Apps grid */

/* The blurred, dimmed desktop behind Home, built once per opening. */
static u32 *s_backdrop = NULL;
static i32  s_backdrop_w = 0, s_backdrop_h = 0;
static bool s_backdrop_ok = false;

static spring_t s_anim;                       /* 0 = closed, SPRING_ONE = open */
static bool     s_anim_ready = false;
static u32      s_anim_ms = 0;

#define HOME_LOCAL 0xFE                       /* us_result_t.provider of a result Home made itself */
void shell_launch_new(app_id_t app);          /* gui/taskbar.c */

static void home_close(void) { launcher_open = false; }

static void run_search(void) {
    usearch_register();
    us_query_t parsed;
    s_nres = s_qlen ? us_search(s_q, s_res, US_MAX_RESULTS, &parsed) : 0;
    /* "Another Files / Notes window" is matched on the typed text itself: the
     * search grammar reads "... files" as a file filter and would drop it. */
    if (s_qlen >= 3) {
        static const struct { const char *title; app_id_t app; } MORE[7] = {
            { "Another Files window", APP_FILES }, { "Another Notes window", APP_NOTES },
            { "Another Terminal window", APP_TERMINAL }, { "Another Calculator window", APP_CALC },
            { "Another Photos window", APP_PHOTOS }, { "Another Paint window", APP_PAINT },
            { "Another Help window", APP_HELP } };
        for (u32 k = 0; k < 7; k++) {
            if (us_match(s_q, MORE[k].title) <= 0) continue;
            if (s_nres == US_MAX_RESULTS) s_nres--;
            for (u32 i = s_nres; i > 0; i--) s_res[i] = s_res[i - 1];
            us_result_init(&s_res[0], US_K_ACTION);
            us_set(s_res[0].title, sizeof s_res[0].title, MORE[k].title);
            us_set(s_res[0].subtitle, sizeof s_res[0].subtitle, "A second window, side by side");
            s_res[0].provider = HOME_LOCAL;
            s_res[0].id = (u32)MORE[k].app;
            s_nres++;
        }
    }
    s_ngrp = sc_group(s_res, s_nres, s_grp, SC_GROUP_MAX);   /* Top hit, then by kind */
    if (s_sel >= (int)s_nres) s_sel = s_nres ? (int)s_nres - 1 : 0;
    if (s_sel < 0) s_sel = 0;
}

/* ---- Actions that only Home knows: Flows and window arrangement ---------------------- */
enum { HA_TILE = 1, HA_FOCUS, HA_NEW_FLOW, HA_NEW_FILES, HA_NEW_NOTES, HA_LAYOUT_SAVE, HA_LAYOUT_RESTORE, HA_FLOW0 = 16 };
void shell_launch_new(app_id_t app);                     /* gui/taskbar.c */

static void home_actions_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->raw[0]) return;
    us_result_t r;
    {
        static const char *const kw[] = { "tile every window", "tile windows arrange grid", NULL };
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, "Tile every window");
        us_set(r.subtitle, sizeof r.subtitle, "Arrange this Flow in a grid");
        r.id = HA_TILE; r.nact = 1; r.act[0] = "Run";
        r.score = us_match_any(q->raw, kw);
        if (r.score) us_emit(out, &r);
    }
    {
        bool on = wm_flow_focus(g_current_desktop);
        static const char *const kw[] = { "focus", "do not disturb dnd quiet hold notifications", NULL };
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, on ? "Turn Focus off" : "Start Focus");
        us_set(r.subtitle, sizeof r.subtitle, "Hold notifications while this Flow is in front");
        r.id = HA_FOCUS; r.nact = 1; r.act[0] = "Run";
        r.score = us_match_any(q->raw, kw);
        if (r.score) us_emit(out, &r);
    }
    {
        static const char *const kf[] = { "another files window", "second files window new", NULL };
        static const char *const kn[] = { "another notes window", "second notes window new", NULL };
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, "Another Files window");
        us_set(r.subtitle, sizeof r.subtitle, "A second window, side by side");
        r.id = HA_NEW_FILES; r.nact = 1; r.act[0] = "Open";
        r.score = us_match_any(q->raw, kf);
        if (r.score) us_emit(out, &r);
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, "Another Notes window");
        us_set(r.subtitle, sizeof r.subtitle, "A second window, side by side");
        r.id = HA_NEW_NOTES; r.nact = 1; r.act[0] = "Open";
        r.score = us_match_any(q->raw, kn);
        if (r.score) us_emit(out, &r);
    }
    {   /* Flow layouts (daily/flows, gui/wm_session.c). */
        static const char *const ks[] = { "save layout", "save flow layout remember windows workspace", NULL };
        static const char *const kr[] = { "restore layout", "restore flow layout windows back workspace", NULL };
        char sub[US_TITLE_MAX];
        ksprintf(sub, "Remember where %s's windows are", wm_desktop_name(g_current_desktop));
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, "Save this Flow's layout");
        us_set(r.subtitle, sizeof r.subtitle, sub);
        r.id = HA_LAYOUT_SAVE; r.nact = 1; r.act[0] = "Save";
        r.score = us_match_any(q->raw, ks);
        if (r.score) us_emit(out, &r);
        if (wm_flow_layout_exists(g_current_desktop)) {
            ksprintf(sub, "Put %s's windows back where they were saved", wm_desktop_name(g_current_desktop));
            us_result_init(&r, US_K_ACTION);
            us_set(r.title, sizeof r.title, "Restore saved layout");
            us_set(r.subtitle, sizeof r.subtitle, sub);
            r.id = HA_LAYOUT_RESTORE; r.nact = 1; r.act[0] = "Restore";
            r.score = us_match_any(q->raw, kr);
            if (r.score) us_emit(out, &r);
        }
    }
    if (wm_flow_can_add()) {
        static const char *const kw[] = { "new flow", "add flow workspace desktop", NULL };
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, "New Flow");
        us_set(r.subtitle, sizeof r.subtitle, "A workspace with a memory");
        r.id = HA_NEW_FLOW; r.nact = 1; r.act[0] = "Run";
        r.score = us_match_any(q->raw, kw);
        if (r.score) us_emit(out, &r);
    }
    for (u32 i = 0; i < wm_desktop_count(); i++) {
        if (i == g_current_desktop) continue;
        char t[US_TITLE_MAX];
        ksprintf(t, "Switch to %s", wm_desktop_name(i));
        const char *const kw[] = { wm_desktop_name(i), t, "flow switch", NULL };
        us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, t);
        us_set(r.subtitle, sizeof r.subtitle, "Flow");
        r.id = HA_FLOW0 + i; r.nact = 1; r.act[0] = "Switch";
        r.score = us_match_any(q->verb_open && q->text[0] ? q->text : q->raw, kw);   /* "open Study" */
        if (r.score) us_emit(out, &r);
    }
}

static bool home_actions_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    if (r->id == HA_TILE) wm_tile_all();
    else if (r->id == HA_FOCUS) wm_flow_set_focus(g_current_desktop, !wm_flow_focus(g_current_desktop));
    else if (r->id == HA_NEW_FLOW) shell_flow_new(true);
    else if (r->id == HA_NEW_FILES) shell_launch_new(APP_FILES);
    else if (r->id == HA_NEW_NOTES) shell_launch_new(APP_NOTES);
    else if (r->id == HA_LAYOUT_SAVE) wm_flow_layout_cmd(g_current_desktop, true);
    else if (r->id == HA_LAYOUT_RESTORE) wm_flow_layout_cmd(g_current_desktop, false);
    else if (r->id >= HA_FLOW0) wm_switch_desktop(r->id - HA_FLOW0);
    return true;
}

static void home_register(void) {
    static bool done = false;
    if (done) return;
    done = true;
    usearch_register();
    us_register_provider(&(us_provider_t){ "home", US_K_ACTION, 80, home_actions_search, home_actions_activate, NULL });
}

/* ---- Recent files ("Jump back in") ------------------------------------------------
 * Every file opened through its default app (gui/fassoc.c) is noted here, with
 * the Flow it was opened in. The list is kept per user in ~/.recents. */
#define RECENT_MAX 6
typedef struct { char path[112]; u8 flow; u32 at; } recent_t;   /* at: local minutes, see now_minutes */
static recent_t s_recent[RECENT_MAX];
static u32      s_nrecent;
static u32      s_recent_uid = 0xFFFFFFFFu;

/* Local wall-clock minutes since a fixed day (only differences are used). */
static u32 day_number(i32 y, i32 m, i32 d) {
    if (m <= 2) { y--; m += 12; }
    return (u32)(365 * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + d - 730000);
}
static u32 now_minutes(void) {
    rtc_time_t t;
    clock_read_local(&t);
    return day_number((i32)t.year, (i32)t.month, (i32)t.day) * 1440u + (u32)t.hour * 60u + t.minute;
}

/* "10 min ago", "Yesterday", "Monday", as the canvas's Jump back in rows. */
static void when_label(u32 at, char *out) {
    static const char *const WD[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    u32 now = now_minutes();
    if (!at || at > now) { kstrcpy(out, "Just now"); return; }
    u32 dd = now / 1440u - at / 1440u, dm = now - at;
    if (dd == 0) {
        if (dm < 1) kstrcpy(out, "Just now");
        else if (dm < 60) ksprintf(out, "%u min ago", dm);
        else ksprintf(out, "%u h ago", dm / 60u);
    } else if (dd == 1) kstrcpy(out, "Yesterday");
    else if (dd < 7) {
        rtc_time_t t;
        clock_read_local(&t);
        i32 wd = clock_day_of_week((i32)t.year, (i32)t.month, (i32)t.day);
        kstrcpy(out, WD[(u32)(wd + 7 * 2 - (i32)dd) % 7u]);
    } else ksprintf(out, "%u days ago", dd);
}

static void recents_load(void) {
    if (s_recent_uid == user_current_uid()) return;
    s_recent_uid = user_current_uid();
    s_nrecent = 0;
    fs_node_t *f = carehub_home_file(".recents", false);
    if (!f || !f->size || f->size > 2048) return;
    const char *s = vfs_file_str(f);
    u32 i = 0;
    while (i < f->size && s_nrecent < RECENT_MAX) {
        u32 a = i;
        while (i < f->size && s[i] != '\n') i++;
        u32 len = i - a;
        i++;
        /* "F /path" (older files) or "F MINUTES /path" */
        if (len < 4 || s[a] < '0' || s[a] > '9' || s[a + 1] != ' ') continue;
        u32 p = a + 2, at = 0;
        while (p < a + len && s[p] >= '0' && s[p] <= '9') at = at * 10u + (u32)(s[p++] - '0');
        if (p > a + 2) { if (p >= a + len || s[p] != ' ') continue; p++; }
        u32 plen = a + len - p;
        if (p >= a + len || s[p] != '/' || plen >= sizeof s_recent[0].path) continue;
        s_recent[s_nrecent].flow = (u8)(s[a] - '0');
        s_recent[s_nrecent].at = at;
        kmemcpy(s_recent[s_nrecent].path, s + p, plen);
        s_recent[s_nrecent].path[plen] = 0;
        s_nrecent++;
    }
}

static void recents_save(void) {
    fs_node_t *f = carehub_home_file(".recents", true);
    if (!f) return;
    char buf[RECENT_MAX * 128 + 4]; u32 n = 0;
    for (u32 i = 0; i < s_nrecent; i++) {
        ksprintf(buf + n, "%u %u %s\n", (u32)s_recent[i].flow % 10u, s_recent[i].at, s_recent[i].path);
        n += (u32)kstrlen(buf + n);
    }
    vfs_write(f, buf, n);
}

void shell_recent_note(const char *path) {
    if (!path || path[0] != '/' || kstrlen(path) >= sizeof s_recent[0].path) return;
    recents_load();
    u32 at = s_nrecent < RECENT_MAX ? s_nrecent : RECENT_MAX - 1;
    for (u32 i = 0; i < s_nrecent; i++) if (!kstrcmp(s_recent[i].path, path)) { at = i; break; }
    for (u32 i = at; i > 0; i--) s_recent[i] = s_recent[i - 1];        /* newest first */
    kstrcpy(s_recent[0].path, path);
    s_recent[0].flow = (u8)g_current_desktop;
    s_recent[0].at = now_minutes();
    if (at == s_nrecent && s_nrecent < RECENT_MAX) s_nrecent++;
    recents_save();
}

/* The recent paths, newest first, for Care Search's recent-files provider. */
u32 shell_recent_paths(const char **out, u32 max) {
    recents_load();
    u32 n = s_nrecent < max ? s_nrecent : max;
    for (u32 i = 0; i < n; i++) out[i] = s_recent[i].path;
    return n;
}

/* ---- Launching --------------------------------------------------------------------------- */
void home_open_entry(const app_entry_t *entry) {
    if (!entry) return;
    home_close();
    app_id_t app = launcher_app_id(entry);
    if (app != APP_NONE) { shell_launch(app, entry->name); return; }
    /* A package whose exec is a .cl file is a script app: it gets a window. */
    u32 el = (u32)kstrlen(entry->exec);
    if (el > 3 && !kstrcmp(entry->exec + el - 3, ".cl")) {
        fs_node_t *f = vfs_resolve_path(entry->exec);
        if (!f || f->type != FS_FILE) { notify_push(entry->name, "Its script is missing", COL_RED); return; }
        app_script_open_src(entry->name, entry->id, vfs_file_str(f), f->size, app_script_parse_perms(entry->permissions));
        return;
    }
    char out[512];
    if (appdb_launch(entry, out, sizeof(out)) != 0) { notify_push(entry->name, "Failed to launch", COL_RED); return; }
    notify_push(entry->name, out[0] ? out : "Finished", COL_ACCENT);
}

static const app_entry_t *entry_for_token(const char *tok) {
    for (u32 i = 0; i < appdb_count(); i++) {
        const app_entry_t *e = appdb_get(i);
        const char *t = e ? appdb_builtin_token(e) : NULL;
        if (t && !kstrcmp(t, tok)) return e;
    }
    return NULL;
}

/* A tile of the Apps grid: through its registry entry when it has one (so the
 * window is titled as everywhere else), else straight to the built-in. */
static void home_open_app(u32 k) {
    if (k >= HOME_NAPPS) { home_close(); wl_prog_start(wl_home_prog(k - HOME_NAPPS)); return; }
    const app_entry_t *e = entry_for_token(HOME_APPS[k].token);
    if (e) { home_open_entry(e); return; }
    home_close();
    shell_launch(HOME_APPS[k].app, shell_app_name(HOME_APPS[k].app));
}

static void activate_result(u32 i) {
    if (i >= s_nres) return;
    us_result_t r = s_res[i];
    if (r.provider == HOME_LOCAL) { home_close(); shell_launch_new((app_id_t)r.id); return; }
    if (r.kind == US_K_APP) {                     /* through the shell, so other-Flow windows are handled */
        const app_entry_t *e = appdb_find(r.payload);
        if (e) { home_open_entry(e); return; }
    }
    if (us_activate(&r, 0)) home_close();
}

/* ---- Hit list (shared by draw and click) ---------------------------------------------------- */
enum { H_NONE = 0, H_RESULT, H_RESUME, H_FLOW, H_ADD_FLOW, H_WINDOW, H_APP, H_RECENT };
typedef struct { rect_t r; u8 kind; u32 arg; } hit_t;
#define HIT_MAX 96
static hit_t s_hits[HIT_MAX];
static u32   s_nhits;
static rect_t s_apps_area;

static void hit(rect_t r, u8 kind, u32 arg) {
    if (s_nhits < HIT_MAX) { s_hits[s_nhits].r = r; s_hits[s_nhits].kind = kind; s_hits[s_nhits].arg = arg; s_nhits++; }
}
static bool hov(const mouse_t *m, rect_t r) { return m && rect_contains(r, m->x, m->y); }
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }
static i32 tw(const char *s, u32 slot, font_weight_t w) { return gfx_str_role_width(s, FONT_ROLE_UI, slot, w); }

/* ---- Backdrop -------------------------------------------------------------------------------- */
static i32 home_foot(void) { return canvas_on() ? 0 : TASKBAR_H; }      /* what the Shelf keeps at the bottom */
static void build_backdrop(void) {
    i32 sw = (i32)SCREEN_W, h = (i32)SCREEN_H - home_foot();
    if (!s_backdrop || s_backdrop_w != sw || s_backdrop_h != h) {
        if (s_backdrop) kfree(s_backdrop);
        s_backdrop = (u32 *)kmalloc((size_t)sw * (size_t)h * 4u);
        s_backdrop_w = sw; s_backdrop_h = h;
    }
    s_backdrop_ok = false;
    if (!s_backdrop || !g_target || !g_target->pixels) return;
    u32 st = g_target->pitch / 4u;
    /* blur(18px) of the live desktop, then the --scrim tint, baked in once. The
     * screen itself is left untouched so the opening can fade between the two.
     * With "Reduce transparency" the scrim is drawn without the blur. */
    bool blurred = false;
    if (!ui_reduce_transparency()) {
        u32 *scratch = (u32 *)kmalloc((size_t)glass_scratch_words((u32)sw, (u32)h) * 4u);
        if (scratch) {
            glass_blur(g_target->pixels, st, (u32)sw, (u32)h, 18, s_backdrop, scratch);
            kfree(scratch);
            blurred = true;
        }
    }
    if (!blurred)
        for (i32 y = 0; y < h; y++) kmemcpy(s_backdrop + (u32)y * (u32)sw, g_target->pixels + (u32)y * st, (size_t)sw * 4u);
    u32 tint = g_theme->scrim;
    u8 a = blurred ? g_theme->scrim_alpha : (u8)(g_theme->scrim_alpha + 50 > 255 ? 255 : g_theme->scrim_alpha + 50);
    for (u32 i = 0; i < (u32)sw * (u32)h; i++) s_backdrop[i] = ui_mix(s_backdrop[i], tint, a);
    s_backdrop_ok = true;
}

/* ---- Drawing ------------------------------------------------------------------------------------- */
static ui_glyph_t kind_glyph(const us_result_t *r) {
    switch (r->kind) {
    case US_K_FILE:    return r->nact == 2 ? UI_GLYPH_FOLDER : UI_GLYPH_DOC;
    case US_K_SETTING: return UI_GLYPH_SLIDERS;
    case US_K_COMMAND: return UI_GLYPH_TERM;
    case US_K_HISTORY: return UI_GLYPH_CLOCK;
    case US_K_ACTION:  return UI_GLYPH_SPARK;
    case US_K_WEB:     return UI_GLYPH_GLOBE;
    case US_K_CALC:    return UI_GLYPH_CALC;
    case US_K_EVENT:   return UI_GLYPH_CALENDAR;
    default:           return UI_GLYPH_TILE;
    }
}
static const char *const KIND_NAME[US_K_COUNT] = { "App", "File", "Setting", "Command", "History", "Action", "Web", "Answer", "Event" };

static void entry_icon(const app_entry_t *e, i32 x, i32 y, i32 size) {
    app_id_t app = launcher_app_id(e);
    if (app != APP_NONE) ui_app_icon(ui_icon_for_app(app), x, y, size);
    else icon_draw(e->icon, x, y, size, launcher_icon_id(e), g_theme->ac);
}

/* A list surface: window colour, hairline, 14 radius, 6 padding. */
static void list_frame(rect_t r) {
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->surface);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->line);
}

static void draw_find(rect_t r) {
    ui_shadow(r, TK_R_FIND, false);
    u32 soft = tk_soft(g_theme->ground);
    for (i32 k = 3; k >= 1; k--)                         /* the field always has focus in Home */
        gfx_rect_rounded_outline(r.x - k, r.y - k, r.w + 2 * k, r.h + 2 * k, TK_R_FIND + k, soft);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_FIND, g_theme->surface);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_FIND, g_theme->ac);
    s_field_dmg = rect_make(r.x - 4, r.y - 4, r.w + 8, r.h + 8);   /* the caret's damage */
    ui_glyph(UI_GLYPH_SEARCH, r.x + 16, r.y + (r.h - 20) / 2, 20, g_theme->dim);
    const char *key = wm_pref_care_key() ? "Ctrl Space" : "Super";   /* Settings > Keyboard picks the hint */
    i32 kw = gfx_str_role_width(key, FONT_ROLE_MONO, 0, FONT_W_REGULAR) + 12;
    ui_kbd(r.x + r.w - 16 - kw, r.y + (r.h - 20) / 2, key);
    i32 tx = r.x + 16 + 20 + 12, ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 3, FONT_W_REGULAR), maxw = r.w - 48 - 16 - kw - 12;
    if (s_qlen == 0) {
        gfx_str_role_fit(tx, ty, maxw, "Find apps, files and settings, or type what you want to do",
                         g_theme->tx3, FONT_ROLE_UI, 3, FONT_W_REGULAR);
        if ((timer_ms() / 500) % 2 == 0) gfx_rect(tx - 1, ty + 1, 2, lh(3) - 2, g_theme->ac);
    } else {
        u32 ca = s_qcaret > s_qlen ? s_qlen : s_qcaret, an = s_qanchor > s_qlen ? s_qlen : s_qanchor;
        if (an != ca) {
            u32 a = an < ca ? an : ca, b = an < ca ? ca : an;
            i32 x0 = gfx_str_role_width_n(s_q, a, FONT_ROLE_UI, 3, FONT_W_REGULAR), x1 = gfx_str_role_width_n(s_q, b, FONT_ROLE_UI, 3, FONT_W_REGULAR);
            if (x1 > maxw) x1 = maxw;
            if (x0 < maxw) text_sel_band(tx + x0, tx + x1, ty - 1, lh(3) + 2);
        }
        gfx_str_role_fit(tx, ty, maxw, s_q, g_theme->ink, FONT_ROLE_UI, 3, FONT_W_REGULAR);
        if ((timer_ms() / 500) % 2 == 0) {
            i32 cw = gfx_str_role_width_n(s_q, ca, FONT_ROLE_UI, 3, FONT_W_REGULAR);
            if (cw > maxw) cw = maxw;
            gfx_rect(tx + cw + 1, ty + 1, 2, lh(3) - 2, g_theme->ac);
        }
    }
}

static void draw_results(i32 x, i32 y, i32 w, const mouse_t *m) {
    u32 shown = s_nres > HOME_ROWS ? HOME_ROWS : s_nres;
    if (shown == 0) {
        rect_t box = rect_make(x, y, w, 120);
        list_frame(box);
        char head[US_QUERY_MAX + 24];
        ksprintf(head, "Nothing matches \"%s\"", s_q);
        i32 hw = gfx_str_role_width(head, FONT_ROLE_UI, 2, FONT_W_BOLD);
        if (hw > w - 40) hw = w - 40;
        gfx_str_role_fit(x + (w - hw) / 2, y + 36, w - 40, head, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        const char *tip = "Try an app name, a file, a setting, or an action like \"dark\" or \"tile\".";
        i32 tipw = tw(tip, 1, FONT_W_REGULAR);
        gfx_str_role((x + (w - tipw) / 2), y + 36 + lh(2) + 8, tip, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    /* Rows under group headers; drop rows from the end until it all fits above the Shelf. */
    i32 room = (i32)SCREEN_H - home_foot() - 40 - y;
    for (;;) {
        u32 heads = 0;
        for (u32 g = 0; g < s_ngrp; g++) if (s_grp[g].first < shown) heads++;
        if (shown <= 1 || 12 + (i32)shown * HOME_ROW_H + (i32)heads * HOME_HEAD_H <= room) {
            rect_t box = rect_make(x, y, w, 12 + (i32)shown * HOME_ROW_H + (i32)heads * HOME_HEAD_H);
            list_frame(box);
            break;
        }
        shown--;
    }
    s_shown = shown;
    if (s_sel >= (int)shown) s_sel = (int)shown - 1;
    i32 ry = y + 6;
    for (u32 i = 0; i < shown; i++) {
        const us_result_t *r = &s_res[i];
        for (u32 g = 0; g < s_ngrp; g++) {
            if (s_grp[g].first != i) continue;
            /* .grp head: 11.5 px semibold label in --tx3, 14 px in from the row edge */
            ui_label(x + 6 + 10, gfx_role_label_y(ry, HOME_HEAD_H, FONT_ROLE_UI, 0, FONT_W_BOLD) + 2, s_grp[g].label);
            ry += HOME_HEAD_H;
        }
        rect_t row = rect_make(x + 6, ry, w - 12, HOME_ROW_H);
        ry += HOME_ROW_H;
        bool sel = (int)i == s_sel;
        if (sel || hov(m, row)) gfx_rect_rounded(row.x, row.y, row.w, row.h, TK_R_BUTTON, g_theme->hover);
        if (sel) {
            gfx_rect_rounded_outline(row.x, row.y, row.w, row.h, TK_R_BUTTON, g_theme->ac_line);
        }
        i32 ix = row.x + 10, iy = row.y + (row.h - 28) / 2;
        const app_entry_t *e = r->kind == US_K_APP ? appdb_find(r->payload) : NULL;
        if (e) entry_icon(e, ix, iy, 28);
        else if (r->kind == US_K_APP && r->id >= US_LINUX) wl_prog_icon(r->id - US_LINUX, ix, iy, 28);
        else {
            gfx_rect_rounded(ix, iy, 28, 28, TK_R_CONTROL, g_theme->card);
            ui_glyph(r->glyph != US_GLYPH_NONE ? (ui_glyph_t)r->glyph : kind_glyph(r), ix + 6, iy + 6, 16, g_theme->dim);
        }
        const char *kind = r->kind < US_K_COUNT ? KIND_NAME[r->kind] : "";
        i32 kw = tw(kind, 0, FONT_W_REGULAR);
        i32 tx = ix + 28 + 12, maxw = row.w - (tx - row.x) - kw - 24;
        gfx_str_role_fit(tx, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 2, FONT_W_REGULAR), maxw, r->title, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        i32 tused = gfx_str_role_width(r->title, FONT_ROLE_UI, 2, FONT_W_BOLD);
        if (r->subtitle[0] && tused + 16 < maxw)
            gfx_str_role_fit(tx + tused + 12, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), maxw - tused - 12, r->subtitle,
                             g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(row.x + row.w - 10 - kw, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), kind, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        hit(row, H_RESULT, i);
    }
    const char *foot = s_res[0].kind == US_K_CALC ? "Enter copies the answer  -  Up and Down move  -  Esc closes"
                                                  : "Enter opens the selected result  -  Up and Down move  -  Esc closes";
    i32 fw = tw(foot, 0, FONT_W_REGULAR);
    gfx_str_role(x + (w - fw) / 2, ry + 6 + 12, foot, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* A Flow card: a miniature of its windows (from their rectangles, not live
 * pixels) over a mini Shelf, then its dot, name and window count. */
static void draw_flow_card(rect_t r, u32 flow, const mouse_t *m) {
    bool on = flow == g_current_desktop, h = hov(m, r);
    if (h) { r.y -= 3; ui_shadow(r, TK_R_POP, false); }
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->surface);
    u32 edge = on ? theme_accent_color(wm_flow_accent(flow), g_theme->is_dark) : g_theme->line;
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_POP, edge);
    if (on) gfx_rect_rounded_outline(r.x + 1, r.y + 1, r.w - 2, r.h - 2, TK_R_POP - 1, edge);

    rect_t mini = rect_make(r.x + 12, r.y + 12, r.w - 24, 104);
    gfx_rect_rounded(mini.x, mini.y, mini.w, mini.h, TK_R_CONTROL, g_theme->ground);
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - TASKBAR_H;
    gfx_set_clip(mini.x, mini.y, mini.w, mini.h);
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->minimized || w->desktop != flow) continue;
        i32 ox, oy; canvas_corner(flow, &ox, &oy);
        i32 x = mini.x + (w->rect.x - ox) * mini.w / sw, y = mini.y + (w->rect.y - oy) * (mini.h - 7) / uh;
        i32 ww = w->rect.w * mini.w / sw, wh = w->rect.h * (mini.h - 7) / uh;
        if (ww < 6) ww = 6;
        if (wh < 5) wh = 5;
        gfx_rect_rounded(x, y, ww, wh, 3, g_theme->surface);
        gfx_rect_rounded_outline(x, y, ww, wh, 3, g_theme->line2);
    }
    gfx_rect(mini.x, mini.y + mini.h - 7, mini.w, 7, g_theme->shelf);
    gfx_hline(mini.x, mini.y + mini.h - 7, mini.w, g_theme->line);
    gfx_clear_clip();

    i32 ty = mini.y + mini.h + 10;
    ui_dot(r.x + 12 + 4, ty + 9, 4, theme_accent_color(wm_flow_accent(flow), g_theme->is_dark));
    char meta[24];
    u32 wc = wm_flow_window_count(flow);
    if (wc == 0) kstrcpy(meta, "Empty"); else ksprintf(meta, "%u %s", wc, wc == 1 ? "window" : "windows");
    i32 mw = tw(meta, 0, FONT_W_REGULAR);
    gfx_str_role_fit(r.x + 12 + 9 + 8, gfx_role_label_y(ty, 18, FONT_ROLE_UI, 2, FONT_W_REGULAR), r.w - 24 - 17 - mw - 8, wm_desktop_name(flow),
                     g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    gfx_str_role(r.x + r.w - 12 - mw, gfx_role_label_y(ty, 18, FONT_ROLE_UI, 0, FONT_W_REGULAR), meta, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* A Jump back in row's text: the name (13.5 px semibold) on the left; on the
 * right a 7 px Flow dot, then "Flow . when" in 12.5 px --tx3. The font has no
 * middle dot, so it is drawn. */
static void row_meta(rect_t row, const char *title, const char *flow, const char *when, i32 fi) {
    i32 fw = flow ? tw(flow, 0, FONT_W_REGULAR) : 0, ww = tw(when, 0, FONT_W_REGULAR), sep = flow ? 12 : 0;
    i32 mx = row.x + row.w - 10 - (fw + sep + ww);
    i32 ty = gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    u32 c = g_theme->tx3;
    if (fi >= 0) ui_dot(mx - 6 - 3, row.y + row.h / 2, 3, theme_accent_color(wm_flow_accent((u32)fi), g_theme->is_dark));
    if (flow) {
        gfx_str_role(mx, ty, flow, c, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_rect(mx + fw + 5, row.y + row.h / 2 - 1, 2, 2, c);
    }
    gfx_str_role(mx + fw + sep, ty, when, c, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    i32 tx = row.x + 10 + 26 + 12;
    gfx_str_role_fit(tx, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), mx - 6 - 7 - 12 - tx, title,
                     g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

static void draw_browse(i32 x, i32 y, i32 w, const mouse_t *m) {
    i32 bottom = (i32)SCREEN_H - home_foot() - 16;

    /* Greeting + Resume. */
    {
        rtc_time_t t;
        clock_read_local(&t);
        const char *part = (t.hour >= 5 && t.hour < 12) ? "morning" : (t.hour >= 12 && t.hour < 18) ? "afternoon" : "evening";
        const char *name = user_current_name();
        char hello[80], line[96], resume[DESK_NAME_MAX + 12];
        ksprintf(hello, "Good %s, %s", part, (name && name[0]) ? name : "friend");
        if (t.hour < 5) part = NULL;                     /* "Still up" */
        const char *flow = wm_desktop_name(g_current_desktop);
        /* "Development is how you left it: Editor and Terminal." -- the apps open in
         * this Flow, oldest first, joined as the canvas's listOf() does. */
        {
            window_t *ws[MAX_WINDOWS]; u32 n = 0;
            for (int i = 0; i < MAX_WINDOWS; i++) {
                window_t *wd = wm_get_window(i);
                if (!wd || !wd->active || wd->desktop != g_current_desktop) continue;
                bool dup = false;
                for (u32 k = 0; k < n; k++) if (ws[k]->app == wd->app) dup = true;
                if (!dup) ws[n++] = wd;
            }
            for (u32 a = 0; a < n; a++)
                for (u32 b = a + 1; b < n; b++)
                    if (ws[b]->instance_id < ws[a]->instance_id) { window_t *tt = ws[a]; ws[a] = ws[b]; ws[b] = tt; }
            if (!n) ksprintf(line, "%s has nothing open yet.", flow);
            else {
                ksprintf(line, "%s is how you left it: ", flow);
                for (u32 k = 0; k < n && k < 4; k++) {
                    const char *sep = k == 0 ? "" : (k == n - 1 || k == 3) ? " and " : ", ";
                    u32 l = (u32)kstrlen(line);
                    if (l + kstrlen(sep) + kstrlen(shell_win_name(ws[k])) + 2 >= sizeof line) break;
                    ksprintf(line + l, "%s%s", sep, shell_win_name(ws[k]));
                }
                u32 l = (u32)kstrlen(line);
                if (l + 1 < sizeof line) { line[l] = '.'; line[l + 1] = 0; }
            }
        }
        ksprintf(resume, "Back to %s", flow);
        if (part) ksprintf(hello, "Good %s, %s", part, (name && name[0]) ? name : "friend");
        else ksprintf(hello, "Still up, %s", (name && name[0]) ? name : "friend");
        /* Display 700, the canvas's 36 px greeting. */
        i32 h1 = gfx_head_line_h(36), h2 = lh(2);
        i32 bw = 20 + tw(resume, 2, FONT_W_BOLD) + 8 + 16 + 20;   /* .btn.lg: 0 20 padding, 8 gap */
        rect_t b = rect_make(x + w - bw, y + h1 + 4 + h2 - TK_BTN_LG_H, bw, TK_BTN_LG_H);
        gfx_str_head(x, y, hello, g_theme->ink, 36);
        gfx_str_role_fit(x, y + h1 + 4, w - bw - 20, line, g_theme->dim, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        bool bh = hov(m, b);
        gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R_WINDOW, g_theme->ac);
        if (bh) gfx_rect_rounded_blend(b.x, b.y, b.w, b.h, TK_R_WINDOW, CD_WHITE, 20);
        gfx_str_role(b.x + 20, gfx_role_label_y(b.y, b.h, FONT_ROLE_UI, 2, FONT_W_REGULAR), resume, g_theme->ac_ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        ui_glyph(UI_GLYPH_ARROW_R, b.x + b.w - 20 - 16, b.y + (b.h - 16) / 2, 16, g_theme->ac_ink);
        hit(b, H_RESUME, 0);
        y += h1 + 4 + h2 + 22;
    }

    /* Flows. */
    {
        ui_label(x, y, "Flows");
        y += lh(0) + 9;
        u32 n = wm_desktop_count();
        bool add = wm_flow_can_add();
        i32 cw = (w - (add ? HOME_ADD_W + 12 : 0) - (i32)(n - 1) * 12) / (i32)n;
        for (u32 i = 0; i < n; i++) {
            rect_t r = rect_make(x + (i32)i * (cw + 12), y, cw, HOME_CARD_H);
            draw_flow_card(r, i, m);
            hit(r, H_FLOW, i);
        }
        if (add) {
            rect_t r = rect_make(x + w - HOME_ADD_W, y, HOME_ADD_W, HOME_CARD_H);
            bool h = hov(m, r);
            if (h) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_POP, g_theme->is_dark ? CD_WHITE : g_theme->ink, 14);
            /* dashed outline */
            u32 lc = tk_hair2(g_theme->ground);
            for (i32 k = TK_R_POP; k < r.w - TK_R_POP; k += 8) { gfx_hline(r.x + k, r.y, 4, lc); gfx_hline(r.x + k, r.y + r.h - 1, 4, lc); }
            for (i32 k = TK_R_POP; k < r.h - TK_R_POP; k += 8) { gfx_vline(r.x, r.y + k, 4, lc); gfx_vline(r.x + r.w - 1, r.y + k, 4, lc); }
            ui_glyph(UI_GLYPH_PLUS, r.x + (r.w - 20) / 2, r.y + r.h / 2 - 20, 20, g_theme->ink);
            i32 lw = tw("New Flow", 1, FONT_W_BOLD);
            gfx_str_role(r.x + (r.w - lw) / 2, r.y + r.h / 2 + 8, "New Flow", g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            hit(r, H_ADD_FLOW, 0);
        }
        y += HOME_CARD_H + 22;
    }

    i32 colw = (w - 20) / 2;

    /* Jump back in: what is open, in every Flow, most recently used first. */
    {
        ui_label(x, y, "Jump back in");
        i32 ly = y + lh(0) + 9;
        window_t *list[MAX_WINDOWS]; u32 n = 0;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            window_t *wd = wm_get_window(i);
            if (wd && wd->active && wd->desktop != 0xFF) list[n++] = wd;
        }
        for (u32 a = 0; a < n; a++)
            for (u32 b = a + 1; b < n; b++)
                if (list[b]->z_order > list[a]->z_order) { window_t *t = list[a]; list[a] = list[b]; list[b] = t; }
        u32 max = (u32)((bottom - ly - 12) / HOME_ROW_H);
        if (max > 7) max = 7;
        /* Recent files first (up to three), then the open windows. */
        recents_load();
        u32 nr = s_nrecent < 3 ? s_nrecent : 3;
        if (nr > max) nr = max;
        if (n > max - nr) n = max - nr;
        rect_t box = rect_make(x, ly, colw, 12 + (i32)(n + nr ? n + nr : 1) * HOME_ROW_H);
        list_frame(box);
        for (u32 i = 0; i < nr; i++) {
            const recent_t *rc = &s_recent[i];
            rect_t row = rect_make(x + 6, ly + 6 + (i32)i * HOME_ROW_H, colw - 12, HOME_ROW_H);
            if (hov(m, row)) gfx_rect_rounded(row.x, row.y, row.w, row.h, TK_R_BUTTON, g_theme->hover);
            const char *nm = kstrrchr(rc->path, '/');
            nm = nm ? nm + 1 : rc->path;
            /* The tile of the app that opens it (the canvas's NxIcon), else a doc plate. */
            app_id_t opener = fassoc_default_app(nm);
            if (opener == APP_BROWSER) wl_prog_icon(webopen_firefox(), row.x + 10, row.y + (row.h - 26) / 2, 26);
            else if (opener != APP_NONE) ui_app_icon(ui_icon_for_app(opener), row.x + 10, row.y + (row.h - 26) / 2, 26);
            else {
                gfx_rect_rounded(row.x + 10, row.y + (row.h - 26) / 2, 26, 26, TK_R_CONTROL, g_theme->card);
                ui_glyph(UI_GLYPH_DOC, row.x + 15, row.y + (row.h - 16) / 2, 16, g_theme->dim);
            }
            char when[24];
            when_label(rc->at, when);
            bool fl = rc->flow < wm_desktop_count();
            row_meta(row, nm, fl ? wm_desktop_name(rc->flow) : NULL, when, fl ? (i32)rc->flow : -1);
            hit(row, H_RECENT, i);
        }
        ly += (i32)nr * HOME_ROW_H;
        if (n + nr == 0)
            gfx_str_role(x + 16, ly + gfx_role_label_y(6, HOME_ROW_H, FONT_ROLE_UI, 1, FONT_W_REGULAR), "Nothing is open yet.", g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        for (u32 i = 0; i < n; i++) {
            window_t *wd = list[i];
            rect_t row = rect_make(x + 6, ly + 6 + (i32)i * HOME_ROW_H, colw - 12, HOME_ROW_H);
            if (hov(m, row)) gfx_rect_rounded(row.x, row.y, row.w, row.h, TK_R_BUTTON, g_theme->hover);
            shell_win_icon(wd, row.x + 10, row.y + (row.h - 26) / 2, 26);
            row_meta(row, wd->title, wm_desktop_name(wd->desktop), wd->minimized ? "Tucked away" : "Open now", (i32)wd->desktop);
            hit(row, H_WINDOW, wd->instance_id);
        }
    }

    /* Apps. */
    {
        i32 ax = x + colw + 20;
        ui_label(ax, y, "Apps");
        /* .happ tiles (86 wide, 8 px padding, 42 px icon, 8 gap, 12.5 px 600
         * label) in a wrap with 2 px gaps, pulled 8 px left and 4 px up. */
        i32 ay = y + lh(0) + 9 - 4;
        i32 cols = (colw + 8 + HOME_APP_GAP) / (HOME_APP_W + HOME_APP_GAP);
        if (cols < 1) cols = 1;
        i32 rows_fit = (bottom - ay) / (HOME_APP_H + HOME_APP_GAP);
        if (rows_fit < 1) rows_fit = 1;
        s_apps_area = rect_make(ax - 8, ay, colw + 8, rows_fit * (HOME_APP_H + HOME_APP_GAP));
        i32 n_tile = 0;
        for (u32 i = 0; i < HOME_NAPPS + wl_home_count(); i++) {       /* CareOS's own, then the Linux programs */
            u32 prog = i < HOME_NAPPS ? 0 : wl_home_prog(i - HOME_NAPPS), ff = webopen_is_firefox() ? webopen_firefox() : 0;
            if (prog && prog == ff) continue;                          /* it has the browser's tile */
            if (!prog && HOME_APPS[i].app == APP_BROWSER) prog = ff;
            i32 slot = n_tile++;
            if (slot / cols >= rows_fit) break;
            rect_t t = rect_make(ax - 8 + (slot % cols) * (HOME_APP_W + HOME_APP_GAP),
                                 ay + (slot / cols) * (HOME_APP_H + HOME_APP_GAP), HOME_APP_W, HOME_APP_H);
            bool h = hov(m, t);
            i32 lift = h ? 2 : 0;
            if (h) gfx_rect_rounded_blend(t.x, t.y - lift, t.w, t.h, TK_R_WINDOW, g_theme->is_dark ? CD_WHITE : g_theme->ink, 15);
            if (prog) wl_prog_icon(prog, t.x + (t.w - HOME_APP_ICON) / 2, t.y + 8 - lift, HOME_APP_ICON);
            else ui_app_icon(ui_icon_for_app(HOME_APPS[i].app), t.x + (t.w - HOME_APP_ICON) / 2, t.y + 8 - lift, HOME_APP_ICON);
            const char *nm = prog ? wl_prog_name(prog) : HOME_APPS[i].label;
            i32 lw = tw(nm, 1, FONT_W_BOLD);
            if (lw > t.w - 4) lw = t.w - 4;
            gfx_str_role_fit(t.x + (t.w - lw) / 2, t.y + 8 + HOME_APP_ICON + 8 - lift, t.w - 4, nm, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            hit(t, H_APP, i);
        }
    }
}

static i32 home_top(void) { return ((i32)SCREEN_H < 800 ? 24 : 44) + (canvas_on() ? shell_free().y : 0); }
static void draw_content(const mouse_t *m, i32 rise) {
    s_nhits = 0;
    i32 sw = (i32)SCREEN_W;
    i32 w = sw - 48 < TK_HOME_W ? sw - 48 : TK_HOME_W;
    i32 x = (sw - w) / 2, y = home_top() + rise;
    rect_t find = rect_make(x, y, w, TK_FIND_H);
    draw_find(find);
    y += TK_FIND_H + 22;
    if (s_qlen) draw_results(x, y, w, m);
    else draw_browse(x, y, w, m);
}

bool launcher_visible(void) {
    return launcher_open || (s_anim_ready && (s_anim.pos > 0 || !spring_settled(&s_anim)));
}

bool launcher_animating(void) {
    return s_anim_ready && !spring_settled(&s_anim);
}

/* Open and settled, only the caret changes, on 500 ms phase flips: damage the
 * search field and ask for a partial frame. (Asking for every frame here kept
 * an idle Home at 60 fps, full screen; v0.10 Phase 0.) */
bool launcher_caret_tick(void) {
    static u32 s_caret_phase = 0xFFFFFFFFu;
    if (!launcher_open || launcher_animating()) return false;
    u32 ph = timer_ms() / 500u;
    if (ph == s_caret_phase) return false;
    s_caret_phase = ph;
    if (s_field_dmg.w) gui_damage(s_field_dmg.x, s_field_dmg.y, s_field_dmg.w, s_field_dmg.h);
    else gui_damage_full();
    return true;
}

void launcher_crashed(void) { launcher_open = false; s_anim_ready = false; s_backdrop_ok = false; }

void launcher_draw(mouse_t *m) {
    u32 now = timer_ms();
    if (!s_anim_ready) { motion_init(&s_anim, 0, MOTION_SPATIAL); s_anim_ready = true; }

    if (launcher_open && !prev_open) {                     /* opening */
        home_register();
        shell_sound(0 /* UI_SND_HOME */);
        s_q[0] = '\0'; s_qlen = 0; s_nres = 0; s_sel = 0; s_app_scroll = 0;
        s_qcaret = s_qanchor = 0;
        if (s_qundo) tedit_undo_clear(s_qundo);
        if (!s_backdrop_ok) build_backdrop();              /* reopening mid-close keeps it */
        motion_go(&s_anim, SPRING_ONE, MOTION_SPATIAL);    /* 320 ms, Arrive */
        s_anim_ms = now;
    } else if (!launcher_open && prev_open) {              /* closing: quicker than arriving */
        motion_go(&s_anim, 0, MOTION_STANDARD);
        s_anim_ms = now;
    }
    prev_open = launcher_open;

    if (!s_backdrop_ok) return;
    spring_step(&s_anim, motion_scale(now - s_anim_ms));
    s_anim_ms = now;

    if (!launcher_open && spring_settled(&s_anim)) {       /* fully closed: release the backdrop */
        if (s_backdrop) { kfree(s_backdrop); s_backdrop = NULL; }
        s_backdrop_ok = false;
        return;
    }
    i32 p = s_anim.pos < 0 ? 0 : (s_anim.pos > SPRING_ONE ? SPRING_ONE : s_anim.pos);
    if (p >= SPRING_ONE - 256)
        gfx_blit_argb(0, 0, s_backdrop, s_backdrop_w, s_backdrop_h, 0, 0, s_backdrop_w, s_backdrop_h);
    else
        gfx_blend_image(0, 0, s_backdrop, s_backdrop_w, s_backdrop_h, (u8)((u32)p * 255u / SPRING_ONE));
    /* The sheet rises 14 px as it arrives; on the way out only the dimming fades. */
    if (launcher_open) {
        gfx_set_clip(0, 0, (i32)SCREEN_W, (i32)SCREEN_H - home_foot());
        draw_content(m, (i32)(((i64)(SPRING_ONE - p) * 14) / SPRING_ONE));
        gfx_clear_clip();
    }
}

/* What a click in Home does: the desktop's work (careshell_post). */
static void home_act(u32 kind, u32 arg) {
    switch (kind) {
    case H_RESULT: activate_result(arg); return;
    case H_RESUME: home_close(); return;
    case H_FLOW:   home_close(); wm_switch_desktop(arg); return;
    case H_ADD_FLOW: home_close(); shell_flow_new(true); return;
    case H_WINDOW: {
        window_t *w = wm_find_instance(arg);
        home_close();
        if (w) shell_show(w);
        return;
    }
    case H_APP:    home_open_app(arg); return;
    case H_RECENT:
        home_close();
        if (arg < s_nrecent) {
            char path[112];
            kstrcpy(path, s_recent[arg].path);
            if (!fassoc_open(path)) notify_push("Jump back in", "That file is not there any more.", COL_RED);
        }
        return;
    default: return;
    }
}

void launcher_handle_mouse(mouse_t *m) {
    if (!launcher_open) return;
    if (!m->left_clicked) return;
    for (u32 i = 0; i < s_nhits; i++) {
        if (!rect_contains(s_hits[i].r, m->x, m->y)) continue;
        if (s_hits[i].kind == H_NONE) continue;
        careshell_post(home_act, s_hits[i].kind, s_hits[i].arg);
        return;
    }
    /* The find field keeps Home open; a click on the dimmed desktop closes it. */
    i32 sw = (i32)SCREEN_W, w = sw - 48 < TK_HOME_W ? sw - 48 : TK_HOME_W;
    if (rect_contains(rect_make((sw - w) / 2, 0, w, home_top() + TK_FIND_H + 8), m->x, m->y)) return;
    if (m->y < (i32)SCREEN_H - home_foot()) home_close();
}

void launcher_handle_key(char c) {
    if (!launcher_open) return;
    u8 k = (u8)c;
    if (c == 27) { home_close(); return; }
    if (c == '\n' || c == 13) { if (s_qlen && s_nres) careshell_post(home_act, H_RESULT, (u32)s_sel); return; }
    if (s_nres) {
        u32 lim = s_shown ? s_shown : HOME_ROWS;
        int n = (int)(s_nres > lim ? lim : s_nres);
        if (c == '\t' || k == KEY_NAV_DOWN) { s_sel = (s_sel + 1) % n; return; }
        if (k == KEY_NAV_UP) { s_sel = (s_sel - 1 + n) % n; return; }
    }
    /* The find field: caret, selection, Ctrl+A/C/X/V/Z/Y. */
    tedit_t t = field_tedit(s_q, US_QUERY_MAX, s_qcaret, s_qanchor, &s_qundo);
    int res = tedit_key(&t, c, te_mods());
    field_tedit_store(&t, &s_qcaret, &s_qanchor);
    s_qlen = t.len;
    if (res == TE_EDITED) { s_sel = 0; run_search(); }
}
