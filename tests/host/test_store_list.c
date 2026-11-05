/* tests/host/test_store_list.c -- installed-list text format and the embedded catalog bundle splitter. */
#include "pure.h"
#include "store_list.h"
#include <assert.h>

static void test_set_find_drop_roundtrip(void) {
    char buf[256]; u32 len = 0;
    len = store_list_set(buf, len, sizeof buf, "carestudio", "/system/store/carestudio.care");
    len = store_list_set(buf, len, sizeof buf, "counter", "/home/ada/Downloads/counter.care");
    assert(len == strlen("carestudio /system/store/carestudio.care\ncounter /home/ada/Downloads/counter.care\n"));
    char p[64];
    assert(store_list_find(buf, len, "counter", p, sizeof p) && !strcmp(p, "/home/ada/Downloads/counter.care"));
    assert(!store_list_find(buf, len, "count", p, sizeof p));             /* no prefix matches */
    len = store_list_set(buf, len, sizeof buf, "carestudio", "/tmp/new.care");   /* replaces, no duplicate */
    assert(store_list_find(buf, len, "carestudio", p, sizeof p) && !strcmp(p, "/tmp/new.care"));
    u32 pos = 0, n = 0; char nm[32], pa[64];
    while (store_list_next(buf, len, &pos, nm, sizeof nm, pa, sizeof pa)) n++;
    assert(n == 2);
    len = store_list_drop(buf, len, "carestudio");
    assert(len == strlen("counter /home/ada/Downloads/counter.care\n"));
    assert(store_list_drop(buf, len, "absent") == len);
}
static void test_set_rejects_bad_input_and_full_buffers(void) {
    char buf[40]; u32 len = 0;
    assert(store_list_set(buf, len, sizeof buf, "", "/x") == 0);
    assert(store_list_set(buf, len, sizeof buf, "a b", "/x") == 0);
    assert(store_list_set(buf, len, sizeof buf, "a", "/x y") == 0);
    assert(store_list_set(buf, len, sizeof buf, "a", "/x\n") == 0);
    len = store_list_set(buf, len, sizeof buf, "aaaa", "/path/one");
    u32 before = len;
    assert(store_list_set(buf, len, sizeof buf, "bbbb", "/a/very/long/path/that/does/not/fit.care") == before);
    char p[64]; assert(store_list_find(buf, len, "aaaa", p, sizeof p));   /* old entry intact */
}
static void test_parser_skips_garbage_and_handles_crlf(void) {
    const char *t = "garbage\n\nnopath \nok /a/b.care\r\n  \nlast /c.care";
    u32 pos = 0; char nm[32], pa[64];
    assert(store_list_next(t, (u32)strlen(t), &pos, nm, sizeof nm, pa, sizeof pa) && !strcmp(nm, "ok") && !strcmp(pa, "/a/b.care"));
    assert(store_list_next(t, (u32)strlen(t), &pos, nm, sizeof nm, pa, sizeof pa) && !strcmp(nm, "last") && !strcmp(pa, "/c.care"));
    assert(!store_list_next(t, (u32)strlen(t), &pos, nm, sizeof nm, pa, sizeof pa));
}
static void test_bundle_splits_packages(void) {
    const char *b =
        "CARE 1.0\nname=alpha\nversion=1\n---FILES---\nFILE a\nx\n---ENDFILE---\n---END---\n"
        "junk between\n"
        "CARE 1.0\r\nname=beta\r\n---FILES---\n---END---\r\n"
        "CARE 1.0\nname=cut-off\n";                       /* truncated: no ---END--- */
    u32 n = (u32)strlen(b), pos = 0, st, ln; char nm[32];
    assert(store_bundle_next(b, n, &pos, &st, &ln, nm, sizeof nm) && !strcmp(nm, "alpha"));
    assert(!strncmp(b + st, "CARE 1.0\nname=alpha", 19) && b[st + ln - 1] == '\n' && !strncmp(b + st + ln - 10, "---END---\n", 10));
    assert(store_bundle_next(b, n, &pos, &st, &ln, nm, sizeof nm) && !strcmp(nm, "beta"));
    assert(!store_bundle_next(b, n, &pos, &st, &ln, nm, sizeof nm));      /* truncated one is skipped */
    pos = 0; assert(!store_bundle_next("", 0, &pos, &st, &ln, nm, sizeof nm));
}
int main(void) {
    test_set_find_drop_roundtrip();
    test_set_rejects_bad_input_and_full_buffers();
    test_parser_skips_garbage_and_handles_crlf();
    test_bundle_splits_packages();
    puts("store_list: ok");
    return 0;
}
