/* CareOS v9 -- apps/app_calc.c -- Calculator
 * The arithmetic lives in calc_engine.c (double precision), so 2/3 shows
 * 0.6666666667 instead of the old integer-only 0. This file is built with
 * FP_CFLAGS like the rest of apps/ (see Makefile).
 *
 * CareOS Next "Calculator" frame: the whole body is --pane. A display block
 * (padding 14/18/10, at least 132 px, bottom-aligned) holds the last results
 * (12.5 px --tx3, click one to reuse it), the pending expression (15 px --tx2)
 * and the value (Bricolage). Below, a 4 x 5 grid of 12-radius --card keys with
 * 6 px gaps: operators in the accent tint, "=" in the accent, function keys in
 * --tx2. The engine has no brackets, so the design's ( ) keys are +/- and %. */
#include "apps_common.h"
#include "calc_engine.h"
#include "ui.h"
#include "tokens.h"
#include "font_roles.h"

_Static_assert(sizeof(calc_t) <= sizeof(((window_t *)0)->calc_state),
               "window_t.calc_state too small for calc_t");

static calc_t *calc_of(window_t *w) { return (calc_t *)(void *)w->calc_state; }

/* The tape: the last three "expression = result" lines (w->app_state). */
#define TAPE_N 3
typedef struct { char line[TAPE_N][64]; u32 n; bool done; } calc_tape_t;
static calc_tape_t *tape_of(window_t *w) {
    if (!w->app_state) {
        w->app_state = kmalloc(sizeof(calc_tape_t));
        if (w->app_state) kmemset(w->app_state, 0, sizeof(calc_tape_t));
    }
    return (calc_tape_t *)w->app_state;
}

void app_calc_init(window_t *w){
    calc_reset(calc_of(w));
    /* The keypad is drawn and hit-tested directly by app_calc_draw/_click. */
}

/* ---- text: operators drawn as the design's x, divide and minus marks ----------------
 * '\x02' times, '\x03' divide, '\x05' minus (the font tables are ASCII). */
static i32 op_w(u32 px) { return (i32)px * 7 / 10; }
static void op_mark(char k, i32 x, i32 y, i32 w, i32 mid, u32 px, u32 fg) {
    i32 s = (i32)px * 36 / 100; if (s < 4) s = 4;          /* half-size of the mark */
    i32 cx = x + w / 2, t = px >= 15 ? 2 : 1;
    switch (k) {
    case 2:
        for (i32 i = 0; i < t + 1; i++) { gfx_line(cx - s + i, mid - s, cx + s + i - 1, mid + s - 1, fg); gfx_line(cx - s + i, mid + s - 1, cx + s + i - 1, mid - s, fg); }
        break;
    case 3:
        gfx_rect(cx - s, mid - t / 2, 2 * s, t, fg);
        gfx_circle_fill(cx, mid - s + 1, t, fg); gfx_circle_fill(cx, mid + s - 1, t, fg);
        break;
    case 5: gfx_rect(cx - s, mid - t / 2, 2 * s, t, fg); break;
    case 6: gfx_rect(cx - s, mid - t / 2, 2 * s, t, fg); gfx_rect(cx - t / 2, mid - s, t, 2 * s, fg); break;   /* plus */
    default: break;
    }
    (void)y;
}
static bool is_mark(char c) { return c == 2 || c == 3 || c == 5 || c == 6; }
static i32 rt_width(const char *s, font_role_t r, u32 slot, font_weight_t wt) {
    i32 n = 0; const char *p = s; u32 px = font_role_px((u32)r, slot);
    while (*p) {
        const char *q = p;
        while (*q && !is_mark(*q)) q++;
        if (q > p) n += gfx_str_role_width_n(p, (u32)(q - p), r, slot, wt);
        if (!*q) break;
        n += op_w(px); p = q + 1;
    }
    return n;
}
static void rt_draw(i32 x, i32 y, const char *s, u32 fg, font_role_t r, u32 slot, font_weight_t wt) {
    char seg[80]; const char *p = s; u32 px = font_role_px((u32)r, slot);
    i32 mid = y + gfx_role_baseline(r, slot, wt) - (i32)px * 34 / 100;
    while (*p) {
        const char *q = p;
        while (*q && !is_mark(*q)) q++;
        u32 n = (u32)(q - p); if (n > sizeof seg - 1) n = sizeof seg - 1;
        kmemcpy(seg, p, n); seg[n] = 0;
        if (n) { gfx_str_role(x, y, seg, fg, r, slot, wt); x += gfx_str_role_width(seg, r, slot, wt); }
        if (!*q) break;
        op_mark(*q, x, y, op_w(px), mid, px, fg);
        x += op_w(px); p = q + 1;
    }
}

