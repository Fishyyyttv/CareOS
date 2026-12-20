/* gui/pip/pip_actions_builtin.c -- the actions Pip ships with, wired to real apps. */
#include "pip_look.h"
#include "../looks_apply.h"
#include "../theme.h"
#include "pip.h"
#include "pip_chat.h"
#include "pip_assist.h"
#include "pip_actions.h"
#include "pip_actions_builtin.h"
#include "pip_diag.h"
#include "../careflow/careflow_runner.h"
#include "../../apps/apps_common.h"
#include "../session/session.h"

static bool g_inited;

static void cat_u(char *b, u32 v) { char d[12]; kutoa(v, d, 10); kstrcat(b, d); }
static void put(char *out, u32 cap, const char *s) { kstrncpy(out, s, cap - 1); out[cap - 1] = '\0'; }
static void add(char *out, u32 cap, const char *s) { u32 n = (u32)kstrlen(out); if (n + 1 < cap) { kstrncpy(out + n, s, cap - n - 1); out[cap - 1] = '\0'; } }

/* ---- sys.* ------------------------------------------------------------------- */
static bool act_time(const char *a, char *out, u32 cap) {
    (void)a;
    rtc_time_t t; clock_read_local(&t);
    char b[48]; b[0] = 0;
    kstrcat(b, "It's "); if (t.hour < 10) kstrcat(b, "0"); cat_u(b, t.hour); kstrcat(b, ":"); if (t.minute < 10) kstrcat(b, "0"); cat_u(b, t.minute); kstrcat(b, ".");
    put(out, cap, b);
    return true;
}
static bool act_memory(const char *a, char *out, u32 cap) {
    (void)a;
    char b[120]; b[0] = 0;
    kstrcat(b, "Heap: "); cat_u(b, kmem_used() / (1024u * 1024u)); kstrcat(b, " MiB used, ");
    cat_u(b, kmem_free_bytes() / (1024u * 1024u)); kstrcat(b, " MiB free.");
    put(out, cap, b);
    return true;
}
static bool act_windows(const char *a, char *out, u32 cap) {
    (void)a;
    u32 n = 0; char list[160]; list[0] = 0;
    for (u32 i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window((int)i);
        if (!w || !w->active || w->app == APP_PIP) continue;
        if (n < 6) { if (n) kstrcat(list, ", "); kstrcat(list, w->title); }
        n++;
    }
    if (!n) put(out, cap, "Nothing is open.");
    else { char b[220]; b[0] = 0; cat_u(b, n); kstrcat(b, n == 1 ? " window: " : " windows: "); kstrcat(b, list); put(out, cap, b); }
    return true;
}

/* ---- app.open / session ----------------------------------------------------- */
static bool act_open(const char *args, char *out, u32 cap) {
    char name[32];
    pip_arg_get(args, "app", name, sizeof name);
    if (!cf_open_app_named(name)) { put(out, cap, "I couldn't open that app."); return false; }
    put(out, cap, "Opened "); add(out, cap, name); add(out, cap, ".");
    return true;
}
static bool act_minimize_all(const char *a, char *out, u32 cap) { (void)a; wm_minimize_all(); put(out, cap, "All windows minimized."); return true; }
static bool act_lock(const char *a, char *out, u32 cap) { (void)a; g_lock_request = true; put(out, cap, "Locking the screen."); return true; }

/* ---- settings --------------------------------------------------------------- */
static bool act_theme(const char *args, char *out, u32 cap) {
    char m[12]; pip_arg_get(args, "mode", m, sizeof m);
    u32 mode;
    if (cf_ieq(m, "dark")) mode = 0; else if (cf_ieq(m, "light")) mode = 1; else if (cf_ieq(m, "auto")) mode = 2;
    else { put(out, cap, "Theme mode must be dark, light or auto."); return false; }
    app_settings_apply_theme(mode);
    put(out, cap, mode == 0 ? "Dark mode is on." : mode == 1 ? "Light mode is on." : "Auto theme is on.");
    return true;
}
/* The look: one token, "mode" or "accent" (gui/looks_apply.c checks it again). */
static bool act_look_set(const char *args, char *out, u32 cap) {
    char t[24], v[24];
    pip_arg_get(args, "token", t, sizeof t); pip_arg_get(args, "value", v, sizeof v);
    if (looks_set(t, v)) { put(out, cap, "Done."); return true; }
    put(out, cap, "That value is outside what the look allows.");
    return false;
}
static bool act_look_apply(const char *args, char *out, u32 cap) {
    char n[24]; pip_arg_get(args, "name", n, sizeof n);
    int i = looks_find(n);
    if (i < 0 || !looks_apply((u32)i)) { put(out, cap, "There is no Look with that name."); return false; }
    put(out, cap, "Done.");
    return true;
}
static bool act_look_reset(const char *args, char *out, u32 cap) {
    (void)args;
    int i = looks_find("Dusk");
    bool ok = i >= 0 && theme_unset("all") && looks_apply((u32)i);
    put(out, cap, ok ? "Back to how CareOS looks out of the box." : "Could not reset the look.");
    return ok;
}
static bool act_dnd(const char *args, char *out, u32 cap) {
    char m[8]; pip_arg_get(args, "on", m, sizeof m);
    bool on = cf_ieq(m, "on") || cf_ieq(m, "yes") || cf_ieq(m, "true") || cf_ieq(m, "1");
    notify_set_dnd(on); settings_set_dnd(on);
    put(out, cap, on ? "Do Not Disturb is on." : "Do Not Disturb is off.");
    return true;
}

