/* tests/host/test_notif_prefs.c -- Notification Center policy: Do Not
 * Disturb, per-app mute, ~/.shell lines, routing and grouping. */
#include "pure.h"
#include "notif_prefs.h"
#include <assert.h>

static bool parse_all(notif_prefs_t *p, const char *text) {
    const char *s = text;
    while (*s) {
        const char *e = s;
        while (*e && *e != '\n') e++;
        np_parse_line(p, s, (u32)(e - s));
        s = *e ? e + 1 : e;
    }
    return true;
}

int main(void) {
    notif_prefs_t p;
    np_init(&p);
    assert(!p.dnd && p.nmute == 0 && !np_muted(&p, "Clock"));

    /* mute list */
    assert(np_set_muted(&p, "Clock", true));
    assert(np_set_muted(&p, "clock", true) && p.nmute == 1);     /* case-insensitive, no duplicate */
    assert(np_muted(&p, "CLOCK") && !np_muted(&p, "Calendar") && !np_muted(&p, "") && !np_muted(&p, NULL));
    assert(np_set_muted(&p, "Theme Studio", true) && p.nmute == 2);
    assert(np_set_muted(&p, "Clock", false) && p.nmute == 1 && !np_muted(&p, "Clock") && np_muted(&p, "Theme Studio"));
    assert(np_set_muted(&p, "Nobody", false) && p.nmute == 1);
    assert(!np_set_muted(&p, "A name that is far too long", true));
    assert(!np_set_muted(&p, "bad\nname", true));
    assert(!np_set_muted(&p, "", true));
    for (int i = 0; i < NP_MUTE_MAX - 1; i++) { char n[16]; sprintf(n, "app%d", i); assert(np_set_muted(&p, n, true)); }
    assert(p.nmute == NP_MUTE_MAX && !np_set_muted(&p, "onemore", true));

    /* routing */
    np_init(&p);
    np_route_t r = np_route(&p, "Calendar", false, false);
    assert(r.toast && r.sound && !r.held && !r.quiet);
    r = np_route(&p, "Calendar", true, false);                       /* Focus holds */
    assert(!r.toast && !r.sound && r.held && !r.quiet);
    r = np_route(&p, "Calendar", false, true);                       /* from another Flow */
    assert(r.held && !r.toast);
    np_set_muted(&p, "Calendar", true);
    r = np_route(&p, "Calendar", false, false);                      /* muted: list only */
    assert(!r.toast && !r.sound && !r.held && r.quiet);
    r = np_route(&p, "Clock", false, false);
    assert(r.toast);
    p.dnd = true;
    r = np_route(&p, "Clock", false, false);                         /* DND: list only, never held */
    assert(!r.toast && !r.sound && !r.held && r.quiet);
    r = np_route(&p, "Clock", true, true);
    assert(r.quiet && !r.held);
    r = np_route(NULL, "Clock", false, false);
    assert(r.toast);

    /* ~/.shell lines round trip */
    char buf[512];
    u32 n = np_serialize(&p, buf, sizeof buf);
    assert(n == strlen(buf) && !strcmp(buf, "notif dnd 1\nnotif mute Calendar\n"));
    notif_prefs_t q; np_init(&q);
    parse_all(&q, "careos-shell 1\nkey lock l\nnotif dnd 1\nnotif mute Calendar\nnotif mute Theme Studio\r\nnotif bogus\nnotif dnd 7\n");
    assert(q.dnd && q.nmute == 2 && np_muted(&q, "Calendar") && np_muted(&q, "Theme Studio"));
    assert(!np_parse_line(&q, "pin 0 1 2", 9));
    assert(np_parse_line(&q, "notif dnd 0", 11) && !q.dnd);
    assert(!np_parse_line(&q, "notif mute ", 11));
    /* a small buffer never gets half a line */
    n = np_serialize(&q, buf, 30);
    assert(!strcmp(buf, "notif dnd 0\n"));
    n = np_serialize(&q, buf, 0);
    assert(n == 0);

    /* grouping: apps in order of their newest note, newest first inside */
    np_key_t it[] = {
        { "Clock", 1 }, { "Calendar", 5 }, { "Clock", 4 }, { "CareOS", 2 }, { "calendar", 3 }, { "Clock", 6 },
    };
    u32 order[8], gs[8], shown;
    u32 ng = np_group(it, 6, order, gs, 8, &shown);
    assert(ng == 3 && shown == 6);
    /* Clock (6, 4, 1), Calendar (5, 3), CareOS (2) */
    assert(gs[0] == 0 && order[0] == 5 && order[1] == 2 && order[2] == 0);
    assert(gs[1] == 3 && order[3] == 1 && order[4] == 4);
    assert(gs[2] == 5 && order[5] == 3);
    ng = np_group(it, 6, order, gs, 2, &shown);                       /* only two groups fit */
    assert(ng == 2 && shown == 5);
    assert(np_group(it, 0, order, gs, 8, &shown) == 0 && shown == 0);

    printf("test_notif_prefs: ok\n");
    return 0;
}
