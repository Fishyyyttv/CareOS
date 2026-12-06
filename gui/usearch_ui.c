/* CareOS -- gui/usearch_ui.c
 *
 * Universal Search overlay (Ctrl+Space or Super+Space) and its built-in
 * providers. The ranking, grammar, file index and rings live in the pure core
 * (apps/usearch.c); this file is the platform glue:
 *
 *   providers  apps (appdb), settings (settings_index), actions (power/theme/
 *              lock), terminal commands (TERM_CMDS + history), files (VFS
 *              index), browser history, calculator, web fallback
 *   crawler    usearch_tick() walks the VFS a few nodes per frame
 *   overlay    one text field, ranked rows, per-row actions, keyboard + mouse
 *
 * Third parties (Pip, packages) register more providers with
 * us_register_provider() from apps/usearch.h.
 */
#include "kernel.h"
#include "appdb.h"
#include "gui.h"
#include "ui.h"
#include "../apps/usearch.h"
#include "../apps/settings_index.h"
#include "../apps/term_cmds.h"
#include "../apps/apps_common.h"

bool usearch_open = false;

extern app_id_t launcher_entry_app(const app_entry_t *e);       /* gui/launcher.c   */
extern void     app_browser_open_url(window_t *w, const char *url);   /* apps/app_browser.c */

/* ---- helpers ---------------------------------------------------------------- */
static void to_clipboard(const char *s) {
    u32 n = (u32)kstrlen(s);
    if (n >= CLIPBOARD_SIZE) n = CLIPBOARD_SIZE - 1;
    kmemcpy(g_clipboard, s, n);
    g_clipboard[n] = '\0';
    g_clipboard_len = n;
    g_clipboard_is_cut = false;
    notify_push("Copied", s, COL_ACCENT);
}

static window_t *open_or_focus(app_id_t app, const char *title) {
    window_t *w = wm_find_app(app);
    if (w) { wm_focus(w); return w; }
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
    app_default_size(app, sw, sh, &ww, &wh);
    return wm_open(app, title, (sw - ww) / 2, (sh - wh) / 2, ww, wh);
}

static void i64_str(i64 v, char *out, u32 cap) {
    char tmp[24]; u32 n = 0; bool neg = v < 0; u64 u = neg ? (u64)(-v) : (u64)v;
    do { tmp[n++] = (char)('0' + (u % 10)); u /= 10; } while (u && n < 22);
    u32 o = 0;
    if (neg && o + 1 < cap) out[o++] = '-';
    while (n && o + 1 < cap) out[o++] = tmp[--n];
    out[o] = '\0';
}

/* ---- provider: applications ---------------------------------------------------- */
static void apps_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0]) {
        if (!q->restricted) return;
    }
    for (u32 i = 0, n = appdb_count(); i < n; i++) {
        const app_entry_t *e = appdb_get(i);
        if (!e) continue;
        const char *t[] = { e->name, e->id, e->category, NULL };
        i32 s = q->text[0] ? us_match_any(q->text, t) : 50;
        if (s <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_APP);
        us_set(r.title, sizeof r.title, e->name);
        us_set(r.subtitle, sizeof r.subtitle, e->category[0] ? e->category : "Application");
        us_set(r.payload, sizeof r.payload, e->id);
        app_id_t a = launcher_entry_app(e);
        r.id = (u32)(a == APP_NONE ? 0 : (u32)a + 1u);
        r.score = s;
        us_emit(out, &r);
    }
}

static bool apps_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    const app_entry_t *e = appdb_find(r->payload);
    if (!e) return false;
    app_id_t a = launcher_entry_app(e);
    if (a != APP_NONE) {
        i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
        app_default_size(a, sw, sh, &ww, &wh);
        wm_open(a, e->name, (sw - ww) / 2, (sh - wh) / 2, ww, wh);
        return true;
    }
    char out[256];
    if (appdb_launch(e, out, sizeof out) != 0) { notify_push(e->name, "Failed to launch", COL_RED); return true; }
    notify_push(e->name, out[0] ? out : "Finished", COL_ACCENT);
    return true;
}

