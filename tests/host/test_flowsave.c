#include "pure.h"
#include "flowsave.h"
#include <assert.h>

static fsv_win_t W(u16 app, u8 flow, i32 x, i32 y, i32 w, i32 h, u8 flags, u8 snap, const char *t, const char *doc) {
    fsv_win_t r; memset(&r, 0, sizeof r);
    r.app = app; r.flow = flow; r.x = x; r.y = y; r.w = w; r.h = h; r.flags = flags; r.snap = snap;
    strcpy(r.title, t); strcpy(r.doc, doc);
    return r;
}
static bool win_eq(const fsv_win_t *a, const fsv_win_t *b) {
    return a->app == b->app && a->flow == b->flow && a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h &&
           a->flags == b->flags && a->snap == b->snap && !strcmp(a->title, b->title) && !strcmp(a->doc, b->doc);
}

static char big[FSV_LAYOUTS_CAP > FSV_SESSION_CAP ? FSV_LAYOUTS_CAP : FSV_SESSION_CAP];

int main(void) {
    /* Session round trip: every field, negative coordinates, stacking order kept. */
    fsv_session_t s; memset(&s, 0, sizeof s);
    s.cur = 2;
    s.win[s.n++] = W(1, 0, 100, 80, 900, 600, 0, 0, "Terminal", "");
    s.win[s.n++] = W(11, 0, -40, 20, 1200, 700, FSV_MAX, 0, "Editor", "/home/user/main.c");
    s.win[s.n++] = W(8, 2, 0, 0, 960, 1028, FSV_FOCUS, 1, "Browser", "");
    s.win[s.n++] = W(3, 2, 300, 200, 800, 500, FSV_MIN, 6, "Files", "/home/user/Documents");
    u32 n = fsv_session_format(&s, big, sizeof big);
    assert(n > 0 && !strncmp(big, "careos-session 2 2\n", 19));
    fsv_session_t g;
    assert(fsv_session_parse(&g, big, n));
    assert(g.cur == 2 && g.n == 4);
    for (u32 i = 0; i < 4; i++) assert(win_eq(&s.win[i], &g.win[i]));

    /* Where the camera was in each Flow; a Flow without a line starts at its middle. */
    s.view[0] = (fsv_view_t){ true, -1200, 90000, 65536 };
    s.view[5] = (fsv_view_t){ true, 960, 540, 20000 };
    n = fsv_session_format(&s, big, sizeof big);
    assert(fsv_session_parse(&g, big, n) && g.n == 4 && g.view[0].set && g.view[0].x == -1200 && g.view[0].y == 90000 && g.view[0].zoom == 65536);
    assert(!g.view[1].set && g.view[5].set && g.view[5].zoom == 20000);
    const char *odd = "careos-session 2 0\nview 0 1 2\nview 99 1 2 65536\nview 1 1 2 0\nview 2 9999999 2 65536\nview -1 1 2 65536\nview 3 5 6 70000\n2 0 90000 -90000 400 300 0 0\tFar\t\n";
    assert(fsv_session_parse(&g, odd, (u32)strlen(odd)));
    for (u32 i = 0; i < FSV_FLOWS; i++) assert(g.view[i].set == (i == 3));
    assert(g.n == 1 && g.win[0].x == 90000 && g.win[0].y == -90000);          /* a Flow is as wide as one likes */

    /* A full session (48 windows with long paths) fits the buffer. */
    fsv_session_t full; memset(&full, 0, sizeof full);
    char longdoc[FSV_DOC_MAX]; memset(longdoc, 'a', sizeof longdoc - 1); longdoc[0] = '/'; longdoc[sizeof longdoc - 1] = 0;
    for (u32 i = 0; i < FSV_WIN_MAX; i++) full.win[full.n++] = W(3, i % 6, -16384, 16384, 16384, 16384, 7, 9, "Thirty-one characters of title", longdoc);
    n = fsv_session_format(&full, big, sizeof big);
    assert(fsv_session_parse(&g, big, n) && g.n == FSV_WIN_MAX && FSV_WIN_MAX >= 48 && win_eq(&g.win[47], &full.win[47]));

    /* Version 1 files still load (title after a space, document after a tab). */
    const char *v1 = "careos-session 1 1\n3 0 10 20 640 480 0 Files\t/home/user\n1 1 5 5 700 400 2 Terminal\n";
    assert(fsv_session_parse(&g, v1, (u32)strlen(v1)));
    assert(g.cur == 1 && g.n == 2 && g.win[0].app == 3 && !strcmp(g.win[0].title, "Files") && !strcmp(g.win[0].doc, "/home/user"));
    assert(g.win[1].flags == FSV_MAX && g.win[1].snap == 0 && !strcmp(g.win[1].title, "Terminal") && !g.win[1].doc[0]);

    /* Tolerant: a later version's extra integers, CRLF, unknown apps kept for the
     * caller to skip, broken lines dropped one by one. */
    const char *v3 = "careos-session 3 0\r\n"
                     "9999 0 1 2 300 200 0 1 77 88\tFuture app\t\r\n"
                     "garbage line\n"
                     "1 0 1 2 3 4 0 0\tTiny\t\n"              /* too small */
                     "1 0 1 2 300 200\tShort\t\n"             /* missing fields */
                     "1 99 1 2 300 200 0 0\tBad flow\t\n"
                     "2 0 10 10 400 300 0 0\tNotes\n"          /* no document field */
                     "\n";
    assert(fsv_session_parse(&g, v3, (u32)strlen(v3)));
    assert(g.n == 2 && g.win[0].app == 9999 && g.win[0].snap == 1 && !strcmp(g.win[0].title, "Future app"));
    assert(g.win[1].app == 2 && !strcmp(g.win[1].title, "Notes"));

    /* Not a session: nothing, and false. */
    assert(!fsv_session_parse(&g, "hello\n1 0 1 2 300 200 0 0\tx\t\n", 28) && g.n == 0);
    assert(!fsv_session_parse(&g, "", 0));
    assert(!fsv_session_parse(&g, "careos-session 2 x\n", 19));
    /* Control characters never reach a line. */
    fsv_win_t bad = W(1, 0, 0, 0, 300, 200, 0, 0, "Ti\ttle\n", "/a\nb");
    char line[FSV_LINE_MAX];
    u32 l = fsv_win_format(&bad, line, sizeof line);
    assert(l && !strchr(line, '\n'));
    fsv_win_t back; assert(fsv_win_parse(&back, line, l, false) && !strcmp(back.title, "Title") && !strcmp(back.doc, "/ab"));
    assert(fsv_win_format(&bad, line, 8) == 0);           /* does not fit */

    /* Layouts: put, find (case-insensitive), round trip. */
    fsv_layouts_t L; memset(&L, 0, sizeof L);
    fsv_layout_t *p = fsv_layout_put(&L, "Programming");
    p->win[p->n++] = W(1, 0, 0, 0, 960, 1028, 0, 1, "Terminal", "");
    p->win[p->n++] = W(11, 0, 960, 0, 960, 1028, 0, 2, "Editor", "/home/user/a.c");
    p->win[p->n++] = W(8, 0, 200, 100, 1200, 800, FSV_MAX, 0, "Browser", "");
    p->win[p->n++] = W(3, 0, 300, 300, 800, 500, FSV_MIN, 0, "Files", "/home/user");
    fsv_layout_t *q = fsv_layout_put(&L, "Study");
    q->win[q->n++] = W(2, 0, 10, 10, 500, 400, 0, 0, "Notes", "");
    n = fsv_layouts_format(&L, big, sizeof big);
    fsv_layouts_t M; fsv_layouts_parse(&M, big, n);
    assert(M.n == 2 && !strcmp(M.l[0].name, "Programming") && M.l[0].n == 4 && M.l[1].n == 1);
    for (u32 i = 0; i < 4; i++) assert(win_eq(&M.l[0].win[i], &L.l[0].win[i]));
    assert(fsv_layout_find(&M, "programming") == &M.l[0] && !fsv_layout_find(&M, "Other") && !fsv_layout_find(&M, ""));
    /* Saving again replaces, it does not duplicate. */
    p = fsv_layout_put(&M, "PROGRAMMING");
    assert(M.n == 2 && p->n == 0 && !strcmp(p->name, "PROGRAMMING"));
    /* Rename follows a Flow rename; removing shifts the rest. */
    assert(fsv_layout_rename(&M, "study", "Reading") && fsv_layout_find(&M, "Reading") && !fsv_layout_find(&M, "Study"));
    assert(fsv_layout_rename(&M, "Reading", "programming") && M.n == 1 && M.l[0].n == 1);
    assert(fsv_layout_remove(&M, "programming") && M.n == 0 && !fsv_layout_remove(&M, "x"));
    /* Full: the oldest goes. */
    for (int i = 0; i < FSV_LAYOUT_MAX + 2; i++) { char nm[16]; sprintf(nm, "L%d", i); fsv_layout_put(&M, nm); }
    assert(M.n == FSV_LAYOUT_MAX && !fsv_layout_find(&M, "L0") && !fsv_layout_find(&M, "L1") && fsv_layout_find(&M, "L9"));
    /* Bad layout files: nothing; a window before any [name] is ignored; duplicate names keep the first. */
    fsv_layouts_parse(&M, "nope\n[A]\n", 9); assert(M.n == 0);
    const char *lf = "careos-layouts 1\n1 0 0 0 300 200 0 0\tOrphan\t\n[A]\n1 0 0 0 300 200 0 0\tT\t\n[]\n[a]\n2 0 0 0 300 200 0 0\tX\t\n";
    fsv_layouts_parse(&M, lf, (u32)strlen(lf));
    assert(M.n == 1 && M.l[0].n == 1 && M.l[0].win[0].app == 1);
    /* A full layout file fits its buffer. */
    memset(&L, 0, sizeof L);
    for (int i = 0; i < FSV_LAYOUT_MAX; i++) {
        char nm[FSV_NAME_MAX]; memset(nm, 'n', sizeof nm - 1); nm[sizeof nm - 1] = 0; nm[0] = (char)('A' + i);
        fsv_layout_t *x = fsv_layout_put(&L, nm);
        for (int k = 0; k < FSV_LAYOUT_WIN; k++) x->win[x->n++] = full.win[0];
    }
    n = fsv_layouts_format(&L, big, sizeof big);
    fsv_layouts_parse(&M, big, n);
    assert(M.n == FSV_LAYOUT_MAX && M.l[FSV_LAYOUT_MAX - 1].n == FSV_LAYOUT_WIN);

    /* Matching a layout to what is open: by app, document first, each window once;
     * apps that are not open (or not installed) get -1 = open new. */
    fsv_layout_t lay; memset(&lay, 0, sizeof lay);
    lay.win[lay.n++] = W(3, 0, 0, 0, 300, 200, 0, 0, "Files", "/b");
    lay.win[lay.n++] = W(3, 0, 0, 0, 300, 200, 0, 0, "Files", "/a");
    lay.win[lay.n++] = W(1, 0, 0, 0, 300, 200, 0, 0, "Terminal", "");
    lay.win[lay.n++] = W(1, 0, 0, 0, 300, 200, 0, 0, "Terminal", "");
    lay.win[lay.n++] = W(9999, 0, 0, 0, 300, 200, 0, 0, "Gone", "");
    u16 have[] = { 1, 3, 3, 8 };
    const char *docs[] = { "", "/a", "/c", "" };
    int as[FSV_LAYOUT_WIN];
    fsv_match(&lay, have, docs, 4, as);
    assert(as[1] == 1);                 /* /a found its own window */
    assert(as[0] == 2);                 /* /b takes the other Files window */
    assert(as[2] == 0 && as[3] == -1);  /* one Terminal open: the second opens new */
    assert(as[4] == -1);
    fsv_match(&lay, have, NULL, 0, as);
    for (u32 i = 0; i < lay.n; i++) assert(as[i] == -1);
    printf("flowsave ok\n");
    return 0;
}
