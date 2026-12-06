/* CareOS -- gui/search_glue.c
 *
 * Care Search, platform side of apps/search_core.c:
 *   - the system commands (Lock, Sign out, Restart, Shut down, Screenshot,
 *     Dark / Light mode, Night light, Do Not Disturb, New note, Notifications)
 *     registered with search_register_command(); Restart, Shut down and Sign
 *     out ask first, with the same dialog Pip uses
 *   - the providers that need kernel state: commands, Settings pages,
 *     the calculator (Enter copies the answer, with a toast), Calendar events
 *     (g_cal) and recently opened files (~/.recents, gui/launcher.c)
 *
 * gui/usearch_ui.c registers these from usearch_register() and calls
 * search_glue_tick() every frame (the delayed screenshot). */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "shellext.h"
#include "fassoc.h"
#include "nightlight.h"
#include "../apps/search_core.h"
#include "../apps/settings_index.h"
#include "../apps/clock_tools.h"
#include "../apps/apps_common.h"

void shell_launch(app_id_t app, const char *name);       /* gui/taskbar.c */
const char *shell_app_name(app_id_t app);                /* gui/taskbar.c */
void shelf_open_notifications(void);                     /* gui/taskbar.c */
u32  shell_recent_paths(const char **out, u32 max);      /* gui/launcher.c */
void app_calendar_show_event(window_t *w, u32 idx);      /* apps/app_calendar.c */

/* ---- helpers -------------------------------------------------------------------- */
static void copy_to_clipboard(const char *s) {
    u32 n = (u32)kstrlen(s);
    if (n >= CLIPBOARD_SIZE) n = CLIPBOARD_SIZE - 1;
    kmemcpy(g_clipboard, s, n);
    g_clipboard[n] = '\0';
    g_clipboard_len = n;
    g_clipboard_is_cut = false;
}

static window_t *bring_up(app_id_t app) {
    shell_launch(app, shell_app_name(app));               /* opens, focuses, or switches Flow */
    return wm_find_app(app);
}

/* ---- commands ------------------------------------------------------------------- */
enum {
    C_LOCK = 0, C_SIGNOUT, C_RESTART, C_SHUTDOWN, C_SHOT, C_DARK, C_LIGHT, C_NIGHT_ON, C_NIGHT_OFF,
    C_DND_ON, C_DND_OFF, C_NOTE, C_NOTIFS, C_NOTIF_SETTINGS, C_QA_NOTES
};

static u32 s_shot_due;                 /* timer_ms() of a pending screenshot, 0 = none */

#ifdef CAREOS_QA_AUTOLOGIN
/* QA only: a few notifications from different apps, to look at the Center. */
static void qa_sample_notifications(void) {
    notify_post(&(notify_spec_t){ APP_CALENDAR, NULL, "Dentist in 15 minutes", "Today, 14:00 - Calendar", NULL, NULL, NULL, 0, 0 });
    notify_post(&(notify_spec_t){ APP_CLOCK, NULL, "Timer done", "Your 25 minute focus timer finished.", NULL, NULL, NULL, 0, 0 });
    notify_post(&(notify_spec_t){ APP_PKGMGR, NULL, "Update available", "careos-system 0.10.3 is ready in CareHub.", NULL, NULL, NULL, 0, 0 });
    notify_post(&(notify_spec_t){ APP_CALENDAR, NULL, "Standup tomorrow", "Tomorrow, 09:30", NULL, NULL, NULL, 0, 0 });
    notify_post(&(notify_spec_t){ APP_FILES, NULL, "Moved to Trash", "notes-draft.txt", NULL, NULL, NULL, 0, 0 });
}
#endif

