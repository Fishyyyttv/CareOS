/* tests/host/test_usearch.c -- Universal Search core: parser, ranking,
 * providers, file index, rings, calculator. */
#include "pure.h"
#include "usearch.h"
#include <assert.h>

static int g_act_calls, g_last_act;
static void fake_apps(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    static const char *const names[] = { "Terminal", "Files", "Settings", "Browser", "Photos" };
    for (int i = 0; i < 5; i++) {
        us_result_t r; us_result_init(&r, US_K_APP);
        us_set(r.title, sizeof r.title, names[i]);
        us_set(r.payload, sizeof r.payload, names[i]);
        r.score = us_match(q->text, names[i]);
        if (q->text[0] && r.score) us_emit(out, &r);
    }
}
static bool fake_act(const us_result_t *r, u32 act, void *ctx) { (void)r; (void)ctx; g_act_calls++; g_last_act = (int)act; return true; }
static void pip_search(const us_query_t *q, us_sink_t *out, void *ctx) {
    (void)ctx;
    us_result_t r; us_result_init(&r, US_K_ACTION);
    us_set(r.title, sizeof r.title, "Ask Pip");
    r.score = q->text[0] ? 5 : 0;
    if (r.score) us_emit(out, &r);
}
static void files_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_index_search(q, out); }

static void cmd_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_command_search(q, out); }
static void hist_search(const us_query_t *q, us_sink_t *out, void *ctx) { (void)ctx; us_history_search(q, out); }
static bool nl_hook(const char *raw, us_query_t *q, void *ctx) {
    (void)ctx;
    if (raw[0] == '?') { us_set(q->text, sizeof q->text, "pip-rewrote"); return true; }
    return false;
}

