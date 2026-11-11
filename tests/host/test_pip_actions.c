/* tests/host/test_pip_actions.c -- Pip action registry, permission gate, confirmation, audit. */
#include "pure.h"
#include "pip_actions.h"
#include "pip_diag.h"
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static int g_ran; static char g_last_args[200];
static bool act_ok(const char *a, char *o, u32 cap) { g_ran++; snprintf(g_last_args, sizeof g_last_args, "%s", a); snprintf(o, cap, "done"); return true; }
static bool act_fail(const char *a, char *o, u32 cap) { (void)a; snprintf(o, cap, "nope"); return false; }
static u32 g_t;
static u32 now(void) { return g_t += 10; }
static char g_sink[2048];
static void sink(const char *l) { strncat(g_sink, l, sizeof g_sink - strlen(g_sink) - 1); }

int main(void) {
    char out[300];
    pip_actions_init(now, sink);
    pip_actions_reset();

    /* registration */
    CHECK(pip_register_action("notes.create", "Create a note", "title:str!,text:str", PIP_PERM_WRITE_FILES, false, act_ok));
    CHECK(pip_register_action("sys.time", "Tell the time", "", PIP_PERM_READ_SYSTEM, false, act_ok));
    CHECK(pip_register_action("sys.fail", "Always fails", "", PIP_PERM_READ_SYSTEM, false, act_fail));
    CHECK(pip_register_action("os.shutdown", "Power off", "", PIP_PERM_POWER, false, act_ok));
    CHECK(pip_register_action("app.noisy", "Asks first", "", PIP_PERM_OPEN_APPS, true, act_ok));
    CHECK(!pip_register_action("notes.create", "dup", "", 0, false, act_ok));      /* duplicate */
    CHECK(!pip_register_action("Bad Name", "x", "", 0, false, act_ok));            /* bad name */
    CHECK(!pip_register_action("x.y", "x", "", 0, false, NULL));
    CHECK(pip_action_count() == 5);

    /* plain read action runs immediately */
    g_ran = 0;
    CHECK(pip_action_invoke("sys.time", "", out, sizeof out) == PIP_AR_OK);
    CHECK(g_ran == 1 && !strcmp(out, "done"));

    /* unknown */
    CHECK(pip_action_invoke("nope.nothing", "", out, sizeof out) == PIP_AR_UNKNOWN);
    CHECK(g_ran == 1);

    /* a failing action is reported and audited as failed */
    CHECK(pip_action_invoke("sys.fail", "", out, sizeof out) == PIP_AR_FAILED);

    /* never-grantable permission is denied even if the mask tries to include it */
    pip_set_grants(0xffffffffu);
    CHECK((pip_grants() & PIP_PERM_NEVER) == 0);
    CHECK(pip_action_invoke("os.shutdown", "", out, sizeof out) == PIP_AR_DENIED);
    CHECK(g_ran == 1);
    pip_set_grants(PIP_PERM_DEFAULT);

    /* bad args are rejected before anything runs */
    CHECK(pip_action_invoke("notes.create", "text=hi", out, sizeof out) == PIP_AR_BADARGS);
    CHECK(strstr(out, "title"));
    CHECK(g_ran == 1);

    /* consequential: held for confirmation, nothing ran yet */
    CHECK(pip_action_invoke("notes.create", "title=Milk; text=eggs and milk", out, sizeof out) == PIP_AR_NEEDS_CONFIRM);
    CHECK(g_ran == 1 && strstr(out, "Say yes"));
    char pn[40]; CHECK(pip_action_pending(pn, sizeof pn) && !strcmp(pn, "notes.create"));
    /* another invoke while a question is open is refused */
    CHECK(pip_action_invoke("sys.time", "", out, sizeof out) == PIP_AR_BUSY);
    CHECK(pip_action_confirm(false, out, sizeof out) == PIP_AR_DECLINED);
    CHECK(g_ran == 1 && !pip_action_pending(NULL, 0));
    /* confirm for real */
    CHECK(pip_action_invoke("notes.create", "title=Milk; text=eggs and milk", out, sizeof out) == PIP_AR_NEEDS_CONFIRM);
    CHECK(pip_action_confirm(true, out, sizeof out) == PIP_AR_OK);
    CHECK(g_ran == 2 && strstr(g_last_args, "title=Milk"));
    CHECK(pip_action_confirm(true, out, sizeof out) == PIP_AR_UNKNOWN);          /* nothing pending */

    /* forced-confirm flag */
    CHECK(pip_action_invoke("app.noisy", "", out, sizeof out) == PIP_AR_NEEDS_CONFIRM);
    pip_action_cancel_pending();

    /* grants withdrawn between question and answer */
    CHECK(pip_action_invoke("notes.create", "title=A", out, sizeof out) == PIP_AR_NEEDS_CONFIRM);
    pip_set_grants(PIP_PERM_READ_SYSTEM);
    CHECK(pip_action_confirm(true, out, sizeof out) == PIP_AR_DENIED);
    CHECK(g_ran == 2);
    /* and a missing grant refuses up front */
    CHECK(pip_action_invoke("notes.create", "title=A", out, sizeof out) == PIP_AR_DENIED);
    pip_set_grants(PIP_PERM_DEFAULT);

    /* arg parsing */
    char v[40];
    CHECK(pip_arg_get("title=Hello World ; text=x=y", "title", v, sizeof v) && !strcmp(v, "Hello World"));
    CHECK(pip_arg_get("title=Hello World ; text=x=y", "text", v, sizeof v) && !strcmp(v, "x=y"));
    CHECK(!pip_arg_get("title=a", "text", v, sizeof v));
    CHECK(!pip_arg_get("titles=a", "title", v, sizeof v));

    /* audit log: every outcome recorded, in order, and mirrored to the sink */
    CHECK(pip_audit_count() > 10);
    CHECK(strstr(g_sink, "os.shutdown") && strstr(g_sink, "denied"));
    CHECK(strstr(g_sink, "notes.create") && strstr(g_sink, "declined"));
    CHECK(strstr(g_sink, "asked"));
    CHECK(pip_audit_at(0)->seq < pip_audit_at(1)->seq);
    char fmt[600]; pip_audit_format(fmt, sizeof fmt, 3);
    CHECK(strchr(fmt, '\n'));

    /* ring wraps without losing order */
    for (int i = 0; i < 120; i++) pip_action_invoke("sys.time", "", out, sizeof out);
    CHECK(pip_audit_count() == PIP_AUDIT_MAX);
    CHECK(pip_audit_at(PIP_AUDIT_MAX - 1)->seq > pip_audit_at(0)->seq);

    /* describe */
    char d[800]; pip_actions_describe(d, sizeof d);
    CHECK(strstr(d, "notes.create") && strstr(d, "asks first") && strstr(d, "not permitted"));
    CHECK(pip_unregister_action("sys.time") && !pip_action_find("sys.time"));

    /* ---- crash diagnosis ---- */
    pip_crash_t c;
    pip_diag_parse("process: browser\nsignal: page fault\naddress: 0x0000000000000018\nrip: 0xffffffff80123456\n#0 net_parse+0x44\n#1 main\n", &c);
    CHECK(!strcmp(c.proc, "browser") && c.kind == PD_NULL_DEREF && c.nframes == 2 && !strcmp(c.frame, "net_parse+0x44"));
    char ex[500]; pip_diag_explain(&c, ex, sizeof ex);
    CHECK(strstr(ex, "null") && strstr(ex, "browser"));
    pip_diag_parse("App: Editor\nReason: Page Fault\nCR2: 0xdeadbeef\n", &c);
    CHECK(c.kind == PD_BAD_POINTER);
    pip_diag_parse("name: notes\nreason: out of memory in heap alloc\n", &c);
    CHECK(c.kind == PD_OOM);
    pip_diag_parse("name: x\nreason: Stack Overflow (guard page)\n", &c);
    CHECK(c.kind == PD_STACK_OVERFLOW);
    pip_diag_parse("name: x\nreason: divide error\n", &c);
    CHECK(c.kind == PD_DIV_ZERO);
    pip_diag_parse("", &c);
    CHECK(c.kind == PD_UNKNOWN);
    pip_diag_parse(NULL, &c);
    CHECK(c.kind == PD_UNKNOWN);
    char pr[40], st[40];
    CHECK(pip_diag_name_split("browser-20261108T1432.txt", pr, sizeof pr, st, sizeof st) && !strcmp(pr, "browser") && !strcmp(st, "20261108T1432"));
    CHECK(pip_diag_name_split("care-files-2026.txt", pr, sizeof pr, st, sizeof st) && !strcmp(pr, "care-files"));
    CHECK(!pip_diag_name_split("readme.txt", pr, sizeof pr, st, sizeof st));
    CHECK(!pip_diag_name_split("browser-1.log", pr, sizeof pr, st, sizeof st));
    CHECK(pip_diag_proc_matches("careos-browser", "browser") && !pip_diag_proc_matches("notes", "browser"));
    CHECK(pip_diag_newer("20261108T1432", "20261107T2359") && !pip_diag_newer("a", "a"));

    printf("pip_actions: ok\n");
    return 0;
}