/* ---- files ------------------------------------------------------------------ */
static u32 g_hits, g_seen;
static void walk(fs_node_t *dir, const char *q, u32 depth, char *out, u32 cap) {
    if (!dir || dir->type != FS_DIR || depth > 4 || g_seen > 2000) return;
    vfs_find(dir, "\x01");
    for (u32 i = 0; i < dir->child_count && g_hits < 6; i++) {
        fs_node_t *c = dir->children[i];
        if (!c) continue;
        g_seen++;
        if (cf_icontains(c->name, q)) { char p[96]; vfs_get_path(c, p, sizeof p); add(out, cap, "\n"); add(out, cap, p); g_hits++; }
        if (c->type == FS_DIR) walk(c, q, depth + 1, out, cap);
    }
}
static bool act_find(const char *args, char *out, u32 cap) {
    char q[32]; pip_arg_get(args, "name", q, sizeof q);
    char home[64]; app_home_path(home);
    g_hits = 0; g_seen = 0;
    put(out, cap, "Matches:");
    walk(vfs_resolve_path(home), q, 0, out, cap);
    if (!g_hits) put(out, cap, "I found nothing with that name in your home folder.");
    return true;
}

static bool act_note_create(const char *args, char *out, u32 cap) {
    char title[40], text[120];
    pip_arg_get(args, "title", title, sizeof title);
    if (!pip_arg_get(args, "text", text, sizeof text)) text[0] = 0;
    char home[64]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) { put(out, cap, "There's no home folder to save into (guest session)."); return false; }
    char dirp[80]; kstrcpy(dirp, home); kstrcat(dirp, "/Notes");
    fs_node_t *dir = cf_vfs_mkdirp(dirp);
    if (!dir) { put(out, cap, "I couldn't create the Notes folder."); return false; }
    char fname[FS_NAME_MAX]; u32 n = 0;
    for (u32 i = 0; title[i] && n < 40; i++) {
        char c = title[i];
        fname[n++] = (c == '/' || c == '\\' || c < 32) ? '-' : c;
    }
    if (!n) { put(out, cap, "A note needs a title."); return false; }
    fname[n] = 0;
    char base[FS_NAME_MAX]; kstrcpy(base, fname);
    kstrcat(fname, ".md");
    for (u32 i = 2; vfs_find(dir, fname) && i < 100; i++) {          /* never overwrite a note */
        kstrcpy(fname, base); kstrcat(fname, " "); cat_u(fname, i); kstrcat(fname, ".md");
    }
    fs_node_t *f = vfs_mkfile(dir, fname);
    if (!f) { put(out, cap, "I couldn't create the note file."); return false; }
    char body[200]; body[0] = 0;
    kstrcat(body, "# "); kstrcat(body, title); kstrcat(body, "\n\n"); kstrcat(body, text); kstrcat(body, "\n");
    vfs_write(f, body, (u32)kstrlen(body));
    put(out, cap, "Created the note \""); add(out, cap, fname); add(out, cap, "\" in your Notes folder.");
    return true;
}

