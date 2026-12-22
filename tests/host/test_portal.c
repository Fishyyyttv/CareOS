/* The file portal (kernel/linux/portal.c): patterns, and a bus that talks nonsense.
 * Real programs against it: qa/linux/portalhost.sh. */
#include <stdlib.h>
#include "../../kernel/linux/portal.h"
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static u32 sent, asked;
static i64 o_send(const u8 *b, u32 n) { (void)b; sent += n; return n; }
static void o_ask(const po_ask_t *a) { asked = a->id; }
static void o_gone(u32 id) { (void)id; }
static const po_ops_t OPS = { o_send, o_ask, o_gone };
/* A call of OpenFile("", "T", {}) from :1.5, serial 9. */
static u32 call(u8 *m) {
    static const char F[] = "\1\1o\0\x1f\0\0\0/org/freedesktop/portal/desktop\0" "\2\1s\0\x22\0\0\0org.freedesktop.portal.FileChooser\0\0\0\0\0\0" "\3\1s\0\x08\0\0\0OpenFile\0\0\0\0\0\0\0\0" "\7\1s\0\4\0\0\0:1.5\0\0\0\0" "\x08\1g\0\7ssa{sv}";
    static const u8 B[] = { 0,0,0,0, 0,0,0,0, 1,0,0,0, 'T',0,0,0, 0,0,0,0, 0,0,0,0 };
    u32 f = sizeof F; memset(m, 0, 16); m[0] = 'l'; m[1] = 1; m[3] = 1; m[4] = sizeof B; m[8] = 9; m[12] = (u8)f; m[13] = (u8)(f >> 8);
    memcpy(m + 16, F, f); u32 h = (16 + f + 7) & ~7u; memset(m + 16 + f, 0, h - 16 - f); memcpy(m + h, B, sizeof B); return h + sizeof B;
}
static void up(void) { po_start(&OPS, 1000); po_input((const u8 *)"OK 1234\r\n", 9); }
int main(void) {
    CHECK(po_fits("", "x", 0)); CHECK(po_fits("*.[pP][nN][gG]\n", "Shot.PNG", 0)); CHECK(!po_fits("*.[pP][nN][gG]\n", "Shot.pngx", 0));
    CHECK(po_fits("*.jpg\n*.png\n", "a.b.png", 0)); CHECK(!po_fits("*.jpg\n*.png\n", "png", 0)); CHECK(po_fits("image/*\n", "x", "image/png"));
    CHECK(!po_fits("image/*\n", "image", "text/plain")); CHECK(!po_fits("image/*\n", "x", 0)); CHECK(po_fits("a?c[!d-f]*", "abcg", 0)); CHECK(!po_fits("a?c[!d-f]*", "abce", 0));
    CHECK(po_fits("*a*b*c", "xxaxxbxbxxc", 0)); CHECK(!po_fits("*a*b*c", "xxaxxbxbxx", 0)); CHECK(po_fits("[x", "[x", 0)); CHECK(!po_fits("*.PDF", "", 0));
    u8 m[512]; u32 n = call(m);
    up(); CHECK(!po_dead() && !po_ready()); po_input(m, n); CHECK(asked && !po_dead());
    u32 id = asked; po_answer(id, "/a"); sent = 0; po_answer(id, "/a"); CHECK(!sent); po_answer(0, "/a"); CHECK(!sent);
    for (int i = 0; i < 8; i++) { asked = 0; po_input(m, n); CHECK(asked); }
    asked = 0; po_input(m, n); CHECK(!asked && !po_dead());                               /* nine at once are too many */
    up(); po_input((const u8 *)"REJECTED EXTERNAL\r\n", 19); po_start(&OPS, 0); po_input((const u8 *)"REJECTED\r\n", 10); CHECK(po_dead());
    srand(7);
    for (int i = 0; i < 300000; i++) {                       /* broken messages end the connection, or get an error */
        u8 x[512]; memcpy(x, m, n); up();
        for (int k = rand() % 4 + 1; k--;) x[rand() % n] = (u8)(rand() % 3 ? rand() : rand() % 9);
        u32 cut = (u32)rand() % n; po_input(x, cut); po_input(x + cut, n - cut);
    }
    if (!fails) puts("portal: ok");
    return fails != 0;
}
