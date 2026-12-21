/* CareOS gui/ctxmenu.c -- the shared right-click menu (see ctxmenu.h).
 * Looks like the Files menu: a popover surface, 34 px rows, hairline
 * separators, shortcut hints on the right. */
#include "ctxmenu.h"
#include "tokens.h"

#define CM_W    248
#define CM_PAD  6
#define CM_SEPH 11

typedef struct {
    cm_item_t it[CM_MAX];
    u32       n;
    i32       x, y;
    i32       hi;            /* keyboard highlight, -1 none */
} cm_level_t;

static bool       s_open;
static cm_level_t s_lv[2];   /* 0: the menu, 1: an open submenu */
static i32        s_sub_of = -1;
static cm_pick_fn s_fn;
static void      *s_ctx;
static bool       s_eat_release;  /* the press that opened us must not pick on release */

static i32 level_h(const cm_level_t *l) {
    i32 h = 2 * CM_PAD;
    for (u32 i = 0; i < l->n; i++) h += TK_ROW_H + ((l->it[i].flags & CM_SEP) && i ? CM_SEPH : 0);
    return h;
}
static rect_t level_rect(const cm_level_t *l) { return rect_make(l->x, l->y, CM_W, level_h(l)); }
static rect_t row_rect(const cm_level_t *l, u32 i) {
    i32 y = l->y + CM_PAD;
    for (u32 k = 0; k <= i; k++) {
        if ((l->it[k].flags & CM_SEP) && k) y += CM_SEPH;
        if (k < i) y += TK_ROW_H;
    }
    return rect_make(l->x + CM_PAD, y, CM_W - 2 * CM_PAD, TK_ROW_H);
}
static void clamp_level(cm_level_t *l) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, h = level_h(l);
    if (l->x + CM_W > sw - 4) l->x = sw - 4 - CM_W;
    if (l->y + h > sh - 4)    l->y = sh - 4 - h;
    if (l->x < 4) l->x = 4;
    if (l->y < 4) l->y = 4;
}
static void load(cm_level_t *l, const cm_item_t *items, u32 n, i32 x, i32 y) {
    if (n > CM_MAX) n = CM_MAX;
    for (u32 i = 0; i < n; i++) l->it[i] = items[i];
    l->n = n; l->x = x; l->y = y; l->hi = -1;
    clamp_level(l);
}

void ctxmenu_open(i32 x, i32 y, const cm_item_t *items, u32 n, cm_pick_fn fn, void *ctx) {
    if (!items || !n) return;
    load(&s_lv[0], items, n, x, y);
    s_lv[1].n = 0; s_sub_of = -1;
    s_fn = fn; s_ctx = ctx; s_open = true; s_eat_release = true;
}
void ctxmenu_close(void) { s_open = false; s_lv[1].n = 0; s_sub_of = -1; }
bool ctxmenu_visible(void) { return s_open; }

static void open_sub(u32 i) {
    const cm_item_t *it = &s_lv[0].it[i];
    if (!(it->flags & CM_SUB) || !it->sub || !it->nsub || (it->flags & CM_DISABLED)) { s_lv[1].n = 0; s_sub_of = -1; return; }
    if (s_sub_of == (i32)i && s_lv[1].n) return;
    rect_t r = row_rect(&s_lv[0], i);
    i32 x = s_lv[0].x + CM_W - 4;
    if (x + CM_W > (i32)SCREEN_W - 4) x = s_lv[0].x - CM_W + 4;   /* no room on the right: open left */
    load(&s_lv[1], it->sub, it->nsub, x, r.y - CM_PAD);
    s_sub_of = (i32)i;
}

static void pick(const cm_item_t *it) {
    if (it->flags & (CM_DISABLED | CM_SUB)) return;
    cm_pick_fn fn = s_fn; void *ctx = s_ctx; u16 id = it->id;
    ctxmenu_close();                       /* first: the callback may open another menu */
    if (fn) fn(ctx, id);
}

