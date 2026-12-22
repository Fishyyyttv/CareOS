/* apps/usearch.h -- Universal Search core (pure, host-tested).
 *
 * One ranked result list over many sources. The core knows nothing about the
 * GUI, the VFS or any app: sources plug in as *providers*, the deterministic
 * natural-language parser turns the raw text into a us_query_t, and the file
 * index is a mark-and-sweep table that a crawler (gui/usearch_ui.c) feeds a
 * few nodes per frame.
 *
 * ---- Writing a provider (Pip, a third-party app, a script) -----------------
 *
 *   static void my_search(const us_query_t *q, us_sink_t *out, void *ctx) {
 *       us_result_t r; us_result_init(&r, US_K_ACTION);
 *       us_set(r.title, sizeof r.title, "Summarise this page");
 *       us_set(r.subtitle, sizeof r.subtitle, "Pip");
 *       r.score = us_match(q->text, r.title);        // 0 = no match
 *       r.nact = 1; r.act[0] = "Run";
 *       if (r.score) us_emit(out, &r);
 *   }
 *   static bool my_act(const us_result_t *r, u32 act, void *ctx) {...; return true;}
 *   us_provider_t p = { "pip", US_K_ACTION, 0, my_search, my_act, NULL };
 *   int h = us_register_provider(&p);                // us_unregister_provider(h)
 *
 * activate() returning true closes the overlay. Providers must be quick
 * (they run on every keystroke on the GUI thread): precompute, do not block.
 *
 * ---- Natural-language seam for Pip -----------------------------------------
 * us_parse() is deterministic. After it runs, the optional hook installed
 * with us_set_nl_hook() may rewrite the us_query_t (kind mask, day range,
 * extension filter, text) -- that is where an LLM-backed Pip plugs in. The
 * hook returns true if it handled the query; the core never needs to know
 * how.
 */
#ifndef CAREOS_USEARCH_H
#define CAREOS_USEARCH_H
#include "pure.h"

#define US_LINUX 0x10000u           /* us_result_t.id of a Linux program: this + its number (gui/wl/wl_apps.h) */

/* Result kinds. Also bit positions in us_query_t.kinds. */
enum {
    US_K_APP = 0, US_K_FILE, US_K_SETTING, US_K_COMMAND, US_K_HISTORY,
    US_K_ACTION, US_K_WEB, US_K_CALC, US_K_EVENT, US_K_COUNT
};
#define US_GLYPH_NONE   0xFFu       /* us_result_t.glyph: draw the kind's glyph */
#define US_KIND_BIT(k)  (1u << (k))
#define US_KIND_ALL     ((1u << US_K_COUNT) - 1u)

/* File type filters (us_query_t.exts). */
enum { US_X_IMAGE = 1, US_X_TEXT = 2, US_X_CODE = 4, US_X_DOC = 8 };

#define US_MAX_ACTS      3
#define US_MAX_RESULTS   24
#define US_QUERY_MAX     96
#define US_TITLE_MAX     64
#define US_SUB_MAX       96
#define US_PAYLOAD_MAX   128
#define US_MAX_PROVIDERS 16
#define US_DAY_ANY       (-1)

typedef struct {
    char raw[US_QUERY_MAX];     /* exactly what was typed                      */
    char text[US_QUERY_MAX];    /* what is left to match after the grammar     */
    u32  kinds;                 /* which kinds to show (US_KIND_ALL = no hint) */
    bool restricted;            /* kinds came from an explicit word            */
    bool verb_open;             /* "open ..." / "launch ..."                   */
    i32  day_lo, day_hi;        /* age in days, inclusive; US_DAY_ANY if unset */
    u32  exts;                  /* US_X_* mask, 0 = any                        */
    bool recent;                /* "recent": sort files by recency             */
    bool nl;                    /* the grammar (or the hook) changed the query */
} us_query_t;

typedef struct {
    u8   kind;                  /* US_K_*                                      */
    u8   provider;              /* filled by the core on emit                  */
    u8   nact;                  /* 1..US_MAX_ACTS                              */
    u8   glyph;                 /* a UI_GLYPH_* for the row, or US_GLYPH_NONE  */
    const char *act[US_MAX_ACTS];   /* static labels: "Open", "Reveal", "Copy" */
    i32  score;                 /* match score from us_match(); 0 = reject     */
    u32  id;                    /* provider-private handle                     */
    char title[US_TITLE_MAX];
    char subtitle[US_SUB_MAX];
    char payload[US_PAYLOAD_MAX];   /* provider-private (path, url, command)   */
} us_result_t;

