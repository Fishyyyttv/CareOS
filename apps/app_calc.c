/* CareOS v9 -- apps/app_calc.c -- Calculator
 * The arithmetic lives in calc_engine.c (double precision), so 2/3 shows
 * 0.6666666667 instead of the old integer-only 0. This file is built with
 * FP_CFLAGS like the rest of apps/ (see Makefile). */
#include "apps_common.h"
#include "calc_engine.h"
#include "ui.h"
#include "tokens.h"

_Static_assert(sizeof(calc_t) <= sizeof(((window_t *)0)->calc_state),
               "window_t.calc_state too small for calc_t");

static calc_t *calc_of(window_t *w) { return (calc_t *)(void *)w->calc_state; }

void app_calc_init(window_t *w){
    calc_reset(calc_of(w));
    /* The keypad is drawn and hit-tested directly by app_calc_draw/_click. */
}

static void calc_layout(window_t *w, i32 *d_h, i32 *bw, i32 *bh, i32 *pad, i32 *gap) {
    rect_t cr = wm_client_rect(w);
    *pad = 12;
    *gap = 6;
    *d_h = 84;
    *bw = (cr.w - 2 * (*pad) - 3 * (*gap)) / 4;
    *bh = (cr.h - (*pad) - (*d_h) - (*pad) - (*pad) - 4 * (*gap)) / 5;
}

/* CareOS Next: a field for the number (the pending operation above it in the
 * quiet text colour), then a grid of neutral keys. Operators sit a step
 * lighter; only "=" takes the accent, as the main button. */
void app_calc_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    i32 d_h, bw, bh, pad, gap;
    calc_layout(w, &d_h, &bw, &bh, &pad, &gap);
    i32 mx, my; wm_pointer(&mx, &my);

    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);

    rect_t d = rect_make(cr.x + pad, cr.y + pad, cr.w - 2 * pad, d_h);
    gfx_rect_rounded(d.x, d.y, d.w, d.h, TK_R_WINDOW, g_theme->field);
    gfx_rect_rounded_outline(d.x, d.y, d.w, d.h, TK_R_WINDOW, tk_hair2(g_theme->field));
    calc_t *c = calc_of(w);
    if (c->expr[0]) {
        i32 elen = gfx_str_role_width(c->expr, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        gfx_str_role(d.x + d.w - 14 - elen, d.y + 10, c->expr, g_theme->tx3, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    }
    {
        u32 slot = gfx_str_role_width(c->disp, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD) <= d.w - 28 ? 2u : 1u;
        i32 dlen = gfx_str_role_width(c->disp, FONT_ROLE_DISPLAY, slot, FONT_W_BOLD);
        if (dlen > d.w - 28) dlen = d.w - 28;
        gfx_str_role_fit(d.x + d.w - 14 - dlen, d.y + d.h - 12 - gfx_role_line_h(FONT_ROLE_DISPLAY, slot), d.w - 28, c->disp,
                         c->error ? g_theme->error : g_theme->ink, FONT_ROLE_DISPLAY, slot, FONT_W_BOLD);
    }

    const char *labels[] = {"C","+/-","%","/",
                            "7","8","9","x",
                            "4","5","6","-",
                            "1","2","3","+",
                            "0","0",".","="};
    i32 grid_y = cr.y + pad + d_h + pad;
    for (int i = 0; i < 20; i++) {
        i32 col = i % 4, row = i / 4;
        if (i == 17) continue;                         /* "0" is one wide key */
        i32 bx = cr.x + pad + col * (bw + gap);
        i32 by = grid_y + row * (bh + gap);
        i32 kw = i == 16 ? 2 * bw + gap : bw;
        rect_t k = rect_make(bx, by, kw, bh);
        bool primary = (i == 19), op = (col == 3 || i < 3);
        bool hot = rect_contains(k, mx, my);
        u32 bg = primary ? g_theme->ac : (hot ? g_theme->hover2 : (op ? g_theme->card : g_theme->pane));
        u32 fg = primary ? g_theme->ac_ink : (op ? g_theme->ink2 : g_theme->ink);
        gfx_rect_rounded(k.x, k.y, k.w, k.h, TK_R_TILE, bg);
        if (!primary) gfx_rect_rounded_outline(k.x, k.y, k.w, k.h, TK_R_TILE, tk_hair(bg));
        else if (hot) gfx_rect_rounded_blend(k.x, k.y, k.w, k.h, TK_R_TILE, 0xFFFFFF, 20);
        i32 tw = gfx_str_role_width(labels[i], FONT_ROLE_UI, 3, FONT_W_BOLD);
        gfx_str_role(k.x + (k.w - tw) / 2, k.y + (k.h - gfx_role_line_h(FONT_ROLE_UI, 3)) / 2, labels[i], fg, FONT_ROLE_UI, 3, FONT_W_BOLD);
    }
}

void app_calc_click(window_t *w, i32 x, i32 y){
    rect_t cr = wm_client_rect(w);
    i32 d_h, bw, bh, pad, gap;
    calc_layout(w, &d_h, &bw, &bh, &pad, &gap);
    i32 grid_y = cr.y + pad + d_h + pad;  /* absolute grid start */

    /* Engine key for each button, row-major, matching the labels in draw. */
    static const char keys[20] = { 'c','n','%','/',
                                   '7','8','9','*',
                                   '4','5','6','-',
                                   '1','2','3','+',
                                   '0','0','.','=' };
    for (int i = 0; i < 20; i++) {
        i32 col = i % 4, row = i / 4;
        i32 bx = cr.x + pad + col * (bw + gap);
        i32 by = grid_y + row * (bh + gap);
        if (x >= bx && x < bx + bw + (i == 16 ? gap : 0) && y >= by && y < by + bh) {
            calc_key(calc_of(w), keys[i]);
            return;
        }
    }
}

void app_calc_key(window_t *w, char c){
    calc_t *st = calc_of(w);
    if ((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' ||
        c == '*' || c == '/' || c == '%' || c == '=') { calc_key(st, c); return; }
    if (c == 'x' || c == 'X')           { calc_key(st, '*'); return; }
    if (c == '\n')                      { calc_key(st, '='); return; }
    if (c == 'c' || c == 'C' || c == 0x1B) { calc_key(st, 'c'); return; }
    if (c == '\b')                      { calc_key(st, 'b'); return; }
    if (c == 'n' || c == 'N')           { calc_key(st, 'n'); return; }
}

/* -- Clipboard (central Ctrl+C / X / V dispatch, see gui/clipboard.h) ------------ */
bool app_calc_clip_copy(window_t *w, bool cut) {
    calc_t *c = calc_of(w);
    if (c->error || !c->disp[0]) return false;
    bool ok = clip_set_text(c->disp, (u32)kstrlen(c->disp), false);
    if (cut) calc_key(c, 'c');
    return ok;
}

bool app_calc_clip_paste(window_t *w) {
    u32 pl = 0; const char *pt = clip_text(&pl);
    if (!pt || !pl) return false;
    calc_t *c = calc_of(w);
    for (u32 i = 0; i < pl && i < 64; i++) {
        char ch = pt[i];
        if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%')
            calc_key(c, ch);
        else if (ch == 'x' || ch == 'X') calc_key(c, '*');
        /* separators, units and anything else are skipped */
    }
    return true;
}
