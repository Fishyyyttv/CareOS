/* tests/host/test_careui.c -- CareUI widgets: layout, focus, input, menus, lifecycle events. */
#include "../../careui/careui.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static uint32_t px[320 * 400];
static cu_ctx ui;
static int clicks, changes, vetoes;
static void on_click(cu_ctx *u, int w, void *d) { (void)u; (void)w; (void)d; clicks++; }
static void on_chg(cu_ctx *u, int w, void *d) { (void)u; (void)w; (void)d; changes++; }
static int on_q(cu_ctx *u, void *d) { (void)u; (void)d; vetoes++; return 0; }

static int key(int k, int ch, int mods) { cu_event e; memset(&e, 0, sizeof e); e.type = CU_EV_KEY; e.key = k; e.ch = ch; e.mods = mods; return cu_dispatch(&ui, &e); }
static int mouse(int type, int x, int y) { cu_event e; memset(&e, 0, sizeof e); e.type = type; e.x = x; e.y = y; e.button = 1; return cu_dispatch(&ui, &e); }
static void click_w(int id) { cu_rect r = ui.w[id].r; mouse(CU_EV_MOUSE_MOVE, r.x + r.w / 2, r.y + r.h / 2); mouse(CU_EV_MOUSE_DOWN, r.x + r.w / 2, r.y + r.h / 2); mouse(CU_EV_MOUSE_UP, r.x + r.w / 2, r.y + r.h / 2); }

