/* tests/host/test_monstat.c -- Monitor percentages, rates, history, sorting. */
#include "pure.h"
#include "monstat.h"
#include <assert.h>

int main(void) {
    assert(ms_pct(0, 0) == 0 && ms_pct(1, 3) == 33 && ms_pct(2, 3) == 67 && ms_pct(5, 4) == 100 && ms_pct(0, 9) == 0);
    assert(ms_pct(3ull << 32, 4ull << 32) == 75);                 /* 64-bit inputs */
    assert(ms_rate(1000, 1000, 1000) == 0);
    assert(ms_rate(0, 5000, 500) == 10000);                      /* 5000 B in 0.5 s */
    assert(ms_rate(0xFFFFFF00u, 0x100u, 1000) == 512);           /* wrapped counter */
    assert(ms_rate(0, 100, 0) == 100000);                        /* dt 0 counts as 1 ms */

    char s[32];
    ms_rate_str(0, s); assert(!strcmp(s, "0 B/s"));
    ms_rate_str(1023, s); assert(!strcmp(s, "1023 B/s"));
    ms_rate_str(12595, s); assert(!strcmp(s, "12.2 KB/s"));
    ms_rate_str(1258292, s); assert(!strcmp(s, "1.2 MB/s"));
    ms_rate_str(200 * 1024, s); assert(!strcmp(s, "200 KB/s"));
    ms_uptime_str(45, s); assert(!strcmp(s, "45 s"));
    ms_uptime_str(312, s); assert(!strcmp(s, "5 min 12 s"));
    ms_uptime_str(2 * 3600 + 5 * 60 + 9, s); assert(!strcmp(s, "2 h 05 min"));
    ms_uptime_str(3 * 86400 + 4 * 3600 + 1, s); assert(!strcmp(s, "3 d 4 h"));

    ms_hist_t h; memset(&h, 0, sizeof h);
    assert(ms_hist_last(&h) == 0 && ms_hist_max(&h) == 0);
    for (u32 i = 1; i <= 5; i++) ms_hist_push(&h, i * 10);
    assert(h.n == 5 && ms_hist_at(&h, 0) == 10 && ms_hist_at(&h, 4) == 50 && ms_hist_last(&h) == 50 && ms_hist_at(&h, 5) == 0);
    for (u32 i = 0; i < 100; i++) ms_hist_push(&h, i);
    assert(h.n == MS_HIST && ms_hist_at(&h, 0) == 40 && ms_hist_last(&h) == 99 && ms_hist_max(&h) == 99);

    ms_proc_t r[5] = {
        { 3, "terminal", 50, 900, 1, false, 0 }, { 1, "GUI", 300, 4000, 2, false, 0 },
        { 7, "Browser", 50, 12000, 1, true, 0 }, { 2, "audio", 0, 64, 3, false, 0 }, { 5, "browser-fetch", 120, 0, 1, false, 0 } };
    ms_sort(r, 5, MS_SORT_CPU, true);
    assert(r[0].id == 1 && r[1].id == 5 && r[2].id == 3 && r[3].id == 7 && r[4].id == 2);   /* ties keep id order */
    ms_sort(r, 5, MS_SORT_NAME, false);
    assert(r[0].id == 2 && r[1].id == 7 && r[2].id == 5 && r[3].id == 1 && r[4].id == 3);
    ms_sort(r, 5, MS_SORT_MEM, true);
    assert(r[0].id == 7 && r[4].id == 5);
    ms_sort(r, 5, MS_SORT_ID, false);
    assert(r[0].id == 1 && r[4].id == 7);

    assert(ms_share_x10(100, 100, 50) == 0);
    assert(ms_share_x10(100, 125, 50) == 500);
    assert(ms_share_x10(0, 1, 3) == 333);
    assert(ms_share_x10(0, 99, 50) == 1000);
    assert(ms_share_x10(0, 5, 0) == 0);
    assert(ms_share_x10(0xFFFFFFF0u, 0x10u, 64) == 500);          /* wrap */
    puts("monstat OK");
    return 0;
}