/* "1440 * 900" -> "1440 \x02 900"; a number gets thousands commas. */
static void pretty_num(const char *in, char *out, u32 cap) {
    u32 o = 0, i = 0;
    if (in[0] == '-') { out[o++] = 5; i = 1; }
    u32 ilen = 0;
    bool sci = false;
    for (u32 k = i; in[k]; k++) if (in[k] == 'e' || in[k] == 'E' || (in[k] < '0' && in[k] != '.') || in[k] > '9') sci = true;
    while (in[i + ilen] >= '0' && in[i + ilen] <= '9') ilen++;
    for (u32 k = 0; in[i] && o + 2 < cap; k++, i++) {
        if (!sci && k < ilen && k && (ilen - k) % 3 == 0) out[o++] = ',';
        out[o++] = in[i];
    }
    out[o] = 0;
}
static void pretty_expr(const char *in, char *out, u32 cap) {
    u32 o = 0;
    for (u32 i = 0; in[i] && o + 1 < cap; i++) {
        char c = in[i];
        bool op = i > 0 && in[i - 1] == ' ' && (in[i + 1] == ' ' || !in[i + 1]);
        if (op && c == '*') c = 2;
        else if (op && c == '/') c = 3;
        else if (op && c == '-') c = 5;
        else if (c == '-' && (i == 0 || in[i - 1] == ' ')) c = 5;          /* a negative number */
        out[o++] = c;
    }
    out[o] = 0;
}

/* ---- keys -------------------------------------------------------------------------- */
enum { K_NUM = 0, K_FN, K_OP, K_EQ };
typedef struct { const char *t; char key; u8 kind; char mark; } ckey_t;
static const ckey_t KEYS[20] = {
    { "C", 'c', K_FN, 0 },  { "+/-", 'n', K_FN, 0 }, { "%", '%', K_FN, 0 },  { "", '/', K_OP, 3 },
    { "7", '7', K_NUM, 0 }, { "8", '8', K_NUM, 0 },  { "9", '9', K_NUM, 0 }, { "", '*', K_OP, 2 },
    { "4", '4', K_NUM, 0 }, { "5", '5', K_NUM, 0 },  { "6", '6', K_NUM, 0 }, { "", '-', K_OP, 5 },
    { "1", '1', K_NUM, 0 }, { "2", '2', K_NUM, 0 },  { "3", '3', K_NUM, 0 }, { "", '+', K_OP, 6 },
    { "0", '0', K_NUM, 0 }, { ".", '.', K_NUM, 0 },  { "", 'b', K_FN, 0 },   { "=", '=', K_EQ, 0 },
};

typedef struct { rect_t disp; rect_t key[20]; rect_t tape[TAPE_N]; u32 ntape; u32 tape_idx[TAPE_N]; } calc_layout_t;

static i32 disp_h(void) { return 132; }

static void calc_layout(window_t *w, calc_layout_t *L) {
    rect_t cr = wm_client_rect(w);
    i32 dh = disp_h();
    L->disp = rect_make(cr.x, cr.y, cr.w, dh);
    i32 gx = cr.x + 10, gy = cr.y + dh + 8, gw = cr.w - 20, gh = cr.y + cr.h - 10 - gy;
    for (i32 i = 0; i < 20; i++) {
        i32 c = i % 4, r = i / 4;
        i32 x0 = gx + c * (gw + 6) / 4, x1 = gx + (c + 1) * (gw + 6) / 4 - 6;
        i32 y0 = gy + r * (gh + 6) / 5, y1 = gy + (r + 1) * (gh + 6) / 5 - 6;
        L->key[i] = rect_make(x0, y0, x1 - x0, y1 - y0);
    }
    L->ntape = 0;
}