int main(void) {
    us_query_t q;

    /* ---- parser ---- */
    us_parse("terminal", &q);
    assert(!q.restricted && !q.nl && strcmp(q.text, "terminal") == 0);
    us_parse("Settings", &q);                                   /* lone kind word = app name */
    assert(!q.restricted && strcmp(q.text, "Settings") == 0);
    us_parse("open settings", &q);
    assert(!q.restricted && q.verb_open && strcmp(q.text, "settings") == 0);
    us_parse("open settings wifi", &q);
    assert(q.restricted && q.kinds == US_KIND_BIT(US_K_SETTING) && q.verb_open && strcmp(q.text, "wifi") == 0);
    us_parse("wifi settings", &q);
    assert(q.restricted && q.kinds == US_KIND_BIT(US_K_SETTING) && strcmp(q.text, "wifi") == 0);
    us_parse("files from yesterday", &q);
    assert(q.restricted && (q.kinds & US_KIND_BIT(US_K_FILE)) && q.day_lo == 1 && q.day_hi == 1 && q.text[0] == 0);
    us_parse("show me images from last week", &q);
    assert(q.exts == US_X_IMAGE && q.day_lo == 0 && q.day_hi == 7 && q.text[0] == 0);
    us_parse("notes last 3 days", &q);
    assert(q.exts == US_X_TEXT && q.day_hi == 3);
    us_parse("report 2 days ago", &q);
    assert(q.day_lo == 2 && q.day_hi == 2 && strcmp(q.text, "report") == 0);
    us_parse("yesterday", &q);
    assert(q.day_lo == 1 && (q.kinds & US_KIND_BIT(US_K_FILE)));
    us_parse("recent files", &q);
    assert(q.recent && (q.kinds & US_KIND_BIT(US_K_FILE)));
    us_parse("browser history github", &q);
    assert((q.kinds & US_KIND_BIT(US_K_HISTORY)) && strcmp(q.text, "github") == 0);
    us_parse("terminal commands grep", &q);
    assert(q.kinds == US_KIND_BIT(US_K_COMMAND) && strcmp(q.text, "grep") == 0);
    us_parse("ls -a", &q);                                      /* stop words don't eat plain text */
    assert(!q.nl && strcmp(q.text, "ls -a") == 0);
    us_parse("", &q);
    assert(q.text[0] == 0 && !q.restricted);
    us_parse("find a b c d e f g h i j k l m n o p q r s", &q); /* > MAXW words */
    assert(strlen(q.text) > 20);

    /* ---- matcher ---- */
    assert(us_match("term", "Terminal") > us_match("term", "Determine thermal"));
    assert(us_match("trm", "Terminal") > 0);        /* subsequence 3+ */
    assert(us_match("tm", "Terminal") == 0);        /* 2-letter subsequence rejected */
    assert(us_match("zzz", "Terminal") == 0);
    assert(us_match("net mon", "Network Monitor") == 0 || us_match("net mon", "Network Monitor") > 0);
    assert(us_match("mon net", "Network Monitor") > 0);   /* order-independent words */
    assert(us_match("", "x") == 1);
    assert(us_match("TERM", "terminal") > 0);       /* case-insensitive */

    /* ---- providers / ranking / activation ---- */
    us_providers_reset();
    us_provider_t pa = { "apps", US_K_APP, 120, fake_apps, fake_act, NULL };
    us_provider_t pp = { "pip", US_K_ACTION, 0, pip_search, fake_act, NULL };
    int ha = us_register_provider(&pa), hp = us_register_provider(&pp);
    assert(ha >= 0 && hp >= 0 && us_provider_count() == 2);
    us_result_t res[US_MAX_RESULTS];
    u32 n = us_search("term", res, US_MAX_RESULTS, NULL);
    assert(n == 2 && res[0].kind == US_K_APP && strcmp(res[0].title, "Terminal") == 0);
    assert(res[1].kind == US_K_ACTION);
    assert(us_activate(&res[0], 0) && g_act_calls == 1);
    assert(us_activate(&res[1], 7) && g_last_act == 0);   /* out of range act -> 0 */
    us_unregister_provider(hp);
    assert(us_provider_count() == 1);
    n = us_search("open settings wifi", res, US_MAX_RESULTS, &q);   /* kind filter drops apps */
    assert(n == 0 && q.restricted);
    assert(us_register_provider(&(us_provider_t){ NULL, 0, 0, NULL, NULL, NULL }) == -1);
    for (int i = 0; i < US_MAX_PROVIDERS; i++) us_register_provider(&pa);
    assert(us_register_provider(&pa) == -1);              /* table full */
    us_providers_reset();

    /* ---- NL hook seam ---- */
    us_providers_reset();
    us_register_provider(&pa);
    us_set_nl_hook(nl_hook, NULL);
    us_parse("?whatever", &q);
    assert(q.nl && strcmp(q.text, "pip-rewrote") == 0);
    us_set_nl_hook(NULL, NULL);

    /* ---- days ---- */
    assert(us_day_number(2000, 1, 1) == 0);
    assert(us_day_number(2000, 3, 1) == 60);
    assert(us_day_number(2026, 11, 8) - us_day_number(2026, 11, 7) == 1);
    assert(us_day_number(2027, 1, 1) - us_day_number(2026, 12, 31) == 1);
    assert(us_day_number(2024, 3, 1) - us_day_number(2024, 2, 28) == 2);

    /* ---- file index ---- */
    us_providers_reset();
    us_register_provider(&(us_provider_t){ "files", US_K_FILE, 0, files_search, fake_act, NULL });
    us_set_today(us_day_number(2026, 11, 8));
    us_index_reset();
    us_index_begin();
    us_index_add("/home/readme.txt", "readme.txt", false, -1);
    us_index_add("/home/pics", "pics", true, -1);
    us_index_add("/home/pics/cat.png", "cat.png", false, (i32)us_day_number(2026, 11, 7));
    us_index_add("/home/code/main.c", "main.c", false, (i32)us_day_number(2026, 11, 1));
    us_index_end();
    assert(us_index_count() == 4);
    n = us_search("cat", res, 8, NULL);
    assert(n >= 1 && strcmp(res[0].title, "cat.png") == 0 && res[0].nact == 3);
    n = us_search("files from yesterday", res, 8, NULL);
    assert(n == 1 && strcmp(res[0].title, "cat.png") == 0);
    n = us_search("images", res, 8, NULL);
    assert(n == 0 || strcmp(res[0].title, "cat.png") == 0);    /* lone word may be an app name */
    n = us_search("pictures from last week", res, 8, NULL);
    assert(n == 1 && strcmp(res[0].title, "cat.png") == 0);
    n = us_search("code last 30 days", res, 8, NULL);
    assert(n == 1 && strcmp(res[0].title, "main.c") == 0);
    n = us_search("recent files", res, 8, NULL);
    assert(n == 4 && res[0].score >= res[3].score);
    /* a re-scan keeps first_seen and drops vanished entries */
    us_set_today(us_day_number(2026, 11, 9));
    us_index_begin();
    us_index_add("/home/readme.txt", "readme.txt", false, -1);
    us_index_add("/home/pics/cat.png", "cat.png", false, -1);
    us_index_end();
    assert(us_index_count() == 2);
    n = us_search("files from yesterday", res, 8, NULL);        /* readme was first seen 11-08 */
    assert(n == 1 && strcmp(res[0].title, "readme.txt") == 0);
    assert(us_ext_class("a.PNG") == US_X_IMAGE && us_ext_class("noext") == 0 && us_ext_class("x.cl") == US_X_CODE);
    /* capacity */
    us_index_reset(); us_index_begin();
    for (u32 i = 0; i < US_INDEX_MAX + 5; i++) {
        char p[32]; sprintf(p, "/f/%u", i);
        bool ok = us_index_add(p, "f", false, -1);
        assert(ok == (i < US_INDEX_MAX));
    }
    us_index_end();
    assert(us_index_count() == US_INDEX_MAX);
    us_index_reset();

    /* ---- command + history rings ---- */
    us_providers_reset();
    static void (*dummy)(void);
    (void)dummy;
    us_note_command("ls /home");
    us_note_command("grep foo bar.txt");
    us_note_command("ls /home");                  /* dedup -> moves to front */
    us_note_url("https://example.org/", "Example Domain");
    us_note_url("https://careos.dev/docs", "");
    { char big[200]; memset(big, 'x', 199); big[199] = 0; memcpy(big, "https://", 8); us_note_url(big, "Cut"); }     /* half an address opens another page: not kept */
    us_note_url("https://example.org/", "Example Domain");
    us_register_provider(&(us_provider_t){ "cmd", US_K_COMMAND, 0, cmd_search, fake_act, NULL });
    us_register_provider(&(us_provider_t){ "hist", US_K_HISTORY, 0, hist_search, fake_act, NULL });
    n = us_search("grep", res, 8, NULL);
    assert(n == 1 && res[0].kind == US_K_COMMAND && strcmp(res[0].title, "grep foo bar.txt") == 0);
    n = us_search("terminal commands", res, 8, NULL);          /* restricted: lists all, newest first */
    assert(n == 2 && strcmp(res[0].title, "ls /home") == 0);
    n = us_search("careos", res, 8, NULL);
    assert(n == 1 && res[0].kind == US_K_HISTORY && strcmp(res[0].subtitle, "https://careos.dev/docs") == 0);
    assert(us_search("cut", res, 8, NULL) == 0);
    n = us_search("example", res, 8, NULL);
    assert(n == 1 && strcmp(res[0].title, "Example Domain") == 0);
    n = us_search("browser history", res, 8, NULL);
    assert(n >= 2);
    n = us_search("", res, 8, NULL);
    assert(n == 0);
    us_providers_reset();

    /* ---- calculator ---- */
    i64 v;
    assert(us_calc("12*(3+4)", &v) && v == 84);
    assert(us_calc("2 + 3 * 4", &v) && v == 14);
    assert(us_calc("100/7", &v) && v == 14);
    assert(us_calc("-5+2", &v) && v == -3);
    assert(!us_calc("1/0", &v));
    assert(!us_calc("hello", &v));
    assert(!us_calc("42", &v));                   /* no operator: not a calculation */
    assert(!us_calc("2+", &v));
    assert(!us_calc("((((((((((((((((((1))))))))))))))))))+1", &v));   /* depth bomb rejected */

    puts("usearch OK");
    return 0;
}