/* ---- crash diagnosis ---------------------------------------------------------- */
static bool act_crash(const char *args, char *out, u32 cap) {
    char want[32]; if (!pip_arg_get(args, "app", want, sizeof want)) want[0] = 0;
    fs_node_t *d = vfs_resolve_path(PIP_CRASH_DIR);
    if (!d || d->type != FS_DIR) { put(out, cap, "There's no crash report folder (/var/crash), so nothing has crashed and been recorded."); return true; }
    vfs_find(d, "\x01");
    fs_node_t *best = NULL; char best_stamp[40]; best_stamp[0] = 0; char best_proc[40]; best_proc[0] = 0;
    u32 total = 0;
    for (u32 i = 0; i < d->child_count; i++) {
        fs_node_t *c = d->children[i];
        char proc[40], stamp[40];
        if (!c || c->type != FS_FILE || !pip_diag_name_split(c->name, proc, sizeof proc, stamp, sizeof stamp)) continue;
        total++;
        if (!pip_diag_proc_matches(proc, want)) continue;
        if (!best || pip_diag_newer(stamp, best_stamp)) { best = c; kstrcpy(best_stamp, stamp); kstrcpy(best_proc, proc); }
    }
    if (!best) {
        if (!total) put(out, cap, "/var/crash is empty: no crash reports are recorded.");
        else if (want[0]) { put(out, cap, "I have no crash report for \""); add(out, cap, want); add(out, cap, "\" -- try asking without a name to see the latest one."); }
        return true;
    }
    pip_crash_t c;
    pip_diag_parse(vfs_file_str(best), &c);
    if (!c.proc[0]) kstrncpy(c.proc, best_proc, sizeof c.proc - 1);
    char ex[360]; pip_diag_explain(&c, ex, sizeof ex);
    put(out, cap, "Report ");
    add(out, cap, best->name); add(out, cap, ":\n"); add(out, cap, ex);
    return true;
}

/* ---- CareFlow ------------------------------------------------------------------ */
static bool act_flow_list(const char *a, char *out, u32 cap) {
    (void)a;
    cf_set_t *s = careflow_rules();
    if (!s->n) { put(out, cap, "You have no CareFlow rules yet. Open CareFlow to add one, or ask me to sort your downloads."); return true; }
    put(out, cap, "CareFlow rules:");
    for (u32 i = 0; i < s->n; i++) { add(out, cap, "\n- "); add(out, cap, s->rules[i].name); add(out, cap, s->rules[i].enabled ? "" : " (off)"); }
    return true;
}
static bool act_flow_run(const char *args, char *out, u32 cap) {
    char nm[32]; pip_arg_get(args, "rule", nm, sizeof nm);
    cf_set_t *s = careflow_rules();
    for (u32 i = 0; i < s->n; i++) if (cf_icontains(s->rules[i].name, nm)) { careflow_run_now(i, out, cap); return true; }
    put(out, cap, "I couldn't find a CareFlow rule with that name.");
    return false;
}
static bool act_sort_downloads(const char *a, char *out, u32 cap) {
    (void)a;
    cf_set_t *s = careflow_rules();
    char dl[96]; careflow_downloads_path(dl);
    i32 idx = -1;
    for (u32 i = 0; i < s->n; i++) if (s->rules[i].trig == CFT_FILE_APPEARS && s->rules[i].acts[0].kind == CFA_SORT_BY_TYPE && cf_ieq(s->rules[i].targ, dl)) idx = (i32)i;
    if (idx < 0) {
        cf_rule_t r; cf_template_sort_downloads(&r, dl);
        idx = cf_set_add(s, &r);
        if (idx < 0) { put(out, cap, "CareFlow is full; delete a rule first."); return false; }
        careflow_save();
    }
    if (!cf_vfs_mkdirp(dl)) { put(out, cap, "I couldn't create the Downloads folder."); return false; }
    char rep[80]; u32 n = careflow_run_now((u32)idx, rep, sizeof rep);
    put(out, cap, "Sorted your Downloads into Images, Documents, Audio and so on (");
    add(out, cap, rep); add(out, cap, n ? "" : " Nothing needed moving."); add(out, cap, ") New downloads will be sorted automatically.");
    return true;
}

static bool act_audit(const char *a, char *out, u32 cap) {
    (void)a;
    char b[360]; pip_audit_format(b, sizeof b, 6);
    if (!b[0]) put(out, cap, "I haven't run any actions yet."); else { put(out, cap, "Recent actions:\n"); add(out, cap, b); }
    return true;
}

/* ---- audit sink + init ---------------------------------------------------------- */
static void audit_sink(const char *line) {
    if (user_current_uid() != 0 && !vfs_resolve_path("/var")) { /* /var may not exist for plain users; the helper creates it */ }
    cf_vfs_append_tail(PIP_AUDIT_FILE, line);
}

