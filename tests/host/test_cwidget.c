#include "pure.h"
#include "cwidget.h"
#include <assert.h>
static cw_t W; static cw_scene_t A, B;
static int H = 9, VOL = 40, FLOWS = 3;
static bool get(void *u, const char *n, i32 i, const char *f, cw_val *o) {
    (void)u;
    if (!strcmp(n, "time.hh")) { char b[8]; sprintf(b, "%02d", H); cw_set_text(o, b); return true; }
    if (!strcmp(n, "time.mm")) { cw_set_text(o, "05"); return true; }
    if (!strcmp(n, "audio.volume")) { cw_set_num(o, VOL); return true; }
    if (!strcmp(n, "color.accent")) { cw_set_num(o, 0x8b9bff); return true; }
    if (!strcmp(n, "audio.spectrum")) { if (i < 0) cw_set_num(o, 64); else cw_set_num(o, i); return i < 64; }
    if (!strcmp(n, "flow.list")) {
        if (i < 0) { cw_set_num(o, FLOWS); return !strcmp(f, "count"); }
        if (!strcmp(f, "name")) { char b[8]; sprintf(b, "F%d", i); cw_set_text(o, b); return true; }
        if (!strcmp(f, "current")) { cw_set_num(o, i == 1); return true; }
    }
    return false;
}
static void measure(void *u, const char *s, u32 font, i32 size, bool bold, i32 ww, i32 *w, i32 *h) {
    (void)u; (void)font; (void)bold; i32 full = (i32)strlen(s) * size / 2;
    if (ww > 0 && full > ww) { *w = ww; *h = size * ((full + ww - 1) / ww); } else { *w = full; *h = size; }
}
static bool ok(const char *s) { bool r = cw_parse(&W, s, (u32)strlen(s)); if (!r) printf("  line %u: %s\n", W.err_line, W.err); return r; }
static void bad(const char *s, u32 line, const char *part) {
    bool r = ok(s);
    if (r || W.err_line != line || !strstr(W.err, part)) { printf("want line %u '%s', got %d line %u '%s'\n", line, part, r, W.err_line, W.err); assert(0); }
}
static void lay(cw_scene_t *s) { cw_layout(&W, s, 1920, 1080, get, measure, NULL); }
static const char *val(const char *expr) {
    static cw_val v; char b[400]; sprintf(b, "widget \"t\" {\n text { value: \"%s\" }\n}", expr);
    assert(ok(b)); cw_eval(&W, W.n[1].prop[CP_VALUE], -1, get, NULL, &v);
    if (!v.text) sprintf(v.s, "%d", v.num);
    return v.s;
}
#define IS(e, w) do { const char *g = val(e); if (strcmp(g, w)) { printf("%s: got '%s' want '%s'\n", e, g, w); assert(0); } } while (0)
static bool known(void *u, const char *n, const char *f) { (void)u; cw_val v; return get(NULL, n, f[0] && strcmp(f, "count") ? 0 : -1, f, &v) || !strcmp(n, "state.x"); }