/* Backspace mark: a left-pointing tag with an x. */
static void bksp_mark(i32 cx, i32 cy, u32 fg) {
    i32 w = 18, h = 12, x = cx - w / 2, y = cy - h / 2;
    for (i32 t = 0; t < 2; t++) {
        gfx_line(x + t, cy, x + 5 + t, y, fg); gfx_line(x + t, cy, x + 5 + t, y + h, fg);
    }
    gfx_rect(x + 5, y, w - 5, 2, fg); gfx_rect(x + 5, y + h - 1, w - 5, 2, fg); gfx_rect(x + w - 1, y, 2, h + 1, fg);
    i32 ax = x + 10, s = 2;
    for (i32 t = 0; t < 2; t++) { gfx_line(ax - s + t, cy - s - 1, ax + s + t + 1, cy + s, fg); gfx_line(ax - s + t, cy + s, ax + s + t + 1, cy - s - 1, fg); }
}

void app_calc_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    calc_layout_t L; calc_layout(w, &L);
    i32 mx, my; wm_pointer(&mx, &my);
    calc_t *c = calc_of(w);
    calc_tape_t *tp = tape_of(w);

    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->pane);

    /* Display, bottom up: value, expression, then the tape. */
    i32 rx = cr.x + cr.w - 18, maxw = cr.w - 36;
    i32 y = L.disp.y + L.disp.h - 10;
    {
        char v[48];
        if (c->error) kstrcpy(v, "Not a number"); else pretty_num(c->disp, v, sizeof v);
        u32 slot = c->error ? 2u : 3u;
        if (!c->error && rt_width(v, FONT_ROLE_DISPLAY, 3, FONT_W_REGULAR) > maxw) slot = 2;
        i32 lh = gfx_role_line_h(FONT_ROLE_DISPLAY, slot);
        y -= lh;
        i32 vw = rt_width(v, FONT_ROLE_DISPLAY, slot, FONT_W_REGULAR);
        if (vw > maxw) gfx_str_role_fit(cr.x + 18, y, maxw, v, c->error ? g_theme->error : g_theme->ink, FONT_ROLE_DISPLAY, slot, FONT_W_REGULAR);
        else rt_draw(rx - vw, y, v, c->error ? g_theme->error : g_theme->ink, FONT_ROLE_DISPLAY, slot, FONT_W_REGULAR);
    }
    {
        char e[64] = "";
        if (tp && tp->done && tp->n && !c->error) {
            /* the finished sum: "1440 x 900 =" */
            const char *l = tp->line[tp->n - 1], *eq = l;
            while (*eq && !(eq[0] == ' ' && eq[1] == '=')) eq++;
            u32 n = (u32)(eq - l); if (n > 60) n = 60;
            kmemcpy(e, l, n); e[n] = 0; kstrcat(e, " =");
        } else if (c->expr[0]) pretty_expr(c->expr, e, sizeof e);
        i32 lh = gfx_role_line_h(FONT_ROLE_UI, 2); if (lh < 20) lh = 20;
        y -= 3 + lh;
        if (e[0]) {
            i32 ew = rt_width(e, FONT_ROLE_UI, 2, FONT_W_REGULAR);
            if (ew <= maxw) rt_draw(rx - ew, y, e, g_theme->dim, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        }
    }
    if (tp) {
        /* Earlier results: the last two, or the two before the finished one. */
        i32 last = (i32)tp->n - (tp->done ? 2 : 1);
        i32 lh = gfx_role_line_h(FONT_ROLE_UI, 1);
        for (i32 k = last, shown = 0; k >= 0 && shown < 2; k--, shown++) {
            if (y - 3 - lh < cr.y + 14) break;
            y -= 3 + lh;
            const char *l = tp->line[k];
            i32 lw = rt_width(l, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            if (lw > maxw) continue;
            rect_t r = rect_make(rx - lw, y, lw, lh);
            rt_draw(r.x, y, l, rect_contains(r, mx, my) ? g_theme->dim : g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
    }

    /* Keys. */
    for (int i = 0; i < 20; i++) {
        const ckey_t *k = &KEYS[i];
        rect_t r = L.key[i];
        bool hot = rect_contains(r, mx, my);
        u32 bg = g_theme->card, fg = g_theme->ink;
        if (k->kind == K_OP)      { bg = g_theme->ac_soft; fg = g_theme->ac_tx; }
        else if (k->kind == K_EQ) { bg = g_theme->ac; fg = g_theme->ac_ink; }
        else if (hot)             bg = g_theme->hover2;
        if (k->kind == K_FN) fg = g_theme->dim;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, bg);
        if (hot && (k->kind == K_OP || k->kind == K_EQ)) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_WINDOW, CD_WHITE, 18);
        i32 cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        if (k->mark) {
            u32 px = font_role_px(FONT_ROLE_UI, 3);
            op_mark(k->mark, cx - op_w(px) / 2, r.y, op_w(px), cy, px, fg);
        } else if (k->key == 'b') {
            bksp_mark(cx, cy, fg);
        } else {
            u32 slot = k->kind == K_FN ? 2u : 3u;
            i32 tw = gfx_str_role_width(k->t, FONT_ROLE_UI, slot, FONT_W_BOLD);
            gfx_str_role(cx - tw / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, slot, FONT_W_BOLD), k->t, fg, FONT_ROLE_UI, slot, FONT_W_BOLD);
        }
    }
}

