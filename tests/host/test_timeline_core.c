/* tests/host/test_timeline_core.c -- Activity Timeline model. */
#include "pure.h"
#include "timeline_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static tl_t T, U;

int main(void) {
    tl_init(&T);
    /* privacy-first defaults: nothing is recorded until opted in */
    assert(!T.cfg.recording && !T.cfg.log_paths && T.cfg.retention_days == 7);
    assert(!tl_record(&T, 1000, TL_APP, "Notes", "opened"));
    assert(T.count == 0);

    T.cfg.recording = true;
    u32 now = tl_epoch(2026, 11, 8, 12, 0, 0);
    assert(tl_record(&T, now, TL_APP, "Notes", "Notes opened"));
    assert(!tl_record(&T, now + 10, TL_APP, "notes", "notes opened"));     /* collapsed repeat */
    assert(tl_record(&T, now + 100, TL_APP, "Notes", "Notes opened"));     /* >60 s later */
    /* file events keep only the name by default */
    assert(tl_record(&T, now + 200, TL_FILE, "CareStudio", "/home/ada/secret/plan.txt"));
    assert(!strcmp(T.ev[T.count - 1].text, "plan.txt"));
    T.cfg.log_paths = true;
    assert(tl_record(&T, now + 300, TL_FILE, "CareStudio", "/home/ada/other.txt"));
    assert(!strcmp(T.ev[T.count - 1].text, "/home/ada/other.txt"));
    assert(tl_record(&T, now + 400, TL_SYSTEM, "System", "Signed in"));
    assert(T.count == 5);

    /* pause */
    T.cfg.paused = true;
    assert(!tl_record(&T, now + 500, TL_SYSTEM, "System", "while paused"));
    T.cfg.paused = false;

    /* per-kind switch */
    T.cfg.kind_mask = TL_MASK_ALL & ~(1u << TL_SYSTEM);
    assert(!tl_record(&T, now + 600, TL_SYSTEM, "System", "no system"));
    T.cfg.kind_mask = TL_MASK_ALL;

    /* exclusions: by app (case-insensitive) and by folder prefix */
    assert(tl_add_exclusion(&T, "Terminal"));
    assert(!tl_add_exclusion(&T, "terminal"));                              /* duplicate */
    assert(tl_add_exclusion(&T, "/home/ada/private"));
    assert(!tl_record(&T, now + 700, TL_APP, "terminal", "Terminal opened"));
    assert(!tl_record(&T, now + 710, TL_FILE, "CareStudio", "/home/ada/private/a.txt"));
    assert(!tl_record(&T, now + 720, TL_FILE, "CareStudio", "/home/ada/private"));
    assert(tl_record(&T, now + 730, TL_FILE, "CareStudio", "/home/ada/privateer.txt"));  /* not under the folder */
    assert(tl_remove_exclusion(&T, 0));
    assert(T.cfg.nexcl == 1 && T.cfg.excl[0][0] == '/');
    assert(tl_record(&T, now + 800, TL_APP, "Terminal", "Terminal opened"));
    u32 before = T.count;

    /* search: newest first, all words, kind mask */
    u32 idx[TL_MAX];
    u32 n = tl_search(&T, "notes", TL_MASK_ALL, idx, TL_MAX);
    assert(n == 2 && idx[0] > idx[1]);
    assert(tl_search(&T, "OTHER txt", TL_MASK_ALL, idx, TL_MAX) == 1);
    assert(tl_search(&T, "notes plan", TL_MASK_ALL, idx, TL_MAX) == 0);
    assert(tl_search(&T, "", 1u << TL_FILE, idx, TL_MAX) == 3);
    assert(tl_search(&T, "", TL_MASK_ALL, idx, 2) == 2);

    /* persistence round trip */
    static char buf[TL_MAX * 120 + 600];
    u32 len = tl_serialize(&T, buf, sizeof buf);
    assert(len == strlen(buf));
    assert(tl_parse(&U, buf, len));
    assert(U.count == T.count && U.cfg.recording && U.cfg.log_paths && U.cfg.nexcl == 1);
    assert(!strcmp(U.ev[1].text, T.ev[1].text) && U.ev[1].ts == T.ev[1].ts && U.ev[1].kind == T.ev[1].kind);
    assert(!strcmp(U.cfg.excl[0], "/home/ada/private"));
    assert(!tl_parse(&U, "garbage", 7) && !U.cfg.recording);

    /* retention */
    T.cfg.retention_days = 1;
    u32 later = now + 2 * 86400u;
    assert(tl_prune(&T, later) == before);
    assert(T.count == 0);
    tl_record(&T, later, TL_APP, "Notes", "x");
    tl_cycle_retention(&T); assert(T.cfg.retention_days == 7);
    tl_cycle_retention(&T); assert(T.cfg.retention_days == 30);
    tl_cycle_retention(&T); assert(T.cfg.retention_days == 90);
    tl_cycle_retention(&T); assert(T.cfg.retention_days == 1);

    /* clear-all keeps settings */
    tl_clear(&T);
    assert(T.count == 0 && T.cfg.recording);

    /* bounded: oldest drop first */
    for (u32 i = 0; i < TL_MAX + 20; i++) {
        char t[16]; sprintf(t, "e%u", i);
        assert(tl_record(&T, later + i * 100, TL_SYSTEM, "System", t));
    }
    assert(T.count == TL_MAX && !strcmp(T.ev[0].text, "e20"));

    /* epoch + age */
    assert(tl_epoch(2000, 1, 1, 0, 0, 0) == 0);
    assert(tl_epoch(2000, 3, 1, 0, 0, 0) == 60u * 86400u);                  /* 2000 is a leap year */
    assert(tl_epoch(2001, 1, 1, 0, 0, 0) == 366u * 86400u);
    assert(tl_epoch(2026, 11, 8, 0, 0, 0) > tl_epoch(2026, 11, 7, 23, 59, 59));
    char a[24];
    tl_format_age(1000, 990, a, sizeof a); assert(!strcmp(a, "just now"));
    tl_format_age(1000 + 300, 1000, a, sizeof a); assert(!strcmp(a, "5 min ago"));
    tl_format_age(1000 + 7200, 1000, a, sizeof a); assert(!strcmp(a, "2 h ago"));
    tl_format_age(1000 + 3 * 86400, 1000, a, sizeof a); assert(!strcmp(a, "3 d ago"));
    puts("timeline_core ok");
    return 0;
}
