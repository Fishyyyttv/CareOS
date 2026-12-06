/* Host test for apps/draft_codec.c. */
#include "pure.h"
#include "draft_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char paths[DRAFT_DOCS_MAX][DRAFT_PATH_MAX];

static void test_round_trip(void) {
    const char *t1 = "line one\nsum=deadbeef\ndoc 3 x\n";   /* text that looks like syntax */
    const char t2[] = { 'a', 0, 'b', '\n' };                  /* NUL inside the text */
    draft_doc_t d[3] = {
        { "/home/user/Notes/Ideas.md", t1, (u32)strlen(t1) },
        { "", t2, sizeof t2 },
        { "/home/user/empty.cl", "", 0 },
    };
    char buf[1024];
    u32 n = draft_encode(d, 3, buf, sizeof buf);
    assert(n == draft_size(d, 3));
    draft_doc_t o[DRAFT_DOCS_MAX];
    assert(draft_decode(buf, n, o, DRAFT_DOCS_MAX, paths) == 3);
    for (int i = 0; i < 3; i++) {
        assert(!strcmp(o[i].path, d[i].path));
        assert(o[i].len == d[i].len && !memcmp(o[i].text, d[i].text, d[i].len));
    }
    /* zero documents is a valid (empty) draft */
    n = draft_encode(d, 0, buf, sizeof buf);
    assert(draft_decode(buf, n, o, DRAFT_DOCS_MAX, paths) == 0);
}

static void test_damage(void) {
    draft_doc_t d[1] = { { "/home/user/a.md", "hello world", 11 } };
    char buf[256], t[256];
    u32 n = draft_encode(d, 1, buf, sizeof buf);
    draft_doc_t o[DRAFT_DOCS_MAX];
    for (u32 cut = 0; cut < n; cut++) assert(draft_decode(buf, cut, o, DRAFT_DOCS_MAX, paths) < 0);
    for (u32 i = 0; i < n; i++) {
        memcpy(t, buf, n); t[i] ^= 0x20;
        assert(draft_decode(t, n, o, DRAFT_DOCS_MAX, paths) < 0);
    }
    memcpy(t, buf, n); t[n] = 'x';
    assert(draft_decode(t, n + 1, o, DRAFT_DOCS_MAX, paths) < 0);
    assert(draft_decode(NULL, 0, o, DRAFT_DOCS_MAX, paths) < 0);
}

static void test_limits(void) {
    char big[300]; memset(big, 'p', sizeof big - 1); big[sizeof big - 1] = 0;
    draft_doc_t d[1] = { { big, "x", 1 } };
    char buf[1024];
    assert(draft_encode(d, 1, buf, sizeof buf) == 0);          /* path too long */
    draft_doc_t nl[1] = { { "a\nb", "x", 1 } };
    assert(draft_encode(nl, 1, buf, sizeof buf) == 0);         /* newline in a path */
    draft_doc_t ok[1] = { { "/a", "0123456789", 10 } };
    assert(draft_encode(ok, 1, buf, 20) == 0);                 /* buffer too small */
    draft_doc_t five[5];
    for (int i = 0; i < 5; i++) { five[i].path = "/a"; five[i].text = "x"; five[i].len = 1; }
    assert(draft_encode(five, 5, buf, sizeof buf) == 0);
    /* decode respects max */
    u32 n = draft_encode(five, 3, buf, sizeof buf);
    draft_doc_t o[2];
    assert(draft_decode(buf, n, o, 2, paths) < 0);
}

int main(void) {
    test_round_trip();
    test_damage();
    test_limits();
    puts("draft_codec ok");
    return 0;
}