void pip_actions_builtin_init(void) {
    if (g_inited) return;
    g_inited = true;
    pip_actions_init(timer_ms, audit_sink);
    pip_register_action("sys.time", "tell the time", "", PIP_PERM_READ_SYSTEM, false, act_time);
    pip_register_action("sys.memory", "report memory use", "", PIP_PERM_READ_SYSTEM, false, act_memory);
    pip_register_action("sys.windows", "list open windows", "", PIP_PERM_READ_SYSTEM, false, act_windows);
    pip_register_action("sys.crash", "diagnose the latest crash report in /var/crash", "app:str", PIP_PERM_READ_SYSTEM, false, act_crash);
    pip_register_action("pip.audit", "show what actions I ran recently", "", PIP_PERM_READ_SYSTEM, false, act_audit);
    pip_register_action("app.open", "open an app by name", "app:str!", PIP_PERM_OPEN_APPS, false, act_open);
    pip_register_action("app.minimize_all", "minimize every window", "", PIP_PERM_OPEN_APPS, false, act_minimize_all);
    pip_register_action("files.find", "search your home folder for a name", "name:str!", PIP_PERM_READ_FILES, false, act_find);
    pip_register_action("notes.create", "create a note in ~/Notes", "title:str!,text:str", PIP_PERM_WRITE_FILES, false, act_note_create);
    pip_register_action("settings.theme", "switch dark / light / auto", "mode:str!", PIP_PERM_SETTINGS, false, act_theme);
    pip_register_action("look.set", "change one part of the look within its limits", "token:str!,value:str!", PIP_PERM_SETTINGS, false, act_look_set);
    pip_register_action("look.apply", "put one of the built-in Looks in force", "name:str!", PIP_PERM_SETTINGS, false, act_look_apply);
    pip_register_action("look.reset", "back to the designed look", "", PIP_PERM_SETTINGS, false, act_look_reset);
    pip_register_action("settings.dnd", "turn Do Not Disturb on or off", "on:str!", PIP_PERM_SETTINGS, false, act_dnd);
    pip_register_action("session.lock", "lock the screen", "", PIP_PERM_SESSION, false, act_lock);
    pip_register_action("careflow.list", "list your CareFlow automation rules", "", PIP_PERM_READ_SYSTEM, false, act_flow_list);
    pip_register_action("careflow.run", "run a CareFlow rule now", "rule:str!", PIP_PERM_WRITE_FILES, false, act_flow_run);
    pip_register_action("careflow.sort_downloads", "sort Downloads by file type", "", PIP_PERM_WRITE_FILES, false, act_sort_downloads);
}

/* ---- chat bridge ------------------------------------------------------------------ */
static void lower(const char *in, char *o, u32 cap) {
    u32 n = 0;
    for (; in[n] && n + 1 < cap; n++) o[n] = (in[n] >= 'A' && in[n] <= 'Z') ? (char)(in[n] + 32) : in[n];
    o[n] = 0;
}
static bool has(const char *h, const char *needle) { return cf_icontains(h, needle); }
static bool is_yes(const char *t) { return cf_ieq(t, "yes") || cf_ieq(t, "y") || cf_ieq(t, "yep") || cf_ieq(t, "yeah") || cf_ieq(t, "ok") || cf_ieq(t, "okay") || cf_ieq(t, "sure") || cf_ieq(t, "go ahead") || cf_ieq(t, "do it") || cf_ieq(t, "yes please"); }
static bool is_no(const char *t) { return cf_ieq(t, "no") || cf_ieq(t, "n") || cf_ieq(t, "nope") || cf_ieq(t, "cancel") || cf_ieq(t, "stop") || cf_ieq(t, "no thanks"); }

static void trim(char *s) {
    u32 n = (u32)kstrlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '?' || s[n - 1] == '.' || s[n - 1] == '!')) s[--n] = 0;
    u32 st = 0; while (s[st] == ' ') st++;
    if (st) { u32 i = 0; while (s[st + i]) { s[i] = s[st + i]; i++; } s[i] = 0; }
}

/* "why did my browser crash" -> "browser" */
static void crash_subject(const char *low, char *app, u32 cap) {
    app[0] = 0;
    static const char *const LEADS[] = { "did my ", "did the ", "did ", "has my ", "has the ", "is my ", "does my ", "does the ", "keeps crashing", "my ", "the " };
    u32 at = 0xffffffffu;
    const char *p = 0;
    for (u32 k = 0; k < sizeof LEADS / sizeof LEADS[0] && !p; k++) {
        u32 ll = (u32)kstrlen(LEADS[k]);
        for (u32 i = 0; low[i]; i++) {
            u32 j = 0; while (j < ll && low[i + j] == LEADS[k][j]) j++;
            if (j == ll) { p = low + i + ll; at = i; break; }
        }
    }
    (void)at;
    if (!p) return;
    u32 n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '?' && n + 1 < cap) { app[n] = p[n]; n++; }
    app[n] = 0;
    if (cf_ieq(app, "crash") || cf_ieq(app, "crashed") || cf_ieq(app, "it") || cf_ieq(app, "something") || cf_ieq(app, "anything") || cf_ieq(app, "keep") || cf_ieq(app, "keeps") || cf_ieq(app, "computer") || cf_ieq(app, "pc") || cf_ieq(app, "system")) app[0] = 0;
}