/* ---- provider: settings ---------------------------------------------------------- */
static void settings_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0] && !q->restricted) return;
    for (u32 i = 0; i < SET_COUNT; i++) {
        const settings_section_t *s = &SETTINGS_SECTIONS[i];
        const char *t[] = { s->title, s->keywords, NULL };
        i32 sc = q->text[0] ? us_match_any(q->text, t) : 50;
        if (sc <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_SETTING);
        us_set(r.title, sizeof r.title, s->title);
        us_set(r.subtitle, sizeof r.subtitle, "Settings");
        us_set(r.payload, sizeof r.payload, s->title);
        r.id = i; r.score = sc;
        us_emit(out, &r);
    }
}

static bool settings_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    window_t *w = open_or_focus(APP_SETTINGS, "Settings");
    if (!w) return false;
    w->settings_tab = r->id;
    w->scroll = 0;
    w->input_buf[0] = '\0'; w->input_len = 0;     /* clear the sidebar filter */
    return true;
}

/* ---- provider: system actions --------------------------------------------------- */
typedef struct { const char *title, *keywords; u8 kind; } uaction_t;
enum { UA_SHUTDOWN, UA_RESTART, UA_LOCK, UA_THEME };
static const uaction_t UACTIONS[] = {
    { "Shut Down",    "shutdown power off poweroff halt",   UA_SHUTDOWN },
    { "Restart",      "restart reboot",                     UA_RESTART  },
    { "Lock Screen",  "lock screen signout logout",         UA_LOCK     },
    { "Toggle Theme", "theme dark light appearance mode",   UA_THEME    },
};

static void actions_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0]) return;
    for (u32 i = 0; i < sizeof UACTIONS / sizeof UACTIONS[0]; i++) {
        const char *t[] = { UACTIONS[i].title, UACTIONS[i].keywords, NULL };
        i32 sc = us_match_any(q->text, t);
        if (sc <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_ACTION);
        us_set(r.title, sizeof r.title, UACTIONS[i].title);
        us_set(r.subtitle, sizeof r.subtitle, "System action");
        r.act[0] = "Run";
        r.id = i; r.score = sc;
        us_emit(out, &r);
    }
}

static bool actions_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    switch (UACTIONS[r->id % (sizeof UACTIONS / sizeof UACTIONS[0])].kind) {
    case UA_SHUTDOWN: usearch_open = false; power_shutdown(); break;
    case UA_RESTART:  usearch_open = false; power_reboot(); break;
    case UA_LOCK:     g_session_action = SESSION_ACT_LOCK; break;
    case UA_THEME:
        theme_switch(!g_theme->is_dark);
        settings_set_theme(g_theme->is_dark ? 0u : 1u);
        break;
    }
    return true;
}

/* ---- providers: terminal commands + history, browser history ----------------------- */
static void cmd_table_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0]) return;
    for (u32 i = 0; i < TERM_CMD_COUNT; i++) {
        const char *t[] = { TERM_CMDS[i].name, TERM_CMDS[i].hint, NULL };
        i32 sc = us_match_any(q->text, t);
        if (sc <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_COMMAND);
        us_set(r.title, sizeof r.title, TERM_CMDS[i].name);
        us_set(r.subtitle, sizeof r.subtitle, TERM_CMDS[i].hint);
        us_set(r.payload, sizeof r.payload, TERM_CMDS[i].name);
        r.nact = 2; r.act[0] = "Open in Terminal"; r.act[1] = "Copy";
        r.id = i; r.score = sc - 20;
        us_emit(out, &r);
    }
}
static void cmd_ring_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_command_search(q, out); }
static void hist_ring_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_history_search(q, out); }

static bool cmd_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)ctx;
    if (act == 1) { to_clipboard(r->payload); return true; }
    window_t *w = open_or_focus(APP_TERMINAL, "Terminal");
    if (!w) return false;
    kstrncpy(w->input_buf, r->payload, 255); w->input_buf[255] = '\0';   /* typed, not run */
    w->input_len = (u32)kstrlen(w->input_buf);
    w->cursor_pos = w->input_len;
    return true;
}

static bool hist_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)ctx;
    if (act == 1) { to_clipboard(r->payload); return true; }
    window_t *w = open_or_focus(APP_BROWSER, "Browser");
    if (!w) return false;
    app_browser_open_url(w, r->payload);
    return true;
}