static void draw_level(const cm_level_t *l, const mouse_t *m, i32 open_row) {
    rect_t r = level_rect(l);
    ui_pop(r);
    for (u32 i = 0; i < l->n; i++) {
        const cm_item_t *it = &l->it[i];
        rect_t row = row_rect(l, i);
        if ((it->flags & CM_SEP) && i) gfx_hline(r.x + 12, row.y - CM_SEPH / 2 - 1, r.w - 24, tk_hair(g_theme->pop));
        bool off = (it->flags & CM_DISABLED) != 0;
        bool hov = !off && ((m && rect_contains(row, m->x, m->y)) || (i32)i == l->hi || (i32)i == open_row);
        if (hov) gfx_rect_rounded(row.x, row.y, row.w, row.h, TK_R_CONTROL, tk_hover(g_theme->pop));
        u32 fg = off ? g_theme->tx3 : (hov ? g_theme->ink : g_theme->dim);
        i32 tx = row.x + 10;
        if (it->glyph != UI_GLYPH_NONE) { ui_glyph(it->glyph, tx, row.y + (row.h - 16) / 2, 16, fg); tx += 26; }
        if (it->flags & CM_CHECK) ui_glyph(UI_GLYPH_CHECK, row.x + row.w - 26, row.y + (row.h - 16) / 2, 16, g_theme->accent);
        i32 ly = gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        i32 right = row.x + row.w - 10;
        if (it->flags & CM_SUB) {
            ui_glyph(UI_GLYPH_CHEVRON_R, right - 14, row.y + (row.h - 14) / 2, 14, fg);
            right -= 20;
        } else if (it->key) {
            i32 kw = gfx_str_role_width(it->key, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            gfx_str_role(right - kw, gfx_role_label_y(row.y, row.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), it->key,
                         g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            right -= kw + 12;
        }
        if (it->label) gfx_str_role_fit(tx, ly, right - tx, it->label, fg, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
}

void ctxmenu_draw(const mouse_t *m) {
    if (!s_open) return;
    draw_level(&s_lv[0], m, s_lv[1].n ? s_sub_of : -1);
    if (s_lv[1].n) draw_level(&s_lv[1], m, -1);
}

static i32 row_at(const cm_level_t *l, i32 x, i32 y) {
    if (!l->n || !rect_contains(level_rect(l), x, y)) return -2;   /* outside the level */
    for (u32 i = 0; i < l->n; i++) if (rect_contains(row_rect(l, i), x, y)) return (i32)i;
    return -1;                                                     /* padding or a separator */
}

bool ctxmenu_handle_mouse(mouse_t *m) {
    if (!s_open) return false;
    i32 r1 = row_at(&s_lv[1], m->x, m->y);
    i32 r0 = row_at(&s_lv[0], m->x, m->y);
    if (r1 == -2 && r0 >= 0) {                  /* hovering the menu: open or close the submenu */
        s_lv[0].hi = -1;
        open_sub((u32)r0);
    }
    bool press = m->left_clicked || m->right_clicked;
    bool release = m->left_released || m->right_released;
    if (release && s_eat_release) { s_eat_release = false; return true; }
    if (press) s_eat_release = false;
    if (press || release) {
        if (r1 >= 0) { pick(&s_lv[1].it[r1]); return true; }
        if (r0 >= 0) {
            if (s_lv[0].it[r0].flags & CM_SUB) { open_sub((u32)r0); return true; }
            if (press || release) { pick(&s_lv[0].it[r0]); return true; }
        }
        if (r0 == -2 && r1 == -2) {             /* elsewhere: close */
            ctxmenu_close();
            return !m->right_clicked;           /* a right press elsewhere may open a new menu */
        }
        return true;
    }
    return r0 != -2 || r1 != -2;                /* hovering us: nothing beneath reacts */
}

static void step(cm_level_t *l, i32 d) {
    if (!l->n) return;
    i32 i = l->hi;
    for (u32 k = 0; k < l->n; k++) {
        i = i < 0 ? (d > 0 ? 0 : (i32)l->n - 1) : (i + d + (i32)l->n) % (i32)l->n;
        if (!(l->it[i].flags & CM_DISABLED)) { l->hi = i; return; }
    }
}

bool ctxmenu_handle_key(char c) {
    if (!s_open) return false;
    u8 k = (u8)c;
    cm_level_t *l = s_lv[1].n && s_lv[1].hi >= 0 ? &s_lv[1] : &s_lv[0];
    if (c == 0x1B) {                                       /* Esc: the submenu first */
        if (s_lv[1].n) { s_lv[1].n = 0; s_sub_of = -1; } else ctxmenu_close();
    } else if (k == KEY_NAV_DOWN) step(l, 1);
    else if (k == KEY_NAV_UP) step(l, -1);
    else if (k == KEY_NAV_RIGHT && l == &s_lv[0] && l->hi >= 0) { open_sub((u32)l->hi); if (s_lv[1].n) step(&s_lv[1], 1); }
    else if (k == KEY_NAV_LEFT && l == &s_lv[1]) { s_lv[1].hi = -1; }
    else if (c == '\n' && l->hi >= 0) {
        if (l == &s_lv[0] && (l->it[l->hi].flags & CM_SUB)) { open_sub((u32)l->hi); if (s_lv[1].n) step(&s_lv[1], 1); }
        else pick(&l->it[l->hi]);
    }
    return true;                                           /* every key goes to the menu while it shows */
}