static u32 chat_result(pip_ar_t r, char *reply) {
    if (r == PIP_AR_OK) pip_event(PE_DONE);
    else if (r == PIP_AR_NEEDS_CONFIRM) pip_event(PE_THINK);
    else pip_event(PE_OOPS);
    (void)reply;
    return 1;
}

bool pip_actions_chat(const char *text, char *reply, u32 cap) {
    pip_actions_builtin_init();
    char low[160]; lower(text, low, sizeof low); trim(low);
    reply[0] = 0;

    /* an open question about an action always takes priority; any other words cancel it */
    char pn[PIP_ACT_NAME];
    if (pip_action_pending(pn, sizeof pn)) {
        if (is_yes(low)) { chat_result(pip_action_confirm(true, reply, cap), reply); return true; }
        if (is_no(low))  { chat_result(pip_action_confirm(false, reply, cap), reply); return true; }
        pip_action_cancel_pending();            /* anything else: drop the question, then carry on */
    }

    if (has(low, "crash") && (has(low, "why") || has(low, "what") || has(low, "diagnos") || has(low, "report") || has(low, "keeps") || has(low, "explain") || has(low, "happen"))) {
        char args[48]; char app[32]; crash_subject(low, app, sizeof app);
        args[0] = 0; if (app[0]) { kstrcpy(args, "app="); kstrcat(args, app); }
        chat_result(pip_action_invoke("sys.crash", args, reply, cap), reply);
        return true;
    }
    if (cf_ieq(low, "list actions") || cf_ieq(low, "actions") || has(low, "what actions") || has(low, "which actions") || has(low, "available actions")) {
        pip_actions_describe(reply, cap); pip_event(PE_DONE); return true;
    }
    if (has(low, "action log") || has(low, "audit log") || has(low, "what did you do") || has(low, "what have you done")) {
        chat_result(pip_action_invoke("pip.audit", "", reply, cap), reply); return true;
    }
    if ((has(low, "sort") || has(low, "organi") || has(low, "tidy") || has(low, "clean up")) && has(low, "download")) {
        chat_result(pip_action_invoke("careflow.sort_downloads", "", reply, cap), reply); return true;
    }
    if (has(low, "careflow") || has(low, "automation") || cf_ieq(low, "my rules")) {
        if (has(low, "list") || has(low, "what") || has(low, "show")) { chat_result(pip_action_invoke("careflow.list", "", reply, cap), reply); return true; }
        chat_result(pip_action_invoke("app.open", "app=CareFlow", reply, cap), reply); return true;
    }
    /* The look: "make it darker and calmer", "purple", "use the Aurora look". Words
     * only, no network; each change goes through the validated action. */
    {
        static pip_look_now_t now;
        static pip_look_plan_t plan;
        now.dark = g_theme->is_dark;
        for (int i = 0; i < LK_COUNT; i++) now.num[i] = theme_num(i);
        if (pip_look_plan(text, &now, &plan)) {
            pip_ar_t r = PIP_AR_OK;
            char args[80];
            if (plan.preset >= 0) { ksprintf(args, "name=%s", looks_at((u32)plan.preset)->name); r = pip_action_invoke("look.apply", args, reply, cap); }
            else if (plan.reset) r = pip_action_invoke("look.reset", "", reply, cap);
            for (u32 i = 0; i < plan.n && r == PIP_AR_OK; i++) {
                ksprintf(args, "token=%s; value=%s", plan.c[i].token, plan.c[i].value);
                r = pip_action_invoke("look.set", args, reply, cap);
            }
            if (r == PIP_AR_OK) kstrcpy(reply, plan.say);
            chat_result(r, reply);
            return true;
        }
    }
    /* "run <action.name> key=value; key=value" */
    if (low[0] == 'r' && low[1] == 'u' && low[2] == 'n' && low[3] == ' ') {
        const char *p = text; while (*p == ' ') p++; p += 3; while (*p == ' ') p++;
        char name[PIP_ACT_NAME]; u32 n = 0;
        while (*p && *p != ' ' && n + 1 < sizeof name) name[n++] = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p++ ;
        name[n] = 0;
        bool dotted = false; for (u32 i = 0; name[i]; i++) if (name[i] == '.') dotted = true;
        if (dotted) {
            while (*p == ' ') p++;
            chat_result(pip_action_invoke(name, p, reply, cap), reply);
            return true;
        }
    }
    return false;
}