/* ---- provider: files ---------------------------------------------------------------- */
static void files_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_index_search(q, out); }

static void reveal_in_files(fs_node_t *n) {
    window_t *w = open_or_focus(APP_FILES, "Files");
    if (!w || !n) return;
    fs_node_t *dir = n->type == FS_DIR ? n : n->parent;
    if (!dir) return;
    w->fm_dir = dir;
    w->fm_sel = 0;
    if (n->type != FS_DIR)
        for (u32 i = 0; i < dir->child_count; i++) if (dir->children[i] == n) { w->fm_sel = i; break; }
}

static bool files_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)ctx;
    fs_node_t *n = vfs_resolve_path(r->payload);
    if (!n) { notify_push("Search", "That file is gone", COL_RED); return true; }
    if (!user_can_read(n)) { notify_push("Search", "Permission denied", COL_RED); return true; }
    bool is_dir = n->type == FS_DIR;
    u32 copy_act = is_dir ? 1u : 2u;
    if (act == copy_act) { to_clipboard(r->payload); return true; }
    if (is_dir || act == 1 || us_ext_class(n->name) == US_X_IMAGE) { reveal_in_files(n); return true; }
    window_t *ew = open_or_focus(APP_EDITOR, "Editor");
    if (!ew) return false;
    kstrncpy(ew->editor_path, r->payload, FS_PATH_MAX - 1);
    win_clear(ew);
    if (n->size > 0) win_append(ew, vfs_file_str(n));
    ew->editor_modified = false;
    return true;
}

/* ---- provider: calculator and web fallback ----------------------------------------- */
static void calc_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    i64 v;
    if (!us_calc(q->raw, &v)) return;
    us_result_t r; us_result_init(&r, US_K_CALC);
    char num[24]; i64_str(v, num, sizeof num);
    char t[40]; t[0] = '='; t[1] = ' '; kstrncpy(t + 2, num, 30); t[39] = '\0';
    us_set(r.title, sizeof r.title, t);
    us_set(r.subtitle, sizeof r.subtitle, q->raw);
    us_set(r.payload, sizeof r.payload, num);
    r.act[0] = "Copy Result";
    r.score = 2000;
    us_emit(out, &r);
}
static bool calc_activate(const us_result_t *r, u32 act, void *ctx) { (void)act; (void)ctx; to_clipboard(r->payload); return true; }

static void web_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0] || q->text[0] == '/' ) return;
    bool dot = false, space = false;
    for (const char *p = q->text; *p; p++) { if (*p == '.') dot = true; if (*p == ' ') space = true; }
    us_result_t r; us_result_init(&r, US_K_WEB);
    if (dot && !space && q->text[kstrlen(q->text) - 1] != '.') {
        char t[US_TITLE_MAX]; ksprintf(t, "Open %s", q->text);
        us_set(r.title, sizeof r.title, t);
        us_set(r.subtitle, sizeof r.subtitle, "Website");
        r.score = 350;
    } else {
        char t[US_TITLE_MAX]; ksprintf(t, "Search the web for \"%s\"", q->text);
        us_set(r.title, sizeof r.title, t);
        us_set(r.subtitle, sizeof r.subtitle, "DuckDuckGo in Browser");
        r.score = 12;
    }
    us_set(r.payload, sizeof r.payload, q->text);
    r.act[0] = "Open in Browser";
    us_emit(out, &r);
}
static bool web_activate(const us_result_t *r, u32 act, void *ctx) {
    (void)act; (void)ctx;
    window_t *w = open_or_focus(APP_BROWSER, "Browser");
    if (!w) return false;
    app_browser_open_url(w, r->payload);
    return true;
}

/* ---- the VFS crawler ------------------------------------------------------------------ */
#define CR_DEPTH 10
typedef struct { fs_node_t *dir; u32 next; u32 plen; } cr_level_t;
static cr_level_t s_cr[CR_DEPTH];
static i32  s_cr_sp = -1;
static char s_cr_path[FS_PATH_MAX];
static u32  s_cr_last_ms, s_cr_last_nodes, s_cr_day_ms;
static bool s_cr_first = true;

static void cr_set_today(void) {
    rtc_time_t t; rtc_read(&t);
    us_set_today(us_day_number(t.year, t.month, t.day));
}

