/* tests/host/test_search_core.c -- Care Search: ranking across providers with
 * the real Settings index, the command registry, the decimal calculator,
 * calendar and recent-file providers, and result grouping. */
#include "pure.h"
#include "usearch.h"
#include "search_core.h"
#include "settings_index.h"
#include "cal_model.h"
#include <assert.h>

/* The real app names and categories (appdb), enough to compete for ranks. */
static const char *const APPS[][2] = {
    { "Terminal", "System" }, { "Files", "System" }, { "Settings", "System" }, { "Browser", "Internet" },
    { "Notes", "Productivity" }, { "Calculator", "Utilities" }, { "Clock", "Utilities" }, { "Calendar", "Productivity" },
    { "NetMon", "Network" }, { "Monitor", "System" }, { "Photos", "Graphics" }, { "Paint", "Graphics" },
};
static void apps_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    if (!q->text[0]) return;
    for (u32 i = 0; i < sizeof APPS / sizeof APPS[0]; i++) {
        const char *t[] = { APPS[i][0], APPS[i][1], NULL };
        i32 s = us_match_any(q->text, t);
        if (s <= 0) continue;
        us_result_t r; us_result_init(&r, US_K_APP);
        us_set(r.title, sizeof r.title, APPS[i][0]);
        us_set(r.payload, sizeof r.payload, APPS[i][0]);
        r.score = s;
        us_emit(out, &r);
    }
}
static void set_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_settings_search(q, out); }
static void cmd_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_commands_search(q, out); }
static void calc_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_calc_search(q, out); }
static void files_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_index_search(q, out); }
static cal_store_t g_st;
static cal_when_t  g_now = { 2026, 12, 5, 10, 0 };
static void cal_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_calendar_search(q, out, &g_st, &g_now); }
static const char *const RECENT[] = { "/home/user/Documents/budget.txt", "/home/user/Pictures/shot-1.bmp" };
static void recent_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; sc_recent_search(q, out, RECENT, 2); }

static int g_ran[8];
static bool g_night_on;
static void run_cmd(u32 id, void *ctx) { (void)ctx; g_ran[id]++; }
static bool night_on_avail(u32 id, void *ctx) { (void)id; (void)ctx; return !g_night_on; }
static bool night_off_avail(u32 id, void *ctx) { (void)id; (void)ctx; return g_night_on; }

static us_result_t res[US_MAX_RESULTS];

static void reg_all(void) {
    us_providers_reset();
    us_register_provider(&(us_provider_t){ "calc", US_K_CALC, 0, calc_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "apps", US_K_APP, 120, apps_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "commands", US_K_ACTION, 100, cmd_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "settings", US_K_SETTING, 40, set_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "recent", US_K_FILE, 0, recent_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "files", US_K_FILE, 0, files_search, NULL, NULL });
    us_register_provider(&(us_provider_t){ "calendar", US_K_EVENT, 30, cal_search, NULL, NULL });
}
static u32 top(const char *q) { return us_search(q, res, US_MAX_RESULTS, NULL); }
static bool calc_is(const char *e, const char *want) {
    char out[48];
    bool ok = us_calc_str(e, out, sizeof out, false);
    if (!ok || strcmp(out, want)) { printf("calc %s -> %s (%d), want %s\n", e, out, ok, want); return false; }
    return true;
}
static bool calc_rejects(const char *e) {
    char out[48];
    if (us_calc_str(e, out, sizeof out, false)) { printf("calc %s accepted: %s\n", e, out); return false; }
    return out[0] == '\0';
}