int main(void) {
    cu_surface s = { px, 320, 400, 320 };
    cu_init(&ui, s, cu_theme_dark());
    char buf[16] = "";
    static const char *items[] = { "one", "two", "three" };
    int col = cu_vbox(&ui, cu_root(&ui));
    int lbl = cu_label(&ui, col, "Hello");
    int btn = cu_button(&ui, col, "OK", CU_BTN_PRIMARY);
    int tf = cu_textfield(&ui, col, buf, sizeof buf);
    int cb = cu_checkbox(&ui, col, "Check", 0);
    int sl = cu_slider(&ui, col, 0, 10, 5);
    int ls = cu_list(&ui, col, items, 3);
    assert(lbl >= 0 && btn >= 0 && tf >= 0 && cb >= 0 && sl >= 0 && ls >= 0);
    cu_on_activate(&ui, btn, on_click, 0);
    cu_on_change(&ui, tf, on_chg, 0); cu_on_change(&ui, cb, on_chg, 0);
    cu_on_change(&ui, sl, on_chg, 0); cu_on_change(&ui, ls, on_chg, 0);
    cu_draw(&ui);

    /* layout: children are inside the surface, stacked top to bottom without overlap */
    int ids[] = { lbl, btn, tf, cb, sl, ls };
    for (int i = 0; i < 6; i++) {
        cu_rect r = ui.w[ids[i]].r;
        if (!(r.w > 0 && r.h > 0 && r.x + r.w <= 320 && r.y + r.h <= 400)) fprintf(stderr, "w%d: %d %d %d %d\n", i, r.x, r.y, r.w, r.h);
        assert(r.w > 0 && r.h > 0 && r.x >= 0 && r.y >= 0 && r.x + r.w <= 320 && r.y + r.h <= 400);
        if (i) assert(r.y >= ui.w[ids[i - 1]].r.y + ui.w[ids[i - 1]].r.h - 1);
    }
    /* something was painted */
    int nonzero = 0; for (int i = 0; i < 320 * 400; i++) if (px[i] != px[0]) nonzero++;
    assert(nonzero > 100);

    /* mouse click on button fires activate */
    click_w(btn); assert(clicks == 1);
    /* Tab focus ring + Space/Enter activation */
    cu_focus(&ui, btn); assert(cu_focus_get(&ui) == btn);
    key(CU_KEY_ENTER, 0, 0); assert(clicks == 2);
    key(CU_KEY_SPACE, ' ', 0); assert(clicks == 3);
    key(CU_KEY_TAB, 0, 0); assert(cu_focus_get(&ui) == tf);
    key(CU_KEY_TAB, 0, CU_MOD_SHIFT); assert(cu_focus_get(&ui) == btn);
    /* disabled widgets don't activate or take focus */
    cu_set_enabled(&ui, btn, 0); click_w(btn); assert(clicks == 3);
    key(CU_KEY_TAB, 0, 0); assert(cu_focus_get(&ui) != btn);
    cu_set_enabled(&ui, btn, 1);

    /* text field editing */
    cu_focus(&ui, tf);
    key('a', 'a', 0); key('b', 'b', 0); key('c', 'c', 0);
    assert(!strcmp(cu_get_text(&ui, tf), "abc"));
    key(CU_KEY_LEFT, 0, 0); key(CU_KEY_BACKSPACE, 0, 0);
    assert(!strcmp(cu_get_text(&ui, tf), "ac"));
    key(CU_KEY_HOME, 0, 0); key('X', 'X', 0);
    assert(!strcmp(cu_get_text(&ui, tf), "Xac"));
    key(CU_KEY_END, 0, 0); key(CU_KEY_DELETE, 0, 0);
    assert(!strcmp(cu_get_text(&ui, tf), "Xac"));
    for (int i = 0; i < 40; i++) key('z', 'z', 0);   /* overflow is clamped, stays NUL-terminated */
    assert(strlen(buf) == sizeof buf - 1);
    assert(changes > 0);

    /* checkbox */
    cu_focus(&ui, cb); key(CU_KEY_SPACE, ' ', 0); assert(cu_get_value(&ui, cb) == 1);
    click_w(cb); assert(cu_get_value(&ui, cb) == 0);

    /* slider arrows clamp to range */
    cu_focus(&ui, sl);
    key(CU_KEY_RIGHT, 0, 0); assert(cu_get_value(&ui, sl) == 6);
    for (int i = 0; i < 30; i++) key(CU_KEY_RIGHT, 0, 0);
    assert(cu_get_value(&ui, sl) == 10);
    for (int i = 0; i < 30; i++) key(CU_KEY_LEFT, 0, 0);
    assert(cu_get_value(&ui, sl) == 0);
    cu_set_value(&ui, sl, 99); assert(cu_get_value(&ui, sl) == 10);

    /* list selection */
    cu_focus(&ui, ls); cu_set_value(&ui, ls, 0);
    key(CU_KEY_DOWN, 0, 0); assert(cu_get_value(&ui, ls) == 1);
    for (int i = 0; i < 10; i++) key(CU_KEY_DOWN, 0, 0);
    assert(cu_get_value(&ui, ls) == 2);
    key(CU_KEY_UP, 0, 0); assert(cu_get_value(&ui, ls) == 1);

    /* hidden widgets are skipped by focus */
    cu_set_visible(&ui, tf, 0); cu_focus(&ui, btn); key(CU_KEY_TAB, 0, 0);
    assert(cu_focus_get(&ui) != tf);
    cu_set_visible(&ui, tf, 1);

    /* popup menu: opens, picks via keyboard, Esc closes */
    static const char *pm[] = { "Cut", "Copy", "Paste" };
    static int picked = -1;
    void pick(cu_ctx *u, int item, void *d) { (void)u; (void)d; picked = item; }
    cu_popup(&ui, pm, 3, 10, 10, pick, 0); assert(ui.popup.active);
    key(CU_KEY_ESC, 0, 0); assert(!ui.popup.active && picked == -1);
    cu_popup(&ui, pm, 3, 10, 10, pick, 0);
    key(CU_KEY_DOWN, 0, 0); key(CU_KEY_ENTER, 0, 0);
    assert(!ui.popup.active && picked >= 0 && picked < 3);

    /* lifecycle: pause suppresses redraw flag handling, resume dirties, quit hook can veto */
    cu_event e; memset(&e, 0, sizeof e);
    e.type = CU_EV_PAUSE; cu_dispatch(&ui, &e); assert(ui.paused);
    e.type = CU_EV_RESUME; cu_dispatch(&ui, &e); assert(!ui.paused && ui.dirty);
    cu_on_quit(&ui, on_q, 0);
    e.type = CU_EV_QUIT; cu_dispatch(&ui, &e); assert(vetoes == 1 && !ui.quit);
    cu_on_quit(&ui, 0, 0);
    cu_dispatch(&ui, &e); assert(ui.quit);
    ui.quit = 0;
    e.type = CU_EV_THEME; e.key = 0; cu_dispatch(&ui, &e); assert(!ui.theme->is_dark);
    e.key = 1; cu_dispatch(&ui, &e); assert(ui.theme->is_dark);

    /* pool exhaustion returns CU_NONE rather than overflowing */
    cu_ctx *big = &ui; cu_init(big, s, cu_theme_dark());
    int last = 0;
    for (int i = 0; i < CU_MAX_WIDGETS + 5; i++) last = cu_label(big, cu_root(big), "x");
    assert(last == CU_NONE);
    cu_draw(big);

    /* tiny surface must not crash */
    cu_surface t = { px, 4, 4, 320 };
    cu_resize(big, t); cu_draw(big);
    printf("careui OK\n");
    return 0;
}