static void cr_begin(void) {
    cr_set_today();
    us_index_begin();
    s_cr_sp = 0;
    s_cr[0].dir = vfs_root(); s_cr[0].next = 0; s_cr[0].plen = 0;
    s_cr_path[0] = '\0';
}

static bool cr_skip_top(const char *name) {
    return !kstrcmp(name, "dev") || !kstrcmp(name, "proc") || !kstrcmp(name, "sys") || !kstrcmp(name, "boot");
}

/* Visit up to `budget` nodes. Cheap enough to call every frame. */
static void cr_step(u32 budget) {
    u32 loads = 0;
    while (budget && s_cr_sp >= 0) {
        cr_level_t *L = &s_cr[s_cr_sp];
        fs_node_t *d = L->dir;
        if (!d->children_loaded && d->inode_num != 0) {
            if (loads++) return;                 /* one ext2 directory read per frame */
            vfs_find(d, "\x01");                 /* a miss, but it syncs the directory */
        }
        if (L->next >= d->child_count) { s_cr_sp--; continue; }
        fs_node_t *c = d->children[L->next++];
        budget--;
        if (!c || c->name[0] == '.' || c->name[0] == '\0') continue;
        if (s_cr_sp == 0 && cr_skip_top(c->name)) continue;
        if (!user_can_read(c)) continue;
        u32 plen = L->plen;
        u32 nl = (u32)kstrlen(c->name);
        if (plen + 1 + nl + 1 > FS_PATH_MAX) continue;
        s_cr_path[plen] = '/';
        kmemcpy(s_cr_path + plen + 1, c->name, nl + 1);
        bool is_dir = c->type == FS_DIR;
        us_index_add(s_cr_path, c->name, is_dir, -1);
        if (is_dir && s_cr_sp + 1 < CR_DEPTH) {
            s_cr[s_cr_sp + 1].dir = c; s_cr[s_cr_sp + 1].next = 0; s_cr[s_cr_sp + 1].plen = plen + 1 + nl;
            s_cr_sp++;
        } else s_cr_path[plen] = '\0';
    }
    if (s_cr_sp < 0) {
        us_index_end();
        s_cr_last_ms = timer_ms();
        s_cr_last_nodes = vfs_node_count();
    }
}

void usearch_tick(void) {
    u32 now = timer_ms();
    if (now - s_cr_day_ms > 5000u) { s_cr_day_ms = now; if (s_cr_sp < 0) cr_set_today(); }
    if (s_cr_sp >= 0) { cr_step(64); return; }
    bool due = s_cr_first ||
               ((u32)(now - s_cr_last_ms) > 8000u && vfs_node_count() != s_cr_last_nodes) ||
               (u32)(now - s_cr_last_ms) > 90000u;
    if (usearch_open) due = due && ((u32)(now - s_cr_last_ms) > 3000u || s_cr_first);   /* never reshuffle mid-search */
    if (!due) return;
    s_cr_first = false;
    cr_begin();
}

/* ---- registration --------------------------------------------------------------------- */
static bool s_registered = false;
static void usearch_register_builtins(void) {
    if (s_registered) return;
    s_registered = true;
    us_register_provider(&(us_provider_t){ "calc",     US_K_CALC,    0,   calc_search,      calc_activate,     NULL });
    us_register_provider(&(us_provider_t){ "apps",     US_K_APP,     120, apps_search,      apps_activate,     NULL });
    us_register_provider(&(us_provider_t){ "actions",  US_K_ACTION,  60,  actions_search,   actions_activate,  NULL });
    us_register_provider(&(us_provider_t){ "settings", US_K_SETTING, 40,  settings_search,  settings_activate, NULL });
    us_register_provider(&(us_provider_t){ "files",    US_K_FILE,    0,   files_search,     files_activate,    NULL });
    us_register_provider(&(us_provider_t){ "cmd-hist", US_K_COMMAND, 0,   cmd_ring_search,  cmd_activate,      NULL });
    us_register_provider(&(us_provider_t){ "cmd-table",US_K_COMMAND, 0,   cmd_table_search, cmd_activate,      NULL });
    us_register_provider(&(us_provider_t){ "history",  US_K_HISTORY, 0,   hist_ring_search, hist_activate,     NULL });
    us_register_provider(&(us_provider_t){ "web",      US_K_WEB,     0,   web_search,       web_activate,      NULL });
}