int main(void) {
    /* ---- decimal calculator ---- */
    assert(calc_is("128 * 64", "8192"));
    assert(calc_is("128*64", "8192"));
    assert(calc_is("2 + 3 * 4", "14"));
    assert(calc_is("(2 + 3) * 4", "20"));
    assert(calc_is("10 / 4", "2.5"));
    assert(calc_is("10/3", "3.333333"));
    assert(calc_is("2/3", "0.666667"));                   /* rounded */
    assert(calc_is("0.1 + 0.2", "0.3"));
    assert(calc_is("1.5 * 1.5", "2.25"));
    assert(calc_is("-5 + 2", "-3"));
    assert(calc_is("3 - 5", "-2"));
    assert(calc_is("2^10", "1024"));
    assert(calc_is("2 ^ 3 ^ 2", "512"));                  /* right associative */
    assert(calc_is("2^-2", "0.25"));
    assert(calc_is("17 % 5", "2"));
    assert(calc_is("6x7", "42"));
    assert(calc_is("= 1+1", "2"));
    assert(calc_is("1000000 * 1000000", "1000000000000"));
    assert(calc_is("-0.5 * 1", "-0.5"));
    assert(calc_is("0.0001 * 0.5", "0.00005"));
    {
        char out[48];
        assert(us_calc_str("1024 * 1024", out, sizeof out, true) && !strcmp(out, "1,048,576"));
        assert(us_calc_str("999 + 1", out, sizeof out, true) && !strcmp(out, "1,000"));
        assert(us_calc_str("100 + 1", out, sizeof out, true) && !strcmp(out, "101"));
        assert(us_calc_str("-1234.5 * 1", out, sizeof out, true) && !strcmp(out, "-1,234.5"));
    }
    /* Bad or incomplete expressions show no calc row. */
    assert(calc_rejects("42"));
    assert(calc_rejects("-5"));
    assert(calc_rejects("1 / 0"));
    assert(calc_rejects("2 +"));
    assert(calc_rejects("* 3"));
    assert(calc_rejects("(1 + 2"));
    assert(calc_rejects("1 + 2)"));
    assert(calc_rejects("display"));
    assert(calc_rejects("x"));
    assert(calc_rejects("max 2"));
    assert(calc_rejects("1..2 + 1"));
    assert(calc_rejects("1000000000 * 1000000000"));       /* beyond 1e12 */
    assert(calc_rejects("2^0.5"));
    assert(calc_rejects("2^100"));
    assert(calc_rejects("((((((((((((((((((1+1))))))))))))))))))"));   /* too deep */
    assert(calc_rejects(""));

    /* ---- commands registry ---- */
    sc_commands_reset();
    static const sc_command_t CMDS[] = {
        { "Lock", "Lock the screen", "lock screen away", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 0 },
        { "Sign out", "End this session", "sign out log out logout signout", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 1 },
        { "Restart", "Close everything and start again", "restart reboot", SC_F_CONFIRM, US_GLYPH_NONE, run_cmd, NULL, NULL, 2 },
        { "Shut down", "Turn the computer off", "shut down shutdown power off poweroff halt", SC_F_CONFIRM, US_GLYPH_NONE, run_cmd, NULL, NULL, 3 },
        { "Take a screenshot", "Saves to Pictures", "screenshot screen capture shot print", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 4 },
        { "Dark mode", "Dusk theme", "dark mode dusk theme appearance", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 5 },
        { "Turn Night light on", "Warmer colours", "night light on warm", 0, US_GLYPH_NONE, run_cmd, night_on_avail, NULL, 6 },
        { "Turn Night light off", "Normal colours", "night light off", 0, US_GLYPH_NONE, run_cmd, night_off_avail, NULL, 6 },
        { "New note", "Notes", "new note write", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 7 },
        { "Turn on Do Not Disturb", "Keep notifications quiet", "do not disturb dnd quiet silence notifications mute", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 8 },
        { "Notifications", "Open the Notification Center", "notifications notification center alerts bell messages", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 9 },
        { "QA sample notifications", "QA build only", "qa sample notifications test", 0, US_GLYPH_NONE, run_cmd, NULL, NULL, 10 },
    };
    for (u32 i = 0; i < sizeof CMDS / sizeof CMDS[0]; i++) assert(search_register_command(&CMDS[i]) == (int)i);
    assert(sc_command_count() == 12);
    assert(search_register_command(&(sc_command_t){ NULL, NULL, NULL, 0, 0, run_cmd, NULL, NULL, 0 }) == -1);
    assert(search_register_command(&(sc_command_t){ "x", NULL, NULL, 0, 0, NULL, NULL, NULL, 0 }) == -1);

    reg_all();
    us_index_reset();
    us_set_today(us_day_number(2026, 12, 5));
    us_index_begin();
    us_index_add("/home/user/Documents/display-notes.txt", "display-notes.txt", false, -1);
    us_index_add("/home/user/Documents/budget.txt", "budget.txt", false, -1);
    us_index_add("/home/user/Documents/new-ideas.txt", "new-ideas.txt", false, -1);
    us_index_end();
    cal_store_init(&g_st);
    assert(cal_add_event(&g_st, 2026, 12, 5, 14, 0, "Dentist"));
    assert(cal_add_event(&g_st, 2026, 12, 6, 9, 30, "Standup"));
    assert(cal_add_event(&g_st, 2026, 11, 20, 9, 30, "Dentist checkup"));
    assert(cal_add_event(&g_st, 2027, 1, 14, 8, 0, "Flight to Lisbon"));

    u32 n;
    /* Settings pages by name and by keyword. */
    n = top("display");   assert(n && res[0].kind == US_K_SETTING && !strcmp(res[0].title, "Display"));
    n = top("wifi");      assert(n && res[0].kind == US_K_SETTING && !strcmp(res[0].title, "Network"));
    n = top("network");   assert(n && res[0].kind == US_K_SETTING && !strcmp(res[0].title, "Network"));
    n = top("wallpaper"); assert(n && res[0].kind == US_K_SETTING && !strcmp(res[0].title, "Appearance"));
    /* "notifications": the Center (a command) and the Settings page both show. */
    n = top("notifications");
    {
        bool page = false, center = false;
        for (u32 i = 0; i < n && i < 3; i++) {
            if (res[i].kind == US_K_SETTING && !strcmp(res[i].title, "Notifications")) page = true;
            if (res[i].kind == US_K_ACTION && !strcmp(res[i].title, "Notifications")) center = true;
        }
        assert(page && center);
    }
    /* Apps still win their own names. */
    n = top("term");      assert(n && res[0].kind == US_K_APP && !strcmp(res[0].title, "Terminal"));
    n = top("calc");      assert(n && res[0].kind == US_K_APP && !strcmp(res[0].title, "Calculator"));
    n = top("settings");  assert(n && res[0].kind == US_K_APP && !strcmp(res[0].title, "Settings"));
    /* Commands. */
    n = top("lock");      assert(n && res[0].kind == US_K_ACTION && !strcmp(res[0].title, "Lock"));
    n = top("sign out");  assert(n && !strcmp(res[0].title, "Sign out"));
    n = top("log out");   assert(n && !strcmp(res[0].title, "Sign out"));
    n = top("restart");   assert(n && !strcmp(res[0].title, "Restart") && sc_command_needs_confirm(&res[0]));
    n = top("shut down"); assert(n && !strcmp(res[0].title, "Shut down") && sc_command_needs_confirm(&res[0]));
    n = top("shutdown");  assert(n && !strcmp(res[0].title, "Shut down"));
    n = top("screenshot"); assert(n && !strcmp(res[0].title, "Take a screenshot") && !sc_command_needs_confirm(&res[0]));
    n = top("dark mode"); assert(n && !strcmp(res[0].title, "Dark mode"));
    n = top("night light"); assert(n && !strcmp(res[0].title, "Turn Night light on"));
    for (u32 i = 0; i < n; i++) assert(strcmp(res[i].title, "Turn Night light off"));   /* hidden while off */
    g_night_on = true;
    n = top("night light"); assert(n && !strcmp(res[0].title, "Turn Night light off"));
    n = top("dnd");       assert(n && !strcmp(res[0].title, "Turn on Do Not Disturb"));
    n = top("do not disturb"); assert(n && !strcmp(res[0].title, "Turn on Do Not Disturb"));
    n = top("bell");      assert(n && !strcmp(res[0].title, "Notifications"));
    n = top("qa sample"); assert(n && !strcmp(res[0].title, "QA sample notifications"));
    /* Keyword lists match whole typed words only: "night" finds Display (night
     * light), not pages whose keywords merely contain n..i..g..h..t. */
    n = top("night");
    for (u32 i = 0; i < n; i++)
        if (res[i].kind == US_K_SETTING) assert(!strcmp(res[i].title, "Display"));
    /* "note" is a text-file filter in the grammar; the command still shows. */
    n = top("new note");  assert(n && !strcmp(res[0].title, "New note"));
    {
        bool file = false;
        for (u32 i = 0; i < n; i++) if (res[i].kind == US_K_FILE) file = true;
        assert(file);                                     /* "new-ideas.txt" stays too */
    }
    /* Running a command calls its callback; a reused slot is refused. */
    n = top("lock");
    assert(sc_command_run(&res[0]) && g_ran[0] == 1);
    {
        us_result_t stale = res[0];
        search_unregister_command(0);
        assert(!sc_command_run(&stale));
        assert(search_register_command(&CMDS[4]) == 0);   /* slot 0 now holds another command */
        assert(!sc_command_run(&stale) && g_ran[4] == 0);
    }
    /* Commands are distinct results (not de-duplicated into one). */
    n = top("o");                                          /* short: substring only */
    {
        u32 acts = 0;
        for (u32 i = 0; i < n; i++) if (res[i].kind == US_K_ACTION) acts++;
        assert(acts >= 3);
    }

    /* ---- calculator as the top hit, through the providers ---- */
    n = top("128 * 64");
    assert(n && res[0].kind == US_K_CALC && !strcmp(res[0].title, "8,192") && !strcmp(res[0].payload, "8192"));
    n = top("128 *");
    for (u32 i = 0; i < n; i++) assert(res[i].kind != US_K_CALC);

    /* ---- calendar ---- */
    n = top("dentist");
    assert(n && res[0].kind == US_K_EVENT && !strcmp(res[0].title, "Dentist"));    /* today's first */
    assert(!strcmp(res[0].payload, "2026-12-05"));
    assert(strstr(res[0].subtitle, "Today, 14:00"));
    {
        bool past = false;
        for (u32 i = 1; i < n; i++) if (!strcmp(res[i].title, "Dentist checkup")) past = true;
        assert(past);
    }
    n = top("tomorrow");
    {
        bool standup = false;
        for (u32 i = 0; i < n; i++) if (res[i].kind == US_K_EVENT) { assert(!strcmp(res[i].title, "Standup")); standup = true; }
        assert(standup);
    }
    {
        char w[48];
        sc_event_when(&g_st.ev[3], &g_now, w, sizeof w);       /* another year: no time */
        assert(!strcmp(w, "14 Jan 2027"));
        cal_event_t e = { 2026, 12, 9, 7, 5, false, 0, 0, false, "x" };
        sc_event_when(&e, &g_now, w, sizeof w);
        assert(!strcmp(w, "Wed 9 Dec, 07:05"));
        cal_event_t y = { 2026, 12, 4, 23, 0, false, 0, 0, false, "x" };
        sc_event_when(&y, &g_now, w, sizeof w);
        assert(!strcmp(w, "Yesterday, 23:00"));
    }

    /* ---- recent files rank above the rest of the index, no duplicates ---- */
    n = top("budget");
    assert(n && res[0].kind == US_K_FILE && !strcmp(res[0].payload, "/home/user/Documents/budget.txt"));
    assert(strstr(res[0].subtitle, "Opened recently"));
    for (u32 i = 1; i < n; i++) assert(strcmp(res[i].payload, "/home/user/Documents/budget.txt"));

    /* ---- grouping ---- */
    n = top("display");
    {
        sc_group_t g[SC_GROUP_MAX];
        u32 ng = sc_group(res, n, g, SC_GROUP_MAX);
        assert(ng >= 2);
        assert(!strcmp(g[0].label, "Top hit") && g[0].first == 0 && g[0].count == 1 && !strcmp(res[0].title, "Display"));
        u32 covered = 0;
        for (u32 k = 0; k < ng; k++) {
            assert(g[k].first == covered);
            for (u32 i = g[k].first; i < (u32)g[k].first + g[k].count; i++)
                if (k) assert(res[i].kind == g[k].kind);
            covered += g[k].count;
        }
        assert(covered == n);
        for (u32 k = 1; k < ng; k++) for (u32 j = k + 1; j < ng; j++) assert(g[k].kind != g[j].kind);
    }
    {   /* synthetic: kinds in order of best score, each keeping its order */
        us_result_t r[6];
        u8 kinds[6] = { US_K_APP, US_K_FILE, US_K_SETTING, US_K_FILE, US_K_APP, US_K_SETTING };
        for (int i = 0; i < 6; i++) { us_result_init(&r[i], kinds[i]); r[i].id = (u32)i; r[i].score = 100 - i; }
        sc_group_t g[SC_GROUP_MAX];
        u32 ng = sc_group(r, 6, g, SC_GROUP_MAX);
        assert(ng == 4);
        assert(r[0].id == 0);                                  /* Top hit: the app */
        assert(g[1].kind == US_K_FILE && g[1].count == 2 && r[1].id == 1 && r[2].id == 3);
        assert(g[2].kind == US_K_SETTING && g[2].count == 2 && r[3].id == 2 && r[4].id == 5);
        assert(g[3].kind == US_K_APP && g[3].count == 1 && r[5].id == 4);
        assert(!strcmp(g[1].label, "Files") && !strcmp(g[2].label, "Settings") && !strcmp(g[3].label, "Apps"));
        /* fewer headers than kinds: the rest folds into the last header */
        for (int i = 0; i < 6; i++) { us_result_init(&r[i], kinds[i]); r[i].score = 100 - i; }
        ng = sc_group(r, 6, g, 2);
        assert(ng == 2 && g[0].count + g[1].count == 6);
        us_result_init(&r[0], US_K_CALC);
        ng = sc_group(r, 1, g, SC_GROUP_MAX);
        assert(ng == 1 && !strcmp(g[0].label, "Answer"));
        assert(sc_group(r, 0, g, SC_GROUP_MAX) == 0);
    }

    printf("test_search_core: ok\n");
    return 0;
}
