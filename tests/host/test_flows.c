#include "pure.h"
#include "flows.h"
#include <assert.h>

int main(void) {
    flows_t f; flows_init(&f);
    /* Three ship by default, each with its own accent, and the accent follows the Flow. */
    assert(f.desks.count == 3 && f.follow);
    assert(!strcmp(desks_name(&f.desks, 0), "Development") && f.accent[0] == TK_AC_DEVELOP);
    assert(!strcmp(desks_name(&f.desks, 1), "Study")   && f.accent[1] == TK_AC_STUDY);
    assert(!strcmp(desks_name(&f.desks, 2), "Personal")  && f.accent[2] == TK_AC_CREATE);

    /* Up to six; a new Flow takes an accent nobody is using while one is free. */
    assert(flows_add(&f) == 3 && !strcmp(desks_name(&f.desks, 3), "Flow 4") && f.accent[3] == TK_AC_FRESH);
    assert(flows_add(&f) == 4 && f.accent[4] == TK_AC_CARE);
    assert(flows_add(&f) == 5 && f.accent[5] < TK_AC_COUNT);
    assert(flows_add(&f) == -1 && f.desks.count == FLOW_MAX);

    /* Removing shifts names, accents and Focus together. */
    f.focus[2] = 1;
    assert(flows_remove(&f, 1) && f.desks.count == 5);
    assert(!strcmp(desks_name(&f.desks, 1), "Personal") && f.accent[1] == TK_AC_CREATE && f.focus[1] == 1);
    assert(!flows_remove(&f, 9));

    /* Round trip. */
    desks_rename(&f.desks, 0, "Deep work");
    f.follow = false; f.reduce_motion = true; f.ui_sounds = false; f.care_key = 1;
    char buf[FLOWS_FILE_MAX]; u32 n = flows_serialize(&f, buf, sizeof buf);
    flows_t g; flows_parse(&g, buf, n);
    assert(g.desks.count == 5 && !g.follow && g.reduce_motion && !g.ui_sounds && g.care_key == 1);
    for (u32 i = 0; i < 5; i++) {
        assert(!strcmp(desks_name(&g.desks, i), desks_name(&f.desks, i)));
        assert(g.accent[i] == f.accent[i] && g.focus[i] == f.focus[i]);
    }

    /* Garbage, an empty file and an over-long list all leave something usable. */
    flows_parse(&g, "", 0);                 assert(g.desks.count == 3 && g.follow && g.ui_sounds && !g.reduce_motion);
    flows_parse(&g, "motion=1\n", 9);       assert(g.desks.count == 3 && g.reduce_motion);   /* prefs survive without Flows */
    flows_parse(&g, "hello\nworld\n", 12);  assert(g.desks.count == 3);
    flows_parse(&g, "9 0 Odd\n", 8);        assert(g.desks.count == 1 && g.accent[0] < TK_AC_COUNT);
    const char *many = "1 0 a\n1 0 b\n1 0 c\n1 0 d\n1 0 e\n1 0 f\n1 0 g\n1 0 h\n";
    flows_parse(&g, many, (u32)strlen(many)); assert(g.desks.count == FLOW_MAX);

    /* A new Flow never takes the name of one that is there: saved layouts go by name. */
    flows_init(&f); flows_add(&f); flows_add(&f); flows_remove(&f, 0);
    assert(flows_add(&f) == 4 && strcmp(desks_name(&f.desks, 4), desks_name(&f.desks, 3)));

    /* A list from before the Flows were called Development, Study and Personal: names the user gave stay. */
    const char *old = "follow=1\n1 0 Develop\n2 0 Study\n3 1 Create\n4 0 Music\n";
    flows_parse(&g, old, (u32)strlen(old));
    assert(flows_upgrade(&g) && g.desks.count == 4 && g.focus[2] == 1 && g.accent[2] == 3);
    assert(!strcmp(desks_name(&g.desks, 0), "Development") && !strcmp(desks_name(&g.desks, 2), "Personal") && !strcmp(desks_name(&g.desks, 3), "Music"));
    old = "1 0 Create\n2 0 Mine\n3 0 Develop\n";
    flows_parse(&g, old, (u32)strlen(old)); flows_upgrade(&g);
    assert(!strcmp(desks_name(&g.desks, 0), "Create") && !strcmp(desks_name(&g.desks, 1), "Mine") && !strcmp(desks_name(&g.desks, 2), "Develop"));
    /* Once only: whoever calls one Create after that keeps it. */
    desks_rename(&g.desks, 2, "Create");
    n = flows_serialize(&g, buf, sizeof buf); flows_parse(&f, buf, n);
    assert(!flows_upgrade(&f) && !strcmp(desks_name(&f.desks, 2), "Create"));
    puts("flows OK");
    return 0;
}