/* Home (gui/launcher.c) searches through the same providers. */
void usearch_register(void) { usearch_register_builtins(); }

/* ---- overlay state ---------------------------------------------------------------------- */
#define UP_W        680
#define UP_FIELD_H  56
#define UP_ROW_H    48
#define UP_ROWS     8
#define UP_FOOT_H   36

static char        s_q[US_QUERY_MAX];
static u32         s_qlen;
static us_result_t s_res[US_MAX_RESULTS];
static u32         s_nres;
static us_query_t  s_parsed;
static int         s_sel, s_top;
static u32         s_act;          /* selected action of the selected row */
static bool        s_prev_open;
static u32         s_open_ms;

static const char *const KIND_NAME[US_K_COUNT] = { "App", "File", "Setting", "Command", "History", "Action", "Web", "Calc" };

static void run_search(void) {
    usearch_register_builtins();
    u32 now = timer_ms(); (void)now;
    cr_set_today();
    s_nres = us_search(s_q, s_res, US_MAX_RESULTS, &s_parsed);
    if (s_sel >= (int)s_nres) s_sel = s_nres ? (int)s_nres - 1 : 0;
    s_act = 0;
    if (s_top > s_sel) s_top = s_sel;
}

static void clamp_view(void) {
    if (s_sel < s_top) s_top = s_sel;
    if (s_sel >= s_top + UP_ROWS) s_top = s_sel - UP_ROWS + 1;
    if (s_top < 0) s_top = 0;
}

static void usearch_close(void) { usearch_open = false; }

static void activate_selected(u32 act) {
    if (!s_nres || s_sel < 0 || s_sel >= (int)s_nres) return;
    us_result_t r = s_res[s_sel];            /* the list may be rebuilt by the action */
    if (us_activate(&r, act)) usearch_close();
}

bool usearch_visible(void) { return usearch_open; }

void usearch_toggle(void) {
    usearch_open = !usearch_open;
    if (usearch_open) {
        launcher_open = false;
        s_q[0] = '\0'; s_qlen = 0; s_sel = 0; s_top = 0; s_act = 0;
        run_search();
    }
}

/* ---- layout ---------------------------------------------------------------------------- */
typedef struct { rect_t panel, field, list, foot; i32 rows; } up_layout_t;
static void up_layout(up_layout_t *L) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    i32 w = sw - 32 < UP_W ? sw - 32 : UP_W;
    i32 rows = (i32)s_nres < UP_ROWS ? (i32)s_nres : UP_ROWS;
    i32 empty_h = s_nres == 0 && s_qlen ? 64 : 0;
    i32 h = UP_FIELD_H + rows * UP_ROW_H + empty_h + UP_FOOT_H + 8;
    i32 x = (sw - w) / 2, y = TOPBAR_H + (sh - TOPBAR_H) / 7;
    if (y + h > sh - 20) y = sh - 20 - h;
    if (y < TOPBAR_H + 4) y = TOPBAR_H + 4;
    L->panel = rect_make(x, y, w, h);
    L->field = rect_make(x, y, w, UP_FIELD_H);
    L->list  = rect_make(x, y + UP_FIELD_H, w, rows * UP_ROW_H + empty_h);
    L->foot  = rect_make(x, y + h - UP_FOOT_H - 4, w, UP_FOOT_H);
    L->rows  = rows;
}

static ui_glyph_t kind_glyph(const us_result_t *r) {
    switch (r->kind) {
    case US_K_FILE:    return r->nact == 2 ? UI_GLYPH_FOLDER : UI_GLYPH_HOME;
    case US_K_SETTING: return UI_GLYPH_SLIDERS;
    case US_K_COMMAND: return UI_GLYPH_ARROW_R;
    case US_K_HISTORY: return UI_GLYPH_CLOCK;
    case US_K_ACTION:  return UI_GLYPH_POWER;
    case US_K_WEB:     return UI_GLYPH_SEARCH;
    case US_K_CALC:    return UI_GLYPH_PLUS;
    default:           return UI_GLYPH_GRID;
    }
}

/* One line saying how the grammar read the query, so "files from yesterday"
 * is never a black box. */