/* One key through the engine, keeping the tape. */
static void press(window_t *w, char k) {
    calc_t *c = calc_of(w);
    calc_tape_t *tp = tape_of(w);
    if (k == '=' && c->op && !c->fresh && !c->error && tp) {
        char raw[64], e[64], r[48], line[64];
        ksprintf(raw, "%s %s", c->expr, c->disp);
        pretty_expr(raw, e, sizeof e);
        calc_key(c, '=');
        if (c->error) { tp->done = false; return; }
        pretty_num(c->disp, r, sizeof r);
        ksprintf(line, "%s = %s", e, r);
        if (tp->n == TAPE_N) { for (u32 i = 1; i < TAPE_N; i++) kstrcpy(tp->line[i - 1], tp->line[i]); tp->n--; }
        kstrcpy(tp->line[tp->n++], line);
        tp->done = true;
        return;
    }
    if (tp) tp->done = false;
    calc_key(c, k);
}

/* A tape line clicked: its result becomes the entry. */
static void reuse(window_t *w, const char *line) {
    const char *eq = line;
    while (*eq && !(eq[0] == '=' && eq[1] == ' ')) eq++;
    if (!*eq) return;
    calc_t *c = calc_of(w);
    calc_key(c, 'c');
    bool neg = false;
    for (const char *p = eq + 2; *p; p++) {
        if (*p == 5) neg = true;
        else if ((*p >= '0' && *p <= '9') || *p == '.') calc_key(c, *p);
    }
    if (neg) calc_key(c, 'n');
    tape_of(w)->done = false;
}

void app_calc_click(window_t *w, i32 x, i32 y){
    calc_layout_t L; calc_layout(w, &L);
    for (int i = 0; i < 20; i++)
        if (rect_contains(L.key[i], x, y)) { press(w, KEYS[i].key); return; }
    /* The tape lines, laid out as app_calc_draw does. */
    calc_tape_t *tp = tape_of(w);
    calc_t *c = calc_of(w);
    if (!tp || !tp->n || !rect_contains(L.disp, x, y)) return;
    rect_t cr = wm_client_rect(w);
    i32 maxw = cr.w - 36, yy = L.disp.y + L.disp.h - 10;
    {
        char v[48];
        if (c->error) kstrcpy(v, "Not a number"); else pretty_num(c->disp, v, sizeof v);
        u32 slot = c->error ? 2u : 3u;
        if (!c->error && rt_width(v, FONT_ROLE_DISPLAY, 3, FONT_W_REGULAR) > maxw) slot = 2;
        yy -= gfx_role_line_h(FONT_ROLE_DISPLAY, slot);
    }
    i32 lh2 = gfx_role_line_h(FONT_ROLE_UI, 2); if (lh2 < 20) lh2 = 20;
    yy -= 3 + lh2;
    i32 last = (i32)tp->n - (tp->done ? 2 : 1), lh = gfx_role_line_h(FONT_ROLE_UI, 1);
    for (i32 k = last, shown = 0; k >= 0 && shown < 2; k--, shown++) {
        yy -= 3 + lh;
        if (y >= yy && y < yy + lh) { reuse(w, tp->line[k]); return; }
    }
}

void app_calc_key(window_t *w, char c){
    if ((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' ||
        c == '*' || c == '/' || c == '%' || c == '=') { press(w, c); return; }
    if (c == ',')                       { press(w, '.'); return; }
    if (c == 'x' || c == 'X')           { press(w, '*'); return; }
    if (c == '\n')                      { press(w, '='); return; }
    if (c == 'c' || c == 'C' || c == 0x1B || c == 0x7F) { press(w, 'c'); return; }
    if (c == '\b')                      { press(w, 'b'); return; }
    if (c == 'n' || c == 'N')           { press(w, 'n'); return; }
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
