/* Host test for kernel/trust_codec.c: update history and panic note records. */
#include "pure.h"
#include "trust_codec.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static tstamp_t ts(u16 y, u8 mo, u8 d, u8 h, u8 mi) { tstamp_t t = { y, mo, d, h, mi }; return t; }

static void test_history(void) {
    upd_hist_t h; upd_init(&h);
    assert(upd_record_boot(&h, "0.10.0", "Dec  5 2026 10:00:00", ts(2026, 12, 5, 10, 5)));
    assert(!upd_record_boot(&h, "0.10.0", "Dec  5 2026 10:00:00", ts(2026, 12, 5, 11, 0)));
    assert(h.count == 1 && h.e[0].boots == 2);
    assert(h.e[0].first.hour == 10 && h.e[0].last.hour == 11);
    /* same version, new build = a new ISO */
    assert(upd_record_boot(&h, "0.10.0", "Dec  6 2026 09:00:00", ts(2026, 12, 6, 9, 30)));
    assert(h.count == 2 && h.e[1].boots == 1);
    /* going back to the old ISO is recorded as a new start of it, newest last */
    assert(upd_record_boot(&h, "0.10.0", "Dec  5 2026 10:00:00", ts(2026, 12, 7, 8, 0)));
    assert(h.count == 3);

    u8 sec[TRUST_SECTOR];
    assert(upd_encode(&h, sec));
    upd_hist_t g;
    assert(upd_decode(sec, &g) && g.count == 3 && !memcmp(&g, &h, sizeof h));

    /* damage: any flipped byte in the header or payload is refused */
    for (u32 i = 0; i < 16 + sizeof h; i += 7) {
        u8 t[TRUST_SECTOR]; memcpy(t, sec, sizeof t); t[i] ^= 0x40;
        assert(!upd_decode(t, &g) && g.count == 0);
    }
    u8 z[TRUST_SECTOR]; memset(z, 0, sizeof z);
    assert(!upd_decode(z, &g) && g.count == 0);

    /* capacity: the oldest drop off */
    upd_init(&h);
    char b[24];
    for (int i = 0; i < UPD_MAX + 4; i++) {
        sprintf(b, "build %d", i);
        assert(upd_record_boot(&h, "0.10.0", b, ts(2026, 12, (u8)(1 + i % 28), 0, 0)));
    }
    assert(h.count == UPD_MAX);
    assert(!strcmp(h.e[0].build, "build 4") && !strcmp(h.e[UPD_MAX - 1].build, "build 11"));

    /* over-long strings are cut and terminated */
    upd_init(&h);
    upd_record_boot(&h, "0.10.0-a-very-long-version-name", "x", ts(2026, 1, 1, 0, 0));
    assert(strlen(h.e[0].version) == sizeof h.e[0].version - 1);
}

static void test_panic(void) {
    panic_note_t p; memset(&p, 0, sizeof p);
    p.code = 0x10E; p.vector = 14; p.rip = 0xffffffff80123456ull; p.cr2 = 0x10;
    p.when = ts(2026, 12, 5, 17, 40);
    trust_strcpy(p.task, sizeof p.task, "gui");
    trust_strcpy(p.msg, sizeof p.msg, "Page Fault");
    trust_strcpy(p.version, sizeof p.version, "0.10.0");
    u8 sec[TRUST_SECTOR];
    assert(panic_encode(&p, sec));
    panic_note_t q;
    assert(panic_decode(sec, &q) && !memcmp(&p, &q, sizeof p));
    assert(!q.shown);
    q.shown = 1;
    assert(panic_encode(&q, sec));
    assert(panic_decode(sec, &p) && p.shown == 1);
    sec[40] ^= 1;
    assert(!panic_decode(sec, &p) && p.code == 0 && p.task[0] == 0);
    /* an update-history sector is not a panic note */
    upd_hist_t h; upd_init(&h); upd_encode(&h, sec);
    assert(!panic_decode(sec, &p));
}

int main(void) {
    test_history();
    test_panic();
    puts("trust_codec ok");
    return 0;
}