static void run_cmd(u32 id, void *ctx) {
    (void)ctx;
    switch (id) {
    case C_LOCK:     g_lock_request = true; break;
    case C_SIGNOUT:  g_session_action = SESSION_ACT_LOGOUT; break;
    case C_RESTART:  wm_session_save(); serial_write("[search] restart\n"); power_reboot(); break;
    case C_SHUTDOWN: wm_session_save(); serial_write("[search] shut down\n"); power_shutdown(); break;
    case C_SHOT:     s_shot_due = timer_ms() + 450u; if (!s_shot_due) s_shot_due = 1; break;   /* after Home has faded */
    case C_DARK:     app_settings_apply_theme(0); break;
    case C_LIGHT:    app_settings_apply_theme(1); break;
    case C_NIGHT_ON:  nightlight_set(true, nightlight_strength(), nightlight_scheduled()); break;
    case C_NIGHT_OFF: nightlight_set(false, nightlight_strength(), nightlight_scheduled()); break;
    case C_DND_ON:   notify_set_dnd(true); settings_set_dnd(true); break;
    case C_DND_OFF:  notify_set_dnd(false); settings_set_dnd(false); break;
    case C_NOTE: {
        window_t *w = bring_up(APP_NOTES);
        if (w) app_notes_key(w, 0x0E);                     /* Ctrl+N: a new note */
        break;
    }
    case C_NOTIFS:   shelf_open_notifications(); break;
    case C_NOTIF_SETTINGS: {
        window_t *w = bring_up(APP_SETTINGS);
        if (w) { w->settings_tab = SET_NOTIFY; w->scroll = 0; w->input_buf[0] = '\0'; w->input_len = 0; }
        break;
    }
#ifdef CAREOS_QA_AUTOLOGIN
    case C_QA_NOTES: qa_sample_notifications(); break;
#endif
    default: break;
    }
}

static bool avail(u32 id, void *ctx) {
    (void)ctx;
    switch (id) {
    case C_DARK:      return !g_theme->is_dark;
    case C_LIGHT:     return g_theme->is_dark;
    case C_NIGHT_ON:  return !nightlight_enabled();
    case C_NIGHT_OFF: return nightlight_enabled();
    case C_DND_ON:    return !notify_dnd();
    case C_DND_OFF:   return notify_dnd();
    default:          return true;
    }
}

static void register_commands(void) {
    static const struct { u32 id; const char *title, *sub, *kw; u32 flags; u8 glyph; } C[] = {
        { C_LOCK,     "Lock",               "Lock the screen",                     "lock screen away", 0, UI_GLYPH_LOCK },
        { C_SIGNOUT,  "Sign out",           "End this session",                    "sign out log out logout signout log off", SC_F_CONFIRM, UI_GLYPH_LOGOUT },
        { C_RESTART,  "Restart",            "Close everything and start again",    "restart reboot", SC_F_CONFIRM, UI_GLYPH_RESTART },
        { C_SHUTDOWN, "Shut down",          "Turn the computer off",               "shut down shutdown power off poweroff halt turn off", SC_F_CONFIRM, UI_GLYPH_POWER },
        { C_SHOT,     "Take a screenshot",  "The whole screen, saved to Pictures", "screenshot screen shot capture print snap", 0, UI_GLYPH_SHOT },
        { C_DARK,     "Dark mode",          "Switch to Dusk",                      "dark mode dusk theme night appearance", 0, UI_GLYPH_MOON },
        { C_LIGHT,    "Light mode",         "Switch to Daylight",                  "light mode daylight theme day appearance", 0, UI_GLYPH_SUN },
        { C_NIGHT_ON, "Turn Night light on",  "Warmer colours on the screen",      "night light on warm blue", 0, UI_GLYPH_NIGHT },
        { C_NIGHT_OFF,"Turn Night light off", "Back to normal colours",            "night light off", 0, UI_GLYPH_NIGHT },
        { C_DND_ON,   "Turn on Do Not Disturb",  "Keep notifications quiet",       "do not disturb dnd quiet silence notifications mute", 0, UI_GLYPH_BELL },
        { C_DND_OFF,  "Turn off Do Not Disturb", "Show notifications again",       "do not disturb dnd notifications unmute", 0, UI_GLYPH_BELL },
        { C_NOTE,     "New note",           "Start a note in Notes",               "new note write jot", 0, UI_GLYPH_EDIT },
        { C_NOTIFS,   "Notifications",      "Open the Notification Center",        "notifications notification center alerts bell messages", 0, UI_GLYPH_BELL },
        { C_NOTIF_SETTINGS, "Notification settings", "Do Not Disturb and muted apps", "notification settings mute apps", 0, UI_GLYPH_SLIDERS },
#ifdef CAREOS_QA_AUTOLOGIN
        { C_QA_NOTES, "QA sample notifications", "QA build only",                "qa sample notifications test", 0, UI_GLYPH_BELL },
#endif
    };
    for (u32 i = 0; i < sizeof C / sizeof C[0]; i++) {
        sc_command_t c = { C[i].title, C[i].sub, C[i].kw, C[i].flags, C[i].glyph, run_cmd, avail, NULL, C[i].id };
        search_register_command(&c);
    }
}

