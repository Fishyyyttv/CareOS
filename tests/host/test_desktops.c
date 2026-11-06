#include "pure.h"
#include "desktops.h"
#include <assert.h>

int main(void) {
    desks_t d; desks_init(&d);
    assert(d.count == 1 && !strcmp(desks_name(&d, 0), "Desktop 1"));
    assert(desks_add(&d) == 1 && !strcmp(desks_name(&d, 1), "Desktop 2"));
    for (int i = 2; i < DESK_MAX; i++) assert(desks_add(&d) == i);
    assert(d.count == DESK_MAX && desks_add(&d) == -1);

    assert(desks_rename(&d, 1, "  Work stuff  ") && !strcmp(desks_name(&d, 1), "Work stuff"));
    assert(desks_rename(&d, 2, "a\nb\tc\x01") && !strcmp(desks_name(&d, 2), "abc"));       /* controls dropped */
    assert(desks_rename(&d, 3, "123456789012345678901234567890") && strlen(desks_name(&d, 3)) == DESK_NAME_MAX - 1);
    assert(desks_rename(&d, 1, "   ") && !strcmp(desks_name(&d, 1), "Desktop 2"));        /* blank restores default */
    assert(!desks_rename(&d, 99, "x"));

    desks_init(&d); desks_add(&d); desks_add(&d);
    desks_rename(&d, 0, "A"); desks_rename(&d, 1, "B"); desks_rename(&d, 2, "C");
    assert(desks_remove(&d, 1) && d.count == 2 && !strcmp(desks_name(&d, 1), "C"));        /* shifts down */
    assert(!desks_remove(&d, 5));
    assert(desks_remove(&d, 0) && d.count == 1 && !strcmp(desks_name(&d, 0), "C"));
    assert(!desks_remove(&d, 0) && d.count == 1);                                          /* never the last */

    desks_init(&d); desks_add(&d); desks_add(&d);
    assert(desks_step(&d, 0, 1) == 1 && desks_step(&d, 2, 1) == 2 && desks_step(&d, 0, -1) == 0 && desks_step(&d, 2, -1) == 1);
    assert(desks_hue(0) == 0 && desks_hue(1) != 0 && desks_hue(7) < 360 && desks_hue(1) != desks_hue(2));

    desks_rename(&d, 0, "Home"); desks_rename(&d, 2, "Games");
    char buf[256]; u32 n = desks_serialize(&d, buf, sizeof buf);
    assert(!strcmp(buf, "Home\nDesktop 2\nGames\n") && n == strlen(buf));
    desks_t e; desks_parse(&e, buf, n);
    assert(e.count == 3 && !strcmp(desks_name(&e, 0), "Home") && !strcmp(desks_name(&e, 2), "Games"));
    desks_parse(&e, "", 0); assert(e.count == 1 && !strcmp(desks_name(&e, 0), "Desktop 1"));
    desks_parse(&e, "x\r\ny\r\n", 6); assert(e.count == 2 && !strcmp(desks_name(&e, 1), "y"));
    char many[64]; u32 m = 0; for (int i = 0; i < 20; i++) { many[m++] = 'a'; many[m++] = '\n'; }
    desks_parse(&e, many, m); assert(e.count == DESK_MAX);
    char tiny[8]; assert(desks_serialize(&d, tiny, sizeof tiny) <= sizeof tiny);
    puts("desktops: ok");
    return 0;
}