typedef struct us_sink us_sink_t;
void us_set(char *dst, u32 cap, const char *src);   /* bounded copy */
void us_result_init(us_result_t *r, u8 kind);
void us_emit(us_sink_t *sink, const us_result_t *r);   /* de-dups, ranks */

typedef struct {
    const char *name;                       /* "apps", "files", "pip", ...     */
    u8          kind;                       /* default kind for ranking        */
    i32         boost;                      /* added to every score (-50..100) */
    void (*search)(const us_query_t *q, us_sink_t *out, void *ctx);
    bool (*activate)(const us_result_t *r, u32 act, void *ctx);
    void *ctx;
} us_provider_t;

/* Returns a handle >= 0, or -1 when the table is full / args are bad. */
int  us_register_provider(const us_provider_t *p);
void us_unregister_provider(int handle);
u32  us_provider_count(void);
void us_providers_reset(void);              /* tests */

/* Optional natural-language hook (see header comment). */
typedef bool (*us_nl_hook_t)(const char *raw, us_query_t *q, void *ctx);
void us_set_nl_hook(us_nl_hook_t hook, void *ctx);

/* Calendar day number (days since 2000-01-01, UTC civil). The platform layer
 * sets "today" once per search; everything else is relative to it. */
u32  us_day_number(u32 year, u32 month, u32 day);
void us_set_today(u32 day_number);
u32  us_today(void);

/* Deterministic grammar. Never fails; an unparseable query is just text. */
void us_parse(const char *raw, us_query_t *q);

/* Fuzzy score of pattern (already lower-case words ok) against target;
 * 0 = no match, higher is better. Empty pattern scores 1. */
i32  us_match(const char *pattern, const char *target);
/* Best of us_match over several targets (NULL-terminated list). */
i32  us_match_any(const char *pattern, const char *const *targets);

/* Run every provider, rank, and return the list. Safe to call per keystroke. */
u32  us_search(const char *raw, us_result_t *out, u32 max, us_query_t *parsed);
bool us_activate(const us_result_t *r, u32 act);   /* routes to its provider */

/* ---- File index ------------------------------------------------------------
 * A pass: us_index_begin(); us_index_add() for each node seen;
 * us_index_end() drops entries the pass did not see. first_seen survives
 * across passes, which is what "files from yesterday" is measured against
 * (the VFS has no mtime today; when it grows one, pass it as `day`). */
#define US_INDEX_MAX 1536
#define US_NAME_MAX  48
#define US_PATH_MAX  112
void us_index_reset(void);
void us_index_begin(void);
bool us_index_add(const char *path, const char *name, bool is_dir, i32 day);
void us_index_end(void);
u32  us_index_count(void);
/* Query the index with a parsed query (name match, ext + age filters).
 * Emits results of kind US_K_FILE via sink; payload = path, id = index slot. */
void us_index_search(const us_query_t *q, us_sink_t *out);
u32  us_ext_class(const char *name);        /* US_X_* of a file name, 0 if none */

/* ---- Rings: terminal commands and browser history ------------------------- */
void us_note_command(const char *line);
void us_note_url(const char *url, const char *title);
void us_command_search(const us_query_t *q, us_sink_t *out);
void us_history_search(const us_query_t *q, us_sink_t *out);

/* Tiny integer calculator for "12*(3+4)" style queries: true + *out on success. */
bool us_calc(const char *expr, i64 *out);

/* Decimal calculator for the search box: + - * x / % ^ and parentheses over
 * numbers with up to 6 decimals (fixed point, no floats: this file is built
 * with kernel flags). The answer is written to out ("8192", "3.333333",
 * "-0.5"); group adds thousands separators ("8,192"). False (and out empty)
 * for anything that is not a complete expression with at least one operator,
 * for division by zero, and for results beyond +-1e12. */
bool us_calc_str(const char *expr, char *out, u32 cap, bool group);

#endif