static void interpretation(char *out, u32 cap) {
    out[0] = '\0';
    if (!s_parsed.nl) return;
    u32 o = 0;
#define APPEND(s) do { const char *_s = (s); while (*_s && o + 1 < cap) out[o++] = *_s++; out[o] = '\0'; } while (0)
    if (s_parsed.restricted) {
        bool first = true;
        for (u32 k = 0; k < US_K_COUNT; k++) if (s_parsed.kinds & US_KIND_BIT(k)) {
            if (!first) APPEND(" + ");
            APPEND(KIND_NAME[k]); first = false;
        }
    }
    if (s_parsed.exts) {
        APPEND(" type:");
        if (s_parsed.exts & US_X_IMAGE) APPEND("image ");
        if (s_parsed.exts & US_X_TEXT)  APPEND("text ");
        if (s_parsed.exts & US_X_CODE)  APPEND("code ");
        if (s_parsed.exts & US_X_DOC)   APPEND("doc ");
    }
    if (s_parsed.day_lo != US_DAY_ANY) {
        if (s_parsed.day_lo == s_parsed.day_hi) APPEND(s_parsed.day_lo == 0 ? "  today" : (s_parsed.day_lo == 1 ? "  yesterday" : "  on that day"));
        else { char b[24]; ksprintf(b, "  last %d days", (int)s_parsed.day_hi); APPEND(b); }
    }
    if (s_parsed.recent) APPEND("  recent first");
    if (s_parsed.text[0]) { APPEND("  matching \""); APPEND(s_parsed.text); APPEND("\""); }
#undef APPEND
}