/* ---- providers ---------------------------------------------------------------------- */
static void cmds_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_commands_search(q, out); }
static bool cmds_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    if (sc_command_needs_confirm(r)) {
        char ask[96];
        ksprintf(ask, "%s now? Open windows close; your session is saved first.", r->title);
        if (r->title[0] == 'S' && r->title[1] == 'i') kstrcpy(ask, "Sign out now? Your windows come back when you sign in.");
        if (dialog_confirm("Care Search", ask, r->title, "Cancel") != DLG_YES) return true;
    }
    if (!sc_command_run(r)) notify_push("Search", "That command is no longer available.", g_theme->error);
    return true;
}

static void settings_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_settings_search(q, out); }
static bool settings_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    window_t *w = bring_up(APP_SETTINGS);
    if (!w) return false;
    w->settings_tab = r->id;
    w->scroll = 0;
    w->input_buf[0] = '\0'; w->input_len = 0;               /* clear the sidebar filter */
    return true;
}

static void calc_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_calc_search(q, out); }
static bool calc_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    copy_to_clipboard(r->payload);
    char msg[64];
    ksprintf(msg, "%s is on the clipboard.", r->title);
    notify_push("Copied", msg, g_theme->ac);
    return true;
}

static void cal_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    rtc_time_t t; clock_read_local(&t);
    cal_when_t now = { (i32)t.year, (i32)t.month, (i32)t.day, (i32)t.hour, (i32)t.minute };
    sc_calendar_search(q, out, &g_cal, &now);
}
static bool cal_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    window_t *w = bring_up(APP_CALENDAR);
    if (w && r->id < g_cal.nev) app_calendar_show_event(w, r->id);
    return true;
}

static void recent_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    const char *paths[12];
    u32 n = shell_recent_paths(paths, 12);
    sc_recent_search(q, out, paths, n);
}
static bool recent_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)ctx;
    if (act == 2) { copy_to_clipboard(r->payload); notify_push("Copied", r->payload, g_theme->ac); return true; }
    fs_node_t *n = vfs_resolve_path(r->payload);
    if (!n) { notify_push("Search", "That file is not there any more.", g_theme->error); return true; }
    if (act == 1) {                                          /* Reveal in Files */
        window_t *w = bring_up(APP_FILES);
        fs_node_t *dir = n->type == FS_DIR ? n : n->parent;
        if (w && dir) {
            w->fm_dir = dir; w->fm_sel = 0;
            for (u32 i = 0; i < dir->child_count; i++) if (dir->children[i] == n) { w->fm_sel = i; break; }
        }
        return true;
    }
    if (!fassoc_open(r->payload)) notify_push("Search", "No app opens that kind of file yet.", g_theme->error);
    return true;
}

/* Called once from usearch_register(). Providers run in registration order;
 * the ranking does not depend on it. */
void search_glue_register(void) {
    static bool done = false;
    if (done) return;
    done = true;
    register_commands();
    us_register_provider(&(us_provider_t){ "calc",     US_K_CALC,    0,   calc_search,     calc_activate,     NULL });
    us_register_provider(&(us_provider_t){ "commands", US_K_ACTION,  100, cmds_search,     cmds_activate,     NULL });
    us_register_provider(&(us_provider_t){ "settings", US_K_SETTING, 40,  settings_search, settings_activate, NULL });
    us_register_provider(&(us_provider_t){ "calendar", US_K_EVENT,   30,  cal_search,      cal_activate,      NULL });
    us_register_provider(&(us_provider_t){ "recent",   US_K_FILE,    0,   recent_search,   recent_activate,   NULL });
}

void search_glue_tick(void) {
    if (s_shot_due && (i32)(timer_ms() - s_shot_due) >= 0 && !launcher_visible()) {
        s_shot_due = 0;
        screenshot_request(SHOT_FULL);
    }
}