int main(void) {
    /* The plan's own example, word for word. */
    assert(ok("widget \"clock\" {\n  layer: background\n  anchor: top left\n  margin: 24 24\n  column {\n"
              "    text { value: ${time.hh}:${time.mm}  font: ${font.ui}  size: 72  color: ${color.accent} }\n"
              "    text { value: ${date.weekday}, ${date.day} ${date.month}  size: 18  color: ${color.accent} }\n  }\n}\n"));
    assert(!strcmp(W.name, "clock") && W.nn == 4 && W.n[1].kind == CK_COLUMN && W.n[2].kind == CK_TEXT && W.n[2].next == 3);
    cw_val v; cw_eval(&W, W.n[2].prop[CP_VALUE], -1, get, NULL, &v); assert(v.text && !strcmp(v.s, "09:05"));
    cw_eval(&W, W.n[0].prop[CP_ANCHOR], -1, get, NULL, &v); assert(!strcmp(v.s, "top left"));
    lay(&A); assert(A.n == 4 && A.it[2].size == 72 && A.it[2].color == 0x8b9bff && A.it[3].y >= 72);

    IS("${1 + 2 * 3}", "7"); IS("${(1 + 2) * 3}", "9"); IS("${7 / 2}", "3"); IS("${7 % 4}", "3"); IS("${-3 + 1}", "-2");
    IS("${1 / 0}", "0"); IS("${5 % 0}", "0"); IS("${-2147483647 - 1}", "-2147483648"); IS("${(0 - 2147483647 - 1) / -1}", "-2147483648");
    IS("${audio.volume > 30 ? 'loud' : 'quiet'}", "loud"); IS("${1 == 2 || 3 >= 3 && !0}", "1"); IS("${'a' + 1}", "a1"); IS("${'a' == 'a'}", "1");
    IS("at ${audio.volume}%", "at 40%"); IS("${audio.spectrum[2 + 3]}", "5"); IS("${flow.list[1].name}", "F1"); IS("${nothing.here}", "");
    IS("${max(3, 8) + min(2, 1)}", "9"); IS("${pad(5)}", "05"); IS("${upper('ab')}", "AB"); IS("${len('abc')}", "3"); IS("a \\\"b\\\"", "a \"b\"");

    /* Same line, several values; a colon or a brace inside text. */
    assert(ok("widget \"t\" { row { gap: 8 text { value: Note: hi there  size: 20 } button { value: Go on_click: go('}', 1); stop() } } script { func go(a, b) { print \"}\"; } func stop() {} } }"));
    cw_eval(&W, W.n[2].prop[CP_VALUE], -1, get, NULL, &v); assert(!strcmp(v.s, "Note: hi there"));
    assert(cw_has(&W, 3, CP_ON_CLICK) && !cw_has(&W, 2, CP_ON_CLICK));
    assert(strstr(W.pool + W.script, "func go(a, b)") && strstr(W.pool + W.script, "func on_3_27(value, index) {") && strstr(W.pool + W.script, "go('}', 1); stop()"));
    /* Comments and an empty widget. */
    assert(ok("# mine\nwidget \"e\" { // nothing\n # more\n }")); lay(&A); assert(A.n == 1);

    bad("", 1, "widget"); bad("widget clock {}", 1, "name"); bad("widget \"a\" {\n text { value: hi }\n", 3, "}");
    bad("widget \"a\" {\n\n tex { }\n}", 3, "tex"); bad("widget \"a\" {\n colour: red\n}", 2, "colour");
    bad("widget \"a\" {\n text { value: ${1 + } }\n}", 2, "}"); bad("widget \"a\" {\n text { value: ${time.hh }\n}", 3, "}");
    bad("widget \"a\" {\n text { value: \"abc }\n}", 2, "quote"); bad("widget \"a\" { } x", 1, "after");
    bad("widget \"a\" {\n text { row { } }\n}", 2, "inside"); bad("widget \"a\" {\n script { func a() { {\n}", 3, "script");
    bad("widget \"a\" {\n text { size: 3 size: 4 }\n}", 2, "twice"); bad("widget \"a\" {\n text { value: ${foo(1)} }\n}", 2, "foo");
    bad("widget \"a\" {\n list { text { value: x } }\n}", 2, "for"); bad("widget \"a\" {\n text { value: ${item.name} }\n}", 2, "list");
    { static char deep[4000]; strcpy(deep, "widget \"a\" {\n"); for (int i = 0; i < 40; i++) strcat(deep, "row { "); bad(deep, 2, "deep"); }
    { static char many[9000]; strcpy(many, "widget \"a\" {\n"); for (int i = 0; i < 200; i++) strcat(many, "rect { }\n"); strcat(many, "}"); assert(!ok(many) && strstr(W.err, "many")); }
    { static char par[3000]; strcpy(par, "widget \"a\" {\n text { value: ${"); for (int i = 0; i < 800; i++) strcat(par, "("); assert(!ok(par)); }
    { static char ex[12000]; strcpy(ex, "widget \"a\" {\n text { value: ${1"); for (int i = 0; i < 1000; i++) strcat(ex, "+1"); strcat(ex, "} } }"); assert(!ok(ex)); }

    assert(ok("widget \"n\" {\n text { value: ${time.hh} }\n text { value: ${state.x}${tiem.hh} }\n}")); assert(cw_names(&W, known, NULL) == 3);
    assert(ok("widget \"n\" {\n list { for: flow.list text { value: ${item.name} } }\n}")); assert(cw_names(&W, known, NULL) == 0);
    assert(ok("widget \"n\" {\n list { for: flow.list text { value: ${item.nam} } }\n}")); assert(cw_names(&W, known, NULL) == 2);

    /* Layout: a row of fixed, growing and fixed; a column stretches blocks, not text. */
    assert(ok("widget \"l\" { column { width: 300 padding: 10 20 gap: 5\n row { rect { width: 40 height: 30 } rect { grow: 1 height: 10 } rect { width: 60 height: 20 } align: center }\n"
              " text { value: abcd size: 10 }\n progress { value: 50 }\n text { value: abcd size: 10 align: end } } }"));
    lay(&A);
    assert(A.w == 300 && A.it[1].w == 300);
    assert(A.it[2].x == 20 && A.it[2].y == 10 && A.it[2].w == 260 && A.it[2].h == 30);
    assert(A.it[3].x == 20 && A.it[4].x == 60 && A.it[4].w == 160 && A.it[4].y == 20 && A.it[5].x == 220 && A.it[5].y == 15);
    assert(A.it[6].x == 20 && A.it[6].y == 45 && A.it[6].w == 20 && A.it[7].w == 260 && A.it[7].num == 50 && A.it[8].x == 260);
    assert(A.h == A.it[8].y + A.it[8].h + 10);
    /* A stack: on top of each other, where each one's anchor says. */
    assert(ok("widget \"s\" { stack { width: 100 height: 80 rect { } text { value: ab size: 20 anchor: center } rect { width: 10 height: 10 anchor: bottom right } } }")); lay(&A);
    assert(A.it[2].w == 100 && A.it[2].h == 80 && A.it[3].x == 40 && A.it[3].y == 30 && A.it[4].x == 90 && A.it[4].y == 70);
    /* Wrapped text gets the column's width. */
    assert(ok("widget \"w\" { column { width: 100 text { value: abcdefghijklmnopqrst size: 20 wrap: yes } } }")); lay(&A); assert(A.it[2].w == 100 && A.it[2].h == 40);
    /* Never larger than the screen. */
    assert(ok("widget \"b\" { rect { width: 99999999 height: 2147483647 } }")); lay(&A); assert(A.w <= 1920 && A.h <= 1080 && A.it[1].w <= 1920);
    assert(ok("widget \"b\" { row { gap: -2147483647 padding: 2147483647 rect { width: -5 height: 10 } rect { grow: 2147483647 } } }")); lay(&A); assert(A.w >= 0 && A.w <= 1920 && A.it[2].w >= 0);

    /* A list, hits in it, and what changes when the data does. */
    assert(ok("widget \"f\" { list { for: flow.list gap: 4 button { value: ${item.name} size: 20 background: ${item.current ? color.accent : 1} on_click: flow(index) } } }")); lay(&A);
    assert(A.n == 5 && A.it[3].row == 1 && A.it[3].back == 0x8b9bff && A.it[2].back == 1 && !strcmp(A.pool + A.it[4].text, "F2"));
    int h = cw_hit(&W, &A, A.it[3].x + 1, A.it[3].y + 1); assert(h == 3 && A.it[h].row == 1); assert(cw_hit(&W, &A, 0, A.it[3].y - 2) == -1);
    FLOWS = 99; lay(&A); assert(A.n == 2 + CW_ROWS); FLOWS = 3;
    assert(ok("widget \"c\" { column { text { value: ${time.hh} size: 20 } text { value: ${time.mm} size: 20 } text { value: gone visible: ${audio.volume > 50} } } }"));
    lay(&A); lay(&B); i32 x, y, w, hh; assert(A.n == 4 && !cw_diff(&A, &B, &x, &y, &w, &hh));
    H = 10; lay(&B); assert(cw_diff(&A, &B, &x, &y, &w, &hh) && y == 0 && hh == 20 && w == 20); H = 9;
    VOL = 60; lay(&B); assert(B.n == 5 && cw_diff(&A, &B, &x, &y, &w, &hh) && hh == B.h); VOL = 40;

    assert(ok("widget \"v\" { slider { width: 216 value: ${audio.volume} on_change: volume(value) } }")); lay(&A);
    assert(cw_hit(&W, &A, 50, 5) == 1 && cw_slider_at(&A.it[1], -50) == 0 && cw_slider_at(&A.it[1], 900) == 100 && cw_slider_at(&A.it[1], 108) == 50);

    cw_budget_t b = {0};
    for (u32 i = 0; i < CW_STRIKES - 1; i++) assert(!cw_spent(&b, CW_BUDGET_US + 1));
    assert(!cw_spent(&b, 100)); for (u32 i = 0; i < CW_STRIKES - 1; i++) assert(!cw_spent(&b, CW_BUDGET_US + 1));
    assert(cw_spent(&b, CW_BUDGET_US + 1) && b.paused && !cw_spent(&b, CW_BUDGET_US + 1));
    b = (cw_budget_t){0}; assert(cw_spent(&b, CW_LIMIT_US + 1) && b.worst == CW_LIMIT_US + 1);

    /* Half see-through red, nothing, solid blue. */
    u32 k[3] = { 0x800000, 0, 0x0000ff }, wh[3] = { 0xff7f7f, 0xffffff, 0x0000ff }, o[3]; cw_unblend(k, wh, o, 3);
    assert(o[0] >> 24 == 0x80 && (o[0] >> 16 & 255) >= 254 && !(o[0] & 0xffff) && o[1] >> 24 == 0 && o[2] == 0xff0000ffu);

    static const i32 PO[][4] = { {0,-100,0,1600}, {100,0,1024,1600}, {0,100,2048,1600}, {-100,0,3072,1600}, {30,-30,512,679}, {-7,-24,3910,400}, {0,0,0,0} };
    for (u32 i = 0; i < 7; i++) {
        u32 an, di; cw_polar(PO[i][0], PO[i][1], &an, &di);
        i32 da = ((i32)an - PO[i][2] + 2048 + 4096) % 4096 - 2048;
        assert(an < 4096 && abs(da) <= 3 && abs((i32)di - PO[i][3]) <= 2);
    }

    /* Damaged files: cut anywhere, any byte replaced. Nothing may crash or hang. */
    static const char SRC[] = "widget \"f\" {\n anchor: top left\n list { for: flow.list max: 3 button { value: \"${item.name} x\" on_click: flow(index) } }\n bars { for: audio.spectrum value: ${audio.volume * 2 > 3 ? 'a' : pad(4)} }\n script { func a(b) { print \"x}\"; } }\n}";
    static char m[sizeof SRC];
    for (u32 i = 0; i < sizeof SRC - 1; i++) {
        if (cw_parse(&W, SRC, i)) lay(&B);
        for (const char *c = "{}\"$:(x\n'[.0-"; *c; c++) { memcpy(m, SRC, sizeof SRC); m[i] = *c; if (cw_parse(&W, m, sizeof SRC - 1)) lay(&B); }
    }
    puts("cwidget ok"); return 0;
}