/* ---- drawing ------------------------------------------------------------------------------ */
void usearch_draw(mouse_t *m) {
    if (!usearch_open) { s_prev_open = false; return; }
    if (!s_prev_open) { s_prev_open = true; s_open_ms = timer_ms(); }
    up_layout_t L; up_layout(&L);
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    u32 ink = g_theme->ink, ink2 = g_theme->ink2;
    u32 over = g_theme->is_dark ? 0xFFFFFFu : g_theme->ink;

    gfx_rect_blend(0, TOPBAR_H, sw, sh - TOPBAR_H, g_theme->is_dark ? 0x05070Fu : 0x30364Au, 120);
    gfx_shadow_soft_ex(L.panel.x, L.panel.y, L.panel.w, L.panel.h, 20, 36, 90, 10);
    gfx_rect_rounded(L.panel.x, L.panel.y, L.panel.w, L.panel.h, 20, g_theme->raised);
    gfx_rect_rounded_outline(L.panel.x, L.panel.y, L.panel.w, L.panel.h, 20,
                             ui_mix(g_theme->raised, over, g_theme->is_dark ? 48 : 40));

    /* field */
    ui_glyph(UI_GLYPH_SEARCH, L.field.x + 20, L.field.y + (UP_FIELD_H - 22) / 2, 22, ink2);
    i32 tx = L.field.x + 54, ty = gfx_role_label_y(L.field.y, UP_FIELD_H, FONT_ROLE_UI, 3, FONT_W_REGULAR);
    if (!s_qlen) {
        gfx_str_role(tx, ty, "Search apps, files, settings, commands, history", g_theme->muted, FONT_ROLE_UI, 3, FONT_W_REGULAR);
    } else {
        gfx_str_role_fit(tx, ty, L.field.w - 80, s_q, ink, FONT_ROLE_UI, 3, FONT_W_REGULAR);
    }
    if ((timer_ms() / 500) % 2 == 0) {
        i32 cw = s_qlen ? gfx_str_role_width(s_q, FONT_ROLE_UI, 3, FONT_W_REGULAR) : 0;
        if (cw > L.field.w - 80) cw = L.field.w - 80;
        gfx_rect(tx + cw + 1, ty + 1, 2, gfx_role_line_h(FONT_ROLE_UI, 3) - 2, g_theme->care);
    }
    gfx_rect(L.field.x + 16, L.field.y + UP_FIELD_H - 1, L.field.w - 32, 1, ui_mix(g_theme->raised, over, 28));

    /* rows */
    clamp_view();
    for (i32 i = 0; i < L.rows; i++) {
        i32 idx = s_top + i;
        if (idx >= (i32)s_nres) break;
        const us_result_t *r = &s_res[idx];
        rect_t rr = rect_make(L.list.x + 8, L.list.y + i * UP_ROW_H + 2, L.list.w - 16, UP_ROW_H - 4);
        bool sel = idx == s_sel;
        bool hov = m && rect_contains(rr, m->x, m->y);
        if (sel) gfx_rect_rounded(rr.x, rr.y, rr.w, rr.h, 12, ui_mix(g_theme->raised, g_theme->care, g_theme->is_dark ? 70 : 52));
        else if (hov) gfx_rect_rounded_blend(rr.x, rr.y, rr.w, rr.h, 12, over, g_theme->is_dark ? 20 : 13);
        u32 fg = sel ? (g_theme->is_dark ? 0xFFFFFFu : g_theme->ink) : ink;
        i32 ix = rr.x + 10, iy = rr.y + (rr.h - 28) / 2;
        if (r->kind == US_K_APP && r->id) ui_app_icon(ui_icon_for_app((app_id_t)(r->id - 1)), ix, iy, 28);
        else ui_glyph(kind_glyph(r), ix + 2, iy + 2, 24, sel ? fg : ink2);
        /* kind label at the right */
        const char *kn = KIND_NAME[r->kind];
        i32 kw = gfx_str_role_width(kn, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role(rr.x + rr.w - kw - 14, gfx_role_label_y(rr.y, rr.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), kn,
                     sel ? fg : g_theme->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 textx = ix + 28 + 14, tw = rr.w - (textx - rr.x) - kw - 30;
        i32 l2 = gfx_role_line_h(FONT_ROLE_UI, 2), l1 = gfx_role_line_h(FONT_ROLE_UI, 1);
        i32 y0 = rr.y + (rr.h - (l2 + l1)) / 2;
        gfx_str_role_fit(textx, y0, tw, r->title, fg, FONT_ROLE_UI, 2, FONT_W_BOLD);
        if (r->subtitle[0])
            gfx_str_role_fit(textx, y0 + l2, tw, r->subtitle, sel ? fg : ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    if (s_nres == 0 && s_qlen) {
        const char *msg = "No results";
        i32 w = gfx_str_role_width(msg, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        gfx_str_role(L.list.x + (L.list.w - w) / 2, L.list.y + 22, msg, ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    }
    if ((i32)s_nres > UP_ROWS) {      /* scroll thumb */
        i32 th = L.list.h * UP_ROWS / (i32)s_nres, ty2 = L.list.y + (L.list.h - th) * s_top / ((i32)s_nres - UP_ROWS);
        gfx_rect_rounded_blend(L.list.x + L.list.w - 6, ty2, 3, th, 2, over, 70);
    }

    /* footer: interpretation (left) + action chips (right) */
    gfx_rect(L.foot.x + 16, L.foot.y - 1, L.foot.w - 32, 1, ui_mix(g_theme->raised, over, 22));
    i32 l1 = gfx_role_line_h(FONT_ROLE_UI, 1);
    i32 fy = L.foot.y + (L.foot.h - l1) / 2;
    i32 right = L.foot.x + L.foot.w - 16;
    if (s_nres && s_sel < (int)s_nres) {
        const us_result_t *r = &s_res[s_sel];
        for (int a = (int)r->nact - 1; a >= 0; a--) {
            const char *lab = r->act[a] ? r->act[a] : "Open";
            i32 cw = gfx_str_role_width(lab, FONT_ROLE_UI, 1, FONT_W_BOLD) + 20;
            rect_t cr = rect_make(right - cw, L.foot.y + 5, cw, L.foot.h - 10);
            bool on = (u32)a == s_act;
            if (on) gfx_rect_rounded(cr.x, cr.y, cr.w, cr.h, cr.h / 2, g_theme->care);
            else gfx_rect_rounded_blend(cr.x, cr.y, cr.w, cr.h, cr.h / 2, over, g_theme->is_dark ? 26 : 16);
            gfx_str_role(cr.x + 10, fy, lab, on ? g_theme->on_care : ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            right = cr.x - 6;
        }
    }
    char hint[160];
    interpretation(hint, sizeof hint);
    const char *left = hint[0] ? hint : "Up/Down choose   Tab actions   Enter run   Esc close";
    gfx_str_role_fit(L.foot.x + 18, fy, right - L.foot.x - 30, left, hint[0] ? g_theme->care : g_theme->muted,
                     FONT_ROLE_UI, 1, FONT_W_REGULAR);
}

/* ---- input ------------------------------------------------------------------------------- */
void usearch_handle_key(char c) {
    if (!usearch_open) return;
    u8 k = (u8)c;
    if (c == 27) { usearch_close(); return; }
    if (c == '\n' || c == 13) { activate_selected(s_act); return; }
    if (k == KEY_NAV_DOWN || c == 14) { if (s_nres) { s_sel = (s_sel + 1) % (int)s_nres; s_act = 0; clamp_view(); } return; }
    if (k == KEY_NAV_UP   || c == 16) { if (s_nres) { s_sel = (s_sel + (int)s_nres - 1) % (int)s_nres; s_act = 0; clamp_view(); } return; }
    if (k == KEY_NAV_PGDN) { if (s_nres) { s_sel += UP_ROWS; if (s_sel >= (int)s_nres) s_sel = (int)s_nres - 1; s_act = 0; clamp_view(); } return; }
    if (k == KEY_NAV_PGUP) { s_sel -= UP_ROWS; if (s_sel < 0) s_sel = 0; s_act = 0; clamp_view(); return; }
    if (k == KEY_NAV_HOME) { s_sel = 0; s_act = 0; clamp_view(); return; }
    if (k == KEY_NAV_END)  { if (s_nres) s_sel = (int)s_nres - 1; s_act = 0; clamp_view(); return; }
    if (c == '\t' || k == KEY_NAV_RIGHT) {
        if (s_nres) s_act = (s_act + 1) % s_res[s_sel].nact;
        return;
    }
    if (k == KEY_NAV_LEFT) {
        if (s_nres) s_act = (s_act + s_res[s_sel].nact - 1) % s_res[s_sel].nact;
        return;
    }
    if (c == 21) { s_q[0] = '\0'; s_qlen = 0; s_sel = 0; s_top = 0; run_search(); return; }   /* Ctrl+U */
    if (c == '\b') {
        if (s_qlen) { s_q[--s_qlen] = '\0'; s_sel = 0; s_top = 0; run_search(); }
        return;
    }
    if (c >= 32 && c <= 126 && s_qlen < US_QUERY_MAX - 1) {
        s_q[s_qlen++] = c; s_q[s_qlen] = '\0';
        s_sel = 0; s_top = 0;
        run_search();
    }
}

void usearch_handle_mouse(mouse_t *m) {
    if (!usearch_open) return;
    up_layout_t L; up_layout(&L);
    if (m->scroll_delta != 0 && s_nres) {
        s_sel += m->scroll_delta > 0 ? -1 : 1;
        if (s_sel < 0) s_sel = 0;
        if (s_sel >= (int)s_nres) s_sel = (int)s_nres - 1;
        clamp_view(); s_act = 0;
    }
    for (i32 i = 0; i < L.rows; i++) {
        rect_t rr = rect_make(L.list.x + 8, L.list.y + i * UP_ROW_H + 2, L.list.w - 16, UP_ROW_H - 4);
        i32 idx = s_top + i;
        if (idx >= (i32)s_nres || !rect_contains(rr, m->x, m->y)) continue;
        if (m->left_clicked) { s_sel = idx; activate_selected(0); }
        return;
    }
    if (!m->left_clicked) return;
    if (rect_contains(L.foot, m->x, m->y) && s_nres) {
        const us_result_t *r = &s_res[s_sel];
        i32 right = L.foot.x + L.foot.w - 16;
        for (int a = (int)r->nact - 1; a >= 0; a--) {
            const char *lab = r->act[a] ? r->act[a] : "Open";
            i32 cw = gfx_str_role_width(lab, FONT_ROLE_UI, 1, FONT_W_BOLD) + 20;
            rect_t cr = rect_make(right - cw, L.foot.y + 5, cw, L.foot.h - 10);
            if (rect_contains(cr, m->x, m->y)) { activate_selected((u32)a); return; }
            right = cr.x - 6;
        }
        return;
    }
    if (!rect_contains(L.panel, m->x, m->y)) usearch_close();
}
