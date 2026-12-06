/* Host test for gui/prefs_codec.c: round trip, and every way a file on disk
 * can be damaged falls back to defaults instead of a half-applied mix. */
#include "pure.h"
#include "prefs_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define NACC 6

static bool is_defaults(const uprefs_t *p) {
    uprefs_t d; uprefs_defaults(&d);
    return !memcmp(p, &d, sizeof d);
}

static void sample(uprefs_t *p) {
    uprefs_defaults(p);
    p->accent = 3; p->theme_mode = 1; p->contrast = 1; p->text_pct = 130;
    p->big_pointer = 1; p->reduce_transparency = 1;
}

static void test_round_trip(void) {
    uprefs_t a, b; sample(&a);
    char buf[UPREFS_MAX];
    u32 n = uprefs_serialize(&a, buf, sizeof buf);
    assert(n > 0 && n < sizeof buf && buf[n] == 0);
    assert(!strncmp(buf, "careos-prefs 1\n", 15));
    assert(uprefs_parse(buf, n, NACC, &b) == UP_OK);
    assert(!memcmp(&a, &b, sizeof a));
    /* defaults round-trip too */
    uprefs_defaults(&a);
    n = uprefs_serialize(&a, buf, sizeof buf);
    assert(uprefs_parse(buf, n, NACC, &b) == UP_OK && is_defaults(&b));
}

static void test_missing_and_empty(void) {
    uprefs_t p; sample(&p);
    assert(uprefs_parse(NULL, 0, NACC, &p) == UP_EMPTY && is_defaults(&p));
    sample(&p);
    assert(uprefs_parse("", 0, NACC, &p) == UP_EMPTY && is_defaults(&p));
}

static void test_bad_header(void) {
    uprefs_t p;
    const char *s = "careos-shell 1\naccent=2\n";
    assert(uprefs_parse(s, (u32)strlen(s), NACC, &p) == UP_BAD_HEADER && is_defaults(&p));
    const char *v2 = "careos-prefs 2\naccent=2\nsum=00000000\n";
    assert(uprefs_parse(v2, (u32)strlen(v2), NACC, &p) == UP_BAD_HEADER);
    assert(uprefs_parse("care", 4, NACC, &p) == UP_BAD_HEADER);
}

/* A crash part-way through an in-place write: every prefix must be refused. */
static void test_every_truncation_rejected(void) {
    uprefs_t a, p; sample(&a);
    char buf[UPREFS_MAX];
    u32 n = uprefs_serialize(&a, buf, sizeof buf);
    for (u32 cut = 1; cut < n - 1; cut++) {    /* n - 1: only the final newline lost still holds every value */
        uprefs_status_t st = uprefs_parse(buf, cut, NACC, &p);
        assert(st != UP_OK);
        assert(is_defaults(&p));
    }
}

/* Any single flipped byte (bit rot, a stray edit) is refused. */
static void test_every_byte_flip_rejected(void) {
    uprefs_t a, p; sample(&a);
    char buf[UPREFS_MAX], t[UPREFS_MAX];
    u32 n = uprefs_serialize(&a, buf, sizeof buf);
    for (u32 i = 0; i < n; i++) {
        memcpy(t, buf, n);
        t[i] ^= 0x01;
        assert(uprefs_parse(t, n, NACC, &p) != UP_OK);
        assert(is_defaults(&p));
    }
}

static void test_trailing_garbage_and_zeros(void) {
    uprefs_t a, p; sample(&a);
    char buf[UPREFS_MAX];
    u32 n = uprefs_serialize(&a, buf, sizeof buf);
    buf[n] = 'x';
    assert(uprefs_parse(buf, n + 1, NACC, &p) == UP_BAD_SUM);
    memset(buf + n, 0, 16);                      /* a block of zeros after a torn write */
    assert(uprefs_parse(buf, n + 16, NACC, &p) == UP_BAD_SUM);
    char z[64]; memset(z, 0, sizeof z);
    assert(uprefs_parse(z, sizeof z, NACC, &p) == UP_BAD_HEADER);
}

/* A hand-written file with a correct sum: unknown keys skipped, values clamped. */
static void test_clamp_and_unknown_keys(void) {
    char body[256];
    strcpy(body, "careos-prefs 1\naccent=99\ntheme=7\ncontrast=5\ntext=125\nfuture=1\npointer=2\nnoequals\ntext=abc\n");
    u32 bl = (u32)strlen(body);
    char line[24]; sprintf(line, "sum=%08x\n", uprefs_hash(body, bl));
    strcat(body, line);
    uprefs_t p;
    assert(uprefs_parse(body, (u32)strlen(body), NACC, &p) == UP_OK);
    assert(p.accent == 0);                       /* out of range -> default */
    assert(p.theme_mode == 0);
    assert(p.contrast == 1 && p.big_pointer == 1);
    assert(p.text_pct == 115);                   /* 125 snaps down to 115; "abc" ignored */
}

static void test_small_buffer(void) {
    uprefs_t a; sample(&a);
    char buf[40];
    assert(uprefs_serialize(&a, buf, sizeof buf) == 0);
}

int main(void) {
    test_round_trip();
    test_missing_and_empty();
    test_bad_header();
    test_every_truncation_rejected();
    test_every_byte_flip_rejected();
    test_trailing_garbage_and_zeros();
    test_clamp_and_unknown_keys();
    test_small_buffer();
    puts("prefs_codec ok");
    return 0;
}
