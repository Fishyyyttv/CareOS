/* apps/search_core.h -- Care Search: the pure providers, the command registry
 * and result grouping (host-tested in tests/host/test_search_core.c).
 *
 * The ranking core is apps/usearch.c. This layer adds what Home's search box
 * shows on top of it:
 *
 *   commands  a registry of named actions ("Lock", "Restart", "Dark mode",
 *             "New note"). The shell registers the system ones; any app can
 *             add its own with search_register_command(). A command may ask
 *             first (SC_F_CONFIRM) and may be hidden while it does not apply
 *             (available() returns false, e.g. "Night light off" while off).
 *   settings  Settings pages from apps/settings_index.c
 *   calc      "128 * 64" answered as the top row (us_calc_str)
 *   calendar  events from the calendar store, upcoming first
 *   recent    files the user opened lately, ranked above the rest of the disk
 *   grouping  the ranked list reordered under headers: Top hit, then each
 *             kind in the order of its best result
 *
 * ---- Registering content from an app ----------------------------------------
 * Commands (no search code needed):
 *
 *   static void say_hi(u32 id, void *ctx) { notify_push("Hi", "", 0); }
 *   static const sc_command_t HI = { "Say hello", "Greeter", "hello greet wave",
 *                                    0, US_GLYPH_NONE, say_hi, NULL, NULL, 0 };
 *   int h = search_register_command(&HI);         // search_unregister_command(h)
 *
 * Content (files, records, anything ranked): a provider, see apps/usearch.h:
 *
 *   int h = search_register_provider(&(us_provider_t){ "mail", US_K_ACTION, 0,
 *                                                      my_search, my_activate, NULL });
 */
#ifndef CAREOS_SEARCH_CORE_H
#define CAREOS_SEARCH_CORE_H
#include "pure.h"
#include "usearch.h"
#include "cal_model.h"

/* The provider API under its Care Search name. */
#define search_register_provider   us_register_provider
#define search_unregister_provider us_unregister_provider

/* ---- commands ------------------------------------------------------------------ */
enum { SC_F_CONFIRM = 1u };          /* destructive: the shell asks before running */
#define SC_CMD_MAX 40

typedef struct {
    const char *title;               /* "Restart"                                  */
    const char *subtitle;            /* "Close everything and start again"          */
    const char *keywords;            /* "reboot restart power", matched like a title */
    u32         flags;               /* SC_F_*                                      */
    u8          glyph;               /* UI_GLYPH_* or US_GLYPH_NONE                 */
    void      (*run)(u32 id, void *ctx);
    bool      (*available)(u32 id, void *ctx);   /* NULL = always offered           */
    void       *ctx;
    u32         id;                  /* passed back to run/available               */
} sc_command_t;

int  search_register_command(const sc_command_t *c);  /* handle >= 0, -1 if full/bad */
void search_unregister_command(int handle);
void sc_commands_reset(void);                          /* tests */
u32  sc_command_count(void);
const sc_command_t *sc_command_get(int handle);
/* Emits US_K_ACTION rows; r.id = handle, r.payload = "cmd:<handle>". Empty text: none. */
void sc_commands_search(const us_query_t *q, us_sink_t *out);
bool sc_command_needs_confirm(const us_result_t *r);
bool sc_command_run(const us_result_t *r);             /* calls run(); false if gone */

/* ---- built-in pure providers ------------------------------------------------------ */
void sc_settings_search(const us_query_t *q, us_sink_t *out);   /* r.id = SET_* */
void sc_calc_search(const us_query_t *q, us_sink_t *out);       /* title "8,192", payload "8192" */

/* Calendar events matching the text (or every event of the day for "today",
 * "tomorrow", "agenda", "events"). Upcoming events rank above past ones.
 * r.id = event index, r.payload = "YYYY-MM-DD". now: the local date and time. */
void sc_calendar_search(const us_query_t *q, us_sink_t *out, const cal_store_t *st, const cal_when_t *now);
/* "Today, 14:00", "Tomorrow, 09:30", "Mon 7 Dec, 14:00", "7 Dec 2025" */
void sc_event_when(const cal_event_t *e, const cal_when_t *now, char *out, u32 cap);

/* Recently opened files (newest first): ranked well above the rest of the
 * file index; the same path from the index is de-duplicated by the core. */
void sc_recent_search(const us_query_t *q, us_sink_t *out, const char *const *paths, u32 n);

/* ---- grouping ---------------------------------------------------------------------- */
typedef struct { u8 first, count, kind; const char *label; } sc_group_t;
#define SC_GROUP_MAX (US_K_COUNT + 1)
/* Reorders res[0..n) in place: res[0] stays first as "Top hit" (or "Answer"
 * for a calculation), then every other result under its kind, the kinds in
 * the order of their best result, each kind keeping its rank order. Returns
 * the number of groups written to g. */
u32 sc_group(us_result_t *res, u32 n, sc_group_t *g, u32 maxg);
const char *sc_kind_label(u8 kind);                    /* "Apps", "Settings", ... */

#endif
