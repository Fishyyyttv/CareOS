/* careui/careui.c -- CareUI widget toolkit. See careui.h. Freestanding, no heap. */
#include "careui.h"
#include "careui_font.h"

#if defined(__GNUC__)
#define CU_NOLOOPIDIOM __attribute__((optimize("no-tree-loop-distribute-patterns")))
#else
#define CU_NOLOOPIDIOM
#endif

/* ---- tiny libc replacements ------------------------------------------------ */
CU_NOLOOPIDIOM static void cu_zero(void *p, size_t n) { unsigned char *b = p; while (n--) *b++ = 0; }
CU_NOLOOPIDIOM static void cu_move(char *d, const char *s, int n) {
    if (d < s) for (int i = 0; i < n; i++) d[i] = s[i];
    else for (int i = n - 1; i >= 0; i--) d[i] = s[i];
}
static int cu_len(const char *s) { int n = 0; if (s) while (s[n]) n++; return n; }

#if !defined(CAREUI_NO_MEMFUNCS) && defined(__STDC_HOSTED__) && !__STDC_HOSTED__
/* Compilers may still emit calls to these when compiling struct copies. */
CU_NOLOOPIDIOM __attribute__((weak)) void *memset(void *d, int c, size_t n) {
    unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d;
}
CU_NOLOOPIDIOM __attribute__((weak)) void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d;
}
CU_NOLOOPIDIOM __attribute__((weak)) void *memmove(void *d, const void *s, size_t n) {
    unsigned char *p = d; const unsigned char *q = s;
    if (p < q) while (n--) *p++ = *q++; else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
#endif

/* ---- metrics ------------------------------------------------------------------ */
enum {
    BTN_H = 28, FIELD_H = 28, ROW_H = 22, TAB_H = 30, BAR_H = 26, SB_W = 10,
    BOX_SZ = 18, SLIDER_H = 24, KNOB = 16, POP_ROW = 24, POP_PAD = 4,
    R_BTN = 10, R_FIELD = 10, R_CARD = 12
};

/* ---- themes (values from gui/theme.c) ------------------------------------------ */
static const cu_theme th_dark = {
    .ground = 0x0B1020, .surface = 0x151B2E, .surface2 = 0x161C33, .raised = 0x1C2440,
    .track = 0x2E3757, .border = 0x232836, .text = 0xEEF1FA, .dim = 0xB4BBD2, .muted = 0x9AA3BD,
    .primary = 0xFF7A59, .on_primary = 0x2A120A, .accent = 0xFF9A76, .selection = 0x9C3F27,
    .hover = 0x1C2440, .input_bg = 0x161C33, .success = 0x3DD68C, .warning = 0xF5B83D,
    .error = 0xFF5F57, .is_dark = 1
};
static const cu_theme th_light = {
    .ground = 0xE9ECF7, .surface = 0xFFFFFF, .surface2 = 0xF5F6FA, .raised = 0xE1E4EE,
    .track = 0xD5DAE8, .border = 0xD4D7E3, .text = 0x161A2B, .dim = 0x4A5168, .muted = 0x5A6178,
    .primary = 0xFF7A59, .on_primary = 0x2A120A, .accent = 0xE5532E, .selection = 0xFFB49E,
    .hover = 0xE1E4EE, .input_bg = 0xF5F6FA, .success = 0x1FA562, .warning = 0xD98A06,
    .error = 0xE5484D, .is_dark = 0
};
const cu_theme *cu_theme_dark(void) { return &th_dark; }
const cu_theme *cu_theme_light(void) { return &th_light; }

/* ---- colour / pixel helpers ----------------------------------------------------- */
uint32_t cu_mix(uint32_t a, uint32_t b, int t) {
    if (t <= 0) return a & 0xFFFFFF;
    if (t >= 255) return b & 0xFFFFFF;
    uint32_t r = 0;
    for (int s = 0; s <= 16; s += 8) {
        int ca = (int)((a >> s) & 255), cb = (int)((b >> s) & 255);
        r |= (uint32_t)(ca + (cb - ca) * t / 255) << s;
    }
    return r;
}

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int iclamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static cu_rect rect_isect(cu_rect a, cu_rect b) {
    int x0 = imax(a.x, b.x), y0 = imax(a.y, b.y);
    int x1 = imin(a.x + a.w, b.x + b.w), y1 = imin(a.y + a.h, b.y + b.h);
    cu_rect r = { x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0 };
    return r;
}
static int inside(cu_rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static void put_px(cu_ctx *ui, int x, int y, uint32_t c, int alpha) {
    if (!inside(ui->clip, x, y) || alpha <= 0) return;
    uint32_t *p = &ui->surf.px[y * ui->surf.stride + x];
    *p = alpha >= 255 ? (c & 0xFFFFFF) : cu_mix(*p, c, alpha);
}

void cu_blend(cu_ctx *ui, cu_rect r, uint32_t color, int alpha) {
    cu_rect q = rect_isect(rect_isect(r, ui->clip), (cu_rect){ 0, 0, ui->surf.w, ui->surf.h });
    if (alpha <= 0) return;
    for (int y = q.y; y < q.y + q.h; y++) {
        uint32_t *p = &ui->surf.px[y * ui->surf.stride + q.x];
        for (int x = 0; x < q.w; x++)
            p[x] = alpha >= 255 ? (color & 0xFFFFFF) : cu_mix(p[x], color, alpha);
    }
}
void cu_fill(cu_ctx *ui, cu_rect r, uint32_t color) { cu_blend(ui, r, color, 255); }

static int isqrt(int n) {
    int r = 0, bit = 1 << 28;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= r + bit) { n -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* Anti-aliased rounded rectangle; corner coverage from the distance to the
 * corner centre in 1/16 px. */
static void rrect_a(cu_ctx *ui, cu_rect r, int rad, uint32_t color, int alpha) {
    if (r.w <= 0 || r.h <= 0) return;
    rad = imin(rad, imin(r.w, r.h) / 2);
    if (rad <= 0) { cu_blend(ui, r, color, alpha); return; }
    cu_rect vis = rect_isect(r, ui->clip);
    for (int y = vis.y; y < vis.y + vis.h; y++) {
        int ly = y - r.y, dy16 = 0;
        if (ly < rad) dy16 = rad * 16 - (ly * 16 + 8);
        else if (ly >= r.h - rad) dy16 = (ly * 16 + 8) - (r.h - rad) * 16;
        if (dy16 <= 0) { cu_blend(ui, (cu_rect){ r.x, y, r.w, 1 }, color, alpha); continue; }
        cu_blend(ui, (cu_rect){ r.x + rad, y, r.w - 2 * rad, 1 }, color, alpha);
        for (int x = 0; x < rad; x++) {
            int dx16 = rad * 16 - (x * 16 + 8);
            int d = isqrt(dx16 * dx16 + dy16 * dy16);
            int cov = iclamp(rad * 16 - d + 8, 0, 16);
            if (!cov) continue;
            int a = alpha * cov / 16;
            put_px(ui, r.x + x, y, color, a);
            put_px(ui, r.x + r.w - 1 - x, y, color, a);
        }
    }
}
void cu_rrect(cu_ctx *ui, cu_rect r, int radius, uint32_t color) { rrect_a(ui, r, radius, color, 255); }
void cu_rrect_border(cu_ctx *ui, cu_rect r, int radius, uint32_t fill, uint32_t border) {
    rrect_a(ui, r, radius, border, 255);
    rrect_a(ui, (cu_rect){ r.x + 1, r.y + 1, r.w - 2, r.h - 2 }, imax(radius - 1, 0), fill, 255);
}

int cu_text_w(const char *s) { return cu_len(s) * CU_FONT_W; }
void cu_text(cu_ctx *ui, int x, int y, const char *s, uint32_t color) {
    if (!s) return;
    for (; *s; s++, x += CU_FONT_W) {
        unsigned c = (unsigned char)*s;
        if (c < 32 || c > 126) c = '?';
        if (x + CU_FONT_W <= ui->clip.x || x >= ui->clip.x + ui->clip.w) continue;
        const unsigned char *g = cu_font_data[c - 32];
        for (int row = 0; row < CU_FONT_H; row++)
            for (int bit = 0; bit < 8; bit++)
                if (g[row] & (0x80 >> bit)) put_px(ui, x + bit, y + row, color, 255);
    }
}
static void text_in(cu_ctx *ui, cu_rect r, const char *s, uint32_t color, int bold) {
    int y = r.y + (r.h - CU_FONT_H) / 2;
    cu_text(ui, r.x, y, s, color);
    if (bold) cu_text(ui, r.x + 1, y, s, color);
}
static void text_centered(cu_ctx *ui, cu_rect r, const char *s, uint32_t color) {
    int w = cu_text_w(s);
    text_in(ui, (cu_rect){ r.x + (r.w - w) / 2, r.y, w, r.h }, s, color, 0);
}
static void line2(cu_ctx *ui, int x0, int y0, int x1, int y1, uint32_t c) {
    int n = imax(x1 - x0 < 0 ? x0 - x1 : x1 - x0, y1 - y0 < 0 ? y0 - y1 : y1 - y0);
    if (n == 0) n = 1;
    for (int i = 0; i <= n; i++) {
        int x = x0 + (x1 - x0) * i / n, y = y0 + (y1 - y0) * i / n;
        put_px(ui, x, y, c, 255); put_px(ui, x + 1, y, c, 255);
        put_px(ui, x, y + 1, c, 255); put_px(ui, x + 1, y + 1, c, 255);
    }
}

/* ---- tree helpers ----------------------------------------------------------------- */
static int valid(const cu_ctx *ui, int id) { return id >= 0 && id < ui->nw; }
#define W(id) (&ui->w[id])

static int new_widget(cu_ctx *ui, int parent, int kind) {
    if (ui->nw >= CU_MAX_WIDGETS || !valid(ui, parent)) return CU_NONE;
    int id = ui->nw++;
    cu_widget *w = W(id);
    cu_zero(w, sizeof *w);
    w->kind = (uint8_t)kind;
    w->parent = (int16_t)parent; w->first = w->last = w->next = -1;
    cu_widget *p = W(parent);
    if (p->last >= 0) W(p->last)->next = (int16_t)id; else p->first = (int16_t)id;
    p->last = (int16_t)id;
    ui->dirty = 1;
    return id;
}

static int nth_child(const cu_ctx *ui, int id, int n) {
    int c = ui->w[id].first;
    while (c >= 0 && n-- > 0) c = ui->w[c].next;
    return c;
}
static int child_index(const cu_ctx *ui, int id) {
    int p = ui->w[id].parent, i = 0;
    for (int c = ui->w[p].first; c >= 0; c = ui->w[c].next, i++) if (c == id) return i;
    return -1;
}
/* Is this widget (and every ancestor) shown? Tab pages other than the selected one are not. */
static int shown(const cu_ctx *ui, int id) {
    for (int c = id; c >= 0; c = ui->w[c].parent) {
        if (ui->w[c].flags & CU_HIDDEN) return 0;
        int p = ui->w[c].parent;
        if (p >= 0 && ui->w[p].kind == CU_TABS && child_index(ui, c) != ui->w[p].sel) return 0;
    }
    return 1;
}
static int disabled(const cu_ctx *ui, int id) {
    for (int c = id; c >= 0; c = ui->w[c].parent) if (ui->w[c].flags & CU_DISABLED) return 1;
    return 0;
}

/* ---- init ---------------------------------------------------------------------------- */
void cu_init(cu_ctx *ui, cu_surface s, const cu_theme *t) {
    cu_zero(ui, sizeof *ui);
    ui->surf = s;
    ui->theme = t ? t : &th_dark;
    ui->clip = (cu_rect){ 0, 0, s.w, s.h };
    ui->focus = ui->hover = ui->pressed = ui->captured = CU_NONE;
    ui->open_menu = -1;
    ui->popup.menu = -1;
    ui->last_click_widget = CU_NONE;
    cu_widget *root = W(0);
    root->kind = CU_VBOX; root->parent = -1; root->first = root->last = root->next = -1;
    root->pad = 12; root->gap = 8;
    ui->nw = 1;
    ui->dirty = 1;
}
void cu_resize(cu_ctx *ui, cu_surface s) { ui->surf = s; ui->clip = (cu_rect){ 0, 0, s.w, s.h }; ui->dirty = 1; }
void cu_set_theme(cu_ctx *ui, const cu_theme *t) { if (t) { ui->theme = t; ui->dirty = 1; } }
int cu_root(cu_ctx *ui) { (void)ui; return 0; }

/* ---- constructors ---------------------------------------------------------------------- */
int cu_vbox(cu_ctx *ui, int p) { int id = new_widget(ui, p, CU_VBOX); if (id >= 0) { W(id)->gap = 8; } return id; }
int cu_hbox(cu_ctx *ui, int p) { int id = new_widget(ui, p, CU_HBOX); if (id >= 0) { W(id)->gap = 8; } return id; }
int cu_spacer(cu_ctx *ui, int p) { int id = new_widget(ui, p, CU_SPACER); if (id >= 0) W(id)->weight = 1; return id; }
int cu_label(cu_ctx *ui, int p, const char *text) {
    int id = new_widget(ui, p, CU_LABEL);
    if (id >= 0) W(id)->text = text;
    return id;
}
int cu_button(cu_ctx *ui, int p, const char *text, cu_button_kind kind) {
    int id = new_widget(ui, p, CU_BUTTON);
    if (id >= 0) { W(id)->text = text; W(id)->style = (uint8_t)kind; W(id)->flags |= CU_FOCUSABLE; }
    return id;
}
int cu_textfield(cu_ctx *ui, int p, char *buf, int cap) {
    int id = new_widget(ui, p, CU_TEXTFIELD);
    if (id < 0) return id;
    cu_widget *w = W(id);
    w->buf = buf; w->cap = cap; w->flags |= CU_FOCUSABLE;
    if (buf && cap > 0) { buf[cap - 1] = '\0'; w->len = cu_len(buf); w->cursor = w->len; }
    return id;
}
int cu_checkbox(cu_ctx *ui, int p, const char *text, int checked) {
    int id = new_widget(ui, p, CU_CHECKBOX);
    if (id >= 0) { W(id)->text = text; W(id)->value = checked ? 1 : 0; W(id)->flags |= CU_FOCUSABLE; }
    return id;
}
int cu_slider(cu_ctx *ui, int p, int vmin, int vmax, int value) {
    int id = new_widget(ui, p, CU_SLIDER);
    if (id < 0) return id;
    cu_widget *w = W(id);
    if (vmax <= vmin) vmax = vmin + 1;
    w->vmin = vmin; w->vmax = vmax; w->value = iclamp(value, vmin, vmax);
    w->step = imax(1, (vmax - vmin) / 20);
    w->flags |= CU_FOCUSABLE;
    return id;
}
int cu_list(cu_ctx *ui, int p, const char *const *items, int count) {
    int id = new_widget(ui, p, CU_LIST);
    if (id < 0) return id;
    W(id)->items = items; W(id)->count = count; W(id)->sel = count ? 0 : -1;
    W(id)->flags |= CU_FOCUSABLE; W(id)->weight = 1;
    return id;
}
int cu_tabs(cu_ctx *ui, int p, const char *const *labels, int count) {
    int id = new_widget(ui, p, CU_TABS);
    if (id < 0) return id;
    W(id)->items = labels; W(id)->count = count; W(id)->flags |= CU_FOCUSABLE; W(id)->weight = 1;
    W(id)->pad = 12;
    return id;
}
int cu_menubar(cu_ctx *ui, int p) {
    int id = new_widget(ui, p, CU_MENUBAR);
    if (id >= 0) { W(id)->flags |= CU_FOCUSABLE; W(id)->sel = -1; }
    return id;
}
int cu_menubar_add(cu_ctx *ui, int bar, const char *title, const char *const *items, int n) {
    if (!valid(ui, bar) || W(bar)->kind != CU_MENUBAR || ui->nmenus >= CU_MAX_MENUS) return CU_NONE;
    int i = ui->nmenus++;
    ui->menus[i].bar = bar; ui->menus[i].title = title; ui->menus[i].items = items; ui->menus[i].n = n;
    W(bar)->count++;
    ui->dirty = 1;
    return i;
}
int cu_scroll(cu_ctx *ui, int p) {
    int id = new_widget(ui, p, CU_SCROLL);
    if (id >= 0) W(id)->weight = 1;
    return id;
}

/* ---- properties --------------------------------------------------------------------------- */
#define SETTER_GUARD if (!valid(ui, id)) return
void cu_on_change(cu_ctx *ui, int id, cu_cb cb, void *ud) { SETTER_GUARD; W(id)->on_change = cb; W(id)->ud = ud; }
void cu_on_activate(cu_ctx *ui, int id, cu_cb cb, void *ud) { SETTER_GUARD; W(id)->on_activate = cb; W(id)->ud = ud; }
void cu_on_quit(cu_ctx *ui, int (*cb)(cu_ctx *, void *), void *ud) { ui->on_quit = cb; ui->on_quit_ud = ud; }
void cu_set_size(cu_ctx *ui, int id, int mw, int mh) { SETTER_GUARD; W(id)->min_w = (int16_t)mw; W(id)->min_h = (int16_t)mh; ui->dirty = 1; }
void cu_set_weight(cu_ctx *ui, int id, int wt) { SETTER_GUARD; W(id)->weight = (int8_t)wt; ui->dirty = 1; }
void cu_set_padding(cu_ctx *ui, int id, int pad, int gap) { SETTER_GUARD; W(id)->pad = (uint8_t)pad; W(id)->gap = (uint8_t)gap; ui->dirty = 1; }
void cu_set_flags(cu_ctx *ui, int id, unsigned set, unsigned clear) {
    SETTER_GUARD; W(id)->flags = (uint8_t)((W(id)->flags | set) & ~clear); ui->dirty = 1;
}
void cu_set_style(cu_ctx *ui, int id, int style) { SETTER_GUARD; W(id)->style = (uint8_t)style; ui->dirty = 1; }
void cu_set_text(cu_ctx *ui, int id, const char *t) { SETTER_GUARD; W(id)->text = t; ui->dirty = 1; }
void cu_set_items(cu_ctx *ui, int id, const char *const *items, int count) {
    SETTER_GUARD;
    cu_widget *w = W(id);
    w->items = items; w->count = count; w->scroll = 0;
    if (w->sel >= count) w->sel = count - 1;
    if (w->sel < 0 && count && w->kind == CU_LIST) w->sel = 0;
    ui->dirty = 1;
}
void cu_set_value(cu_ctx *ui, int id, int v) {
    SETTER_GUARD;
    cu_widget *w = W(id);
    switch (w->kind) {
    case CU_SLIDER: w->value = iclamp(v, w->vmin, w->vmax); break;
    case CU_CHECKBOX: w->value = v ? 1 : 0; break;
    case CU_LIST: case CU_TABS: w->sel = w->count ? iclamp(v, 0, w->count - 1) : -1; break;
    default: w->value = v; break;
    }
    ui->dirty = 1;
}
int cu_get_value(const cu_ctx *ui, int id) {
    if (!valid(ui, id)) return 0;
    const cu_widget *w = &ui->w[id];
    return (w->kind == CU_LIST || w->kind == CU_TABS) ? w->sel : w->value;
}
const char *cu_get_text(const cu_ctx *ui, int id) {
    if (!valid(ui, id)) return "";
    const cu_widget *w = &ui->w[id];
    return w->kind == CU_TEXTFIELD && w->buf ? w->buf : (w->text ? w->text : "");
}
void cu_set_enabled(cu_ctx *ui, int id, int e) { cu_set_flags(ui, id, e ? 0 : CU_DISABLED, e ? CU_DISABLED : 0); }
void cu_set_visible(cu_ctx *ui, int id, int v) { cu_set_flags(ui, id, v ? 0 : CU_HIDDEN, v ? CU_HIDDEN : 0); }
int cu_menu_picked(const cu_ctx *ui, int bar, int *item) {
    if (!valid(ui, bar)) return -1;
    if (item) *item = ui->w[bar].aux;
    return ui->w[bar].sel;
}

/* ---- layout ------------------------------------------------------------------------------------- */
static int menu_title_w(const cu_menudef *m) { return cu_text_w(m->title) + 24; }

static void measure(cu_ctx *ui, int id, int *pw, int *ph) {
    cu_widget *w = W(id);
    int cw = 0, ch = 0;
    switch (w->kind) {
    case CU_LABEL: cw = cu_text_w(w->text); ch = CU_FONT_H + 6; break;
    case CU_BUTTON: cw = cu_text_w(w->text) + 32; ch = BTN_H; break;
    case CU_TEXTFIELD: cw = 180; ch = FIELD_H; break;
    case CU_CHECKBOX: cw = BOX_SZ + 10 + cu_text_w(w->text); ch = BOX_SZ + 6; break;
    case CU_SLIDER: cw = 160; ch = SLIDER_H; break;
    case CU_LIST: {
        for (int i = 0; i < w->count; i++) cw = imax(cw, cu_text_w(w->items[i]));
        cw += 28; ch = imin(w->count, 6) * ROW_H + 8;
        break;
    }
    case CU_MENUBAR: {
        for (int i = 0; i < ui->nmenus; i++) if (ui->menus[i].bar == id) cw += menu_title_w(&ui->menus[i]);
        ch = BAR_H; cw += 8;
        break;
    }
    case CU_SPACER: break;
    case CU_SCROLL: {
        int c = w->first;
        if (c >= 0 && shown(ui, c)) { int a, b; measure(ui, c, &a, &b); cw = a + SB_W; ch = imin(b, 200); }
        break;
    }
    case CU_TABS: {
        int tw = 8;
        for (int i = 0; i < w->count; i++) tw += cu_text_w(w->items[i]) + 32;
        cw = tw;
        for (int c = w->first; c >= 0; c = ui->w[c].next) {
            int a, b; measure(ui, c, &a, &b);
            cw = imax(cw, a + 2 * w->pad); ch = imax(ch, b + 2 * w->pad + TAB_H);
        }
        if (!ch) ch = TAB_H + 24;
        break;
    }
    default: {                                           /* boxes */
        int vert = w->kind == CU_VBOX, n = 0, main = 0, cross = 0;
        for (int c = w->first; c >= 0; c = ui->w[c].next) {
            if (ui->w[c].flags & CU_HIDDEN) continue;
            int a, b; measure(ui, c, &a, &b);
            main += vert ? b : a; cross = imax(cross, vert ? a : b); n++;
        }
        if (n) main += w->gap * (n - 1);
        cw = (vert ? cross : main) + 2 * w->pad; ch = (vert ? main : cross) + 2 * w->pad;
    }
    }
    *pw = imax(cw, w->min_w); *ph = imax(ch, w->min_h);
}

static void arrange(cu_ctx *ui, int id, cu_rect r);

static void arrange_box(cu_ctx *ui, int id, cu_rect r) {
    cu_widget *w = W(id);
    int vert = w->kind == CU_VBOX;
    cu_rect in = { r.x + w->pad, r.y + w->pad, imax(r.w - 2 * w->pad, 0), imax(r.h - 2 * w->pad, 0) };
    int n = 0, sum = 0, wt = 0;
    for (int c = w->first; c >= 0; c = ui->w[c].next) {
        if (ui->w[c].flags & CU_HIDDEN) continue;
        int a, b; measure(ui, c, &a, &b);
        sum += vert ? b : a; n++;
        if (ui->w[c].weight > 0) wt += ui->w[c].weight;
    }
    int avail = (vert ? in.h : in.w) - sum - (n ? w->gap * (n - 1) : 0);
    int pos = vert ? in.y : in.x, wleft = wt, aleft = avail > 0 ? avail : 0;
    for (int c = w->first; c >= 0; c = ui->w[c].next) {
        cu_widget *cw = &ui->w[c];
        if (cw->flags & CU_HIDDEN) { cw->r = (cu_rect){ 0, 0, 0, 0 }; continue; }
        int a, b; measure(ui, c, &a, &b);
        int main = vert ? b : a, cross = vert ? in.w : in.h;
        if (cw->weight > 0 && wt > 0) {
            int share = aleft * cw->weight / wleft;
            main += share; aleft -= share; wleft -= cw->weight;
        }
        if (cw->flags & CU_NOFILL) cross = imin(cross, vert ? a : b);
        cu_rect cr = vert ? (cu_rect){ in.x, pos, cross, main } : (cu_rect){ pos, in.y, main, cross };
        arrange(ui, c, cr);
        pos += main + w->gap;
    }
}

static void arrange(cu_ctx *ui, int id, cu_rect r) {
    cu_widget *w = W(id);
    w->r = r;
    switch (w->kind) {
    case CU_VBOX: case CU_HBOX: arrange_box(ui, id, r); break;
    case CU_TABS: {
        int sel = w->sel, i = 0;
        cu_rect page = { r.x + w->pad, r.y + TAB_H + w->pad, imax(r.w - 2 * w->pad, 0), imax(r.h - TAB_H - 2 * w->pad, 0) };
        for (int c = w->first; c >= 0; c = ui->w[c].next, i++) {
            if (i == sel) arrange(ui, c, page); else ui->w[c].r = (cu_rect){ 0, 0, 0, 0 };
        }
        break;
    }
    case CU_SCROLL: {
        int c = w->first;
        if (c < 0) break;
        int a, b; measure(ui, c, &a, &b);
        int bar = b > r.h;
        int vw = r.w - (bar ? SB_W : 0);
        w->aux = imax(b, r.h);                                /* content height */
        w->scroll = iclamp(w->scroll, 0, imax(w->aux - r.h, 0));
        arrange(ui, c, (cu_rect){ r.x, r.y - w->scroll, vw, w->aux });
        break;
    }
    default: break;
    }
}

void cu_layout(cu_ctx *ui) {
    arrange(ui, 0, (cu_rect){ 0, 0, ui->surf.w, ui->surf.h });
}

/* ---- drawing -------------------------------------------------------------------------------------- */
static cu_rect scroll_view(const cu_widget *w) { return w->r; }
static int scroll_bar_on(const cu_widget *w) { return w->aux > w->r.h; }

static uint32_t hover_mix(const cu_theme *t, uint32_t c, int hot, int pressed) {
    if (pressed) return cu_mix(c, t->is_dark ? 0x000000 : 0x000000, 40);
    if (hot) return cu_mix(c, 0xFFFFFF, t->is_dark ? 28 : 36);
    return c;
}

static void focus_ring(cu_ctx *ui, cu_rect r, int rad) {
    rrect_a(ui, (cu_rect){ r.x - 2, r.y - 2, r.w + 4, r.h + 4 }, rad + 2, ui->theme->primary, 255);
}

static void draw_scrollbar(cu_ctx *ui, cu_rect view, int content, int scroll) {
    const cu_theme *t = ui->theme;
    cu_rect tr = { view.x + view.w - SB_W + 3, view.y + 2, 4, view.h - 4 };
    rrect_a(ui, tr, 2, t->track, 255);
    int th = imax(tr.h * view.h / imax(content, 1), 16);
    int range = imax(content - view.h, 1);
    int ty = tr.y + (tr.h - th) * scroll / range;
    rrect_a(ui, (cu_rect){ tr.x, ty, 4, th }, 2, t->muted, 255);
}

static void menu_title_rect(const cu_ctx *ui, int bar, int idx, cu_rect *out) {
    const cu_widget *b = &ui->w[bar];
    int x = b->r.x + 4;
    for (int i = 0; i < ui->nmenus; i++) {
        if (ui->menus[i].bar != bar) continue;
        int tw = menu_title_w(&ui->menus[i]);
        if (i == idx) { *out = (cu_rect){ x, b->r.y + 2, tw, b->r.h - 4 }; return; }
        x += tw;
    }
    *out = (cu_rect){ 0, 0, 0, 0 };
}

static void draw_widget(cu_ctx *ui, int id);

static void draw_children(cu_ctx *ui, int id) {
    for (int c = ui->w[id].first; c >= 0; c = ui->w[c].next) draw_widget(ui, c);
}

static void draw_widget(cu_ctx *ui, int id) {
    cu_widget *w = W(id);
    const cu_theme *t = ui->theme;
    if (w->flags & CU_HIDDEN) return;
    cu_rect saved = ui->clip;
    int dis = disabled(ui, id);
    int hot = ui->hover == id && !dis, down = ui->pressed == id && hot;
    int focused = ui->focus == id && !dis;
    cu_rect r = w->r;
    ui->clip = rect_isect(saved, (cu_rect){ r.x - 3, r.y - 3, r.w + 6, r.h + 6 });   /* leave room for the focus ring */
    if (ui->clip.w <= 0 || ui->clip.h <= 0) { ui->clip = saved; return; }

    switch (w->kind) {
    case CU_VBOX: case CU_HBOX: ui->clip = saved; draw_children(ui, id); return;
    case CU_SPACER: break;
    case CU_LABEL: {
        ui->clip = rect_isect(saved, r);
        uint32_t c = w->style == CU_LABEL_DIM ? t->dim : t->text;
        text_in(ui, r, w->text, dis ? t->muted : c, w->style == CU_LABEL_HEADING);
        break;
    }
    case CU_BUTTON: {
        uint32_t fill, fg, border = 0;
        int has_border = 0;
        if (w->style == CU_BTN_PRIMARY) { fill = t->primary; fg = t->on_primary; }
        else if (w->style == CU_BTN_DANGER) { fill = t->error; fg = 0xFFFFFF; }
        else if (w->style == CU_BTN_GHOST) { fill = hot ? t->hover : t->ground; fg = t->text; }
        else { fill = t->raised; fg = t->text; border = t->border; has_border = 1; }
        if (w->style != CU_BTN_GHOST) fill = hover_mix(t, fill, hot, down);
        else if (down) fill = cu_mix(t->hover, 0x000000, 30);
        if (dis) { fill = cu_mix(t->raised, t->ground, 100); fg = t->muted; }
        if (focused) focus_ring(ui, r, R_BTN);
        if (w->style == CU_BTN_GHOST && !hot && !down) { /* transparent */ }
        else if (has_border && !dis) cu_rrect_border(ui, r, R_BTN, fill, border);
        else cu_rrect(ui, r, R_BTN, fill);
        ui->clip = rect_isect(saved, r);
        text_centered(ui, (cu_rect){ r.x, r.y + (down ? 1 : 0), r.w, r.h }, w->text, fg);
        break;
    }
    case CU_TEXTFIELD: {
        int vis = imax((r.w - 20) / CU_FONT_W, 1);
        if (w->cursor < w->scroll) w->scroll = w->cursor;
        if (w->cursor > w->scroll + vis) w->scroll = w->cursor - vis;
        if (focused) focus_ring(ui, r, R_FIELD);
        cu_rrect_border(ui, r, R_FIELD, dis ? t->ground : t->input_bg, focused ? t->primary : t->border);
        ui->clip = rect_isect(saved, (cu_rect){ r.x + 8, r.y, r.w - 16, r.h });
        char tmp[96]; int n = 0;
        for (int i = w->scroll; i < w->len && n < 95 && n <= vis; i++)
            tmp[n++] = (w->flags & CU_PASSWORD) ? '*' : w->buf[i];
        tmp[n] = '\0';
        int ty = r.y + (r.h - CU_FONT_H) / 2;
        cu_text(ui, r.x + 10, ty, tmp, dis ? t->muted : t->text);
        if (focused && ui->blink == 0) {
            int cx = r.x + 10 + (w->cursor - w->scroll) * CU_FONT_W;
            cu_fill(ui, (cu_rect){ cx, ty - 1, 2, CU_FONT_H + 2 }, t->primary);
        }
        break;
    }
    case CU_CHECKBOX: {
        cu_rect b = { r.x + 2, r.y + (r.h - BOX_SZ) / 2, BOX_SZ, BOX_SZ };
        if (focused) focus_ring(ui, b, 6);
        if (w->value) cu_rrect(ui, b, 6, dis ? t->muted : hover_mix(t, t->primary, hot, down));
        else cu_rrect_border(ui, b, 6, hot ? t->hover : t->input_bg, t->border);
        if (w->value) {
            line2(ui, b.x + 4, b.y + 9, b.x + 8, b.y + 13, t->on_primary);
            line2(ui, b.x + 8, b.y + 13, b.x + 14, b.y + 5, t->on_primary);
        }
        ui->clip = rect_isect(saved, r);
        text_in(ui, (cu_rect){ r.x + BOX_SZ + 10, r.y, r.w - BOX_SZ - 10, r.h }, w->text, dis ? t->muted : t->text, 0);
        break;
    }
    case CU_SLIDER: {
        int ty = r.y + r.h / 2 - 3, tw = r.w - KNOB;
        int pos = (w->vmax > w->vmin) ? tw * (w->value - w->vmin) / (w->vmax - w->vmin) : 0;
        rrect_a(ui, (cu_rect){ r.x + KNOB / 2, ty, tw, 6 }, 3, t->track, 255);
        rrect_a(ui, (cu_rect){ r.x + KNOB / 2, ty, pos, 6 }, 3, dis ? t->muted : t->primary, 255);
        cu_rect k = { r.x + pos, r.y + (r.h - KNOB) / 2, KNOB, KNOB };
        if (focused) focus_ring(ui, k, KNOB / 2);
        cu_rrect_border(ui, k, KNOB / 2, t->is_dark ? 0xEEF1FA : 0xFFFFFF, hot || down ? t->primary : t->border);
        break;
    }
    case CU_LIST: {
        if (focused) focus_ring(ui, r, R_CARD);
        cu_rrect_border(ui, r, R_CARD, t->surface, focused ? t->primary : t->border);
        int rows = imax((r.h - 8) / ROW_H, 1);
        w->scroll = iclamp(w->scroll, 0, imax(w->count - rows, 0));
        ui->clip = rect_isect(saved, (cu_rect){ r.x + 1, r.y + 4, r.w - 2, r.h - 8 });
        for (int i = 0; i < rows && w->scroll + i < w->count; i++) {
            int idx = w->scroll + i;
            cu_rect rr = { r.x + 4, r.y + 4 + i * ROW_H, r.w - 8 - (w->count > rows ? SB_W - 2 : 0), ROW_H };
            int sel = idx == w->sel;
            if (sel) cu_rrect(ui, rr, 8, focused ? t->primary : t->selection);
            text_in(ui, (cu_rect){ rr.x + 10, rr.y, rr.w - 14, rr.h }, w->items[idx],
                    sel ? (focused ? t->on_primary : t->text) : (dis ? t->muted : t->text), 0);
        }
        if (w->count > rows) draw_scrollbar(ui, (cu_rect){ r.x, r.y + 4, r.w, r.h - 8 }, w->count * ROW_H, w->scroll * ROW_H);
        break;
    }
    case CU_TABS: {
        int x = r.x + 4;
        rrect_a(ui, (cu_rect){ r.x, r.y, r.w, TAB_H }, R_BTN, t->surface2, 255);
        for (int i = 0; i < w->count; i++) {
            int tw = cu_text_w(w->items[i]) + 32;
            cu_rect tr = { x, r.y + 3, tw, TAB_H - 6 };
            int sel = i == w->sel;
            if (sel) {
                if (focused) focus_ring(ui, tr, 8);
                cu_rrect(ui, tr, 8, t->primary);
            }
            text_centered(ui, tr, w->items[i], sel ? t->on_primary : t->dim);
            x += tw;
        }
        cu_rect body = { r.x, r.y + TAB_H + 4, r.w, imax(r.h - TAB_H - 4, 0) };
        cu_rrect_border(ui, body, R_CARD, t->surface, t->border);
        ui->clip = saved;
        { int i = 0; for (int c = w->first; c >= 0; c = ui->w[c].next, i++) if (i == w->sel) draw_widget(ui, c); }
        return;
    }
    case CU_MENUBAR: {
        rrect_a(ui, r, 8, t->surface2, 255);
        for (int i = 0; i < ui->nmenus; i++) {
            if (ui->menus[i].bar != id) continue;
            cu_rect tr; menu_title_rect(ui, id, i, &tr);
            int open = ui->open_menu == i && ui->popup.active;
            if (open || (focused && w->sel == i)) cu_rrect(ui, tr, 7, open ? t->primary : t->hover);
            text_centered(ui, tr, ui->menus[i].title, open ? t->on_primary : t->text);
        }
        break;
    }
    case CU_SCROLL: {
        ui->clip = rect_isect(saved, scroll_view(w));
        draw_children(ui, id);
        ui->clip = rect_isect(saved, r);
        if (scroll_bar_on(w)) draw_scrollbar(ui, r, w->aux, w->scroll);
        ui->clip = saved;
        return;
    }
    default: break;
    }
    ui->clip = saved;
}

static void draw_popup(cu_ctx *ui) {
    if (!ui->popup.active) return;
    const cu_theme *t = ui->theme;
    cu_rect r = { ui->popup.x, ui->popup.y, ui->popup.w, ui->popup.h };
    ui->clip = (cu_rect){ 0, 0, ui->surf.w, ui->surf.h };
    for (int i = 4; i >= 1; i--)                               /* soft drop shadow */
        rrect_a(ui, (cu_rect){ r.x - i + 2, r.y - i + 6, r.w + 2 * i - 4, r.h + 2 * i - 2 }, R_CARD + i, 0x000000, t->is_dark ? 22 : 12);
    cu_rrect_border(ui, r, R_CARD, t->raised, t->border);
    for (int i = 0; i < ui->popup.n; i++) {
        cu_rect rr = { r.x + POP_PAD, r.y + POP_PAD + i * POP_ROW, r.w - 2 * POP_PAD, POP_ROW };
        int hot = i == ui->popup.hot;
        if (hot) cu_rrect(ui, rr, 8, t->primary);
        text_in(ui, (cu_rect){ rr.x + 10, rr.y, rr.w - 14, rr.h }, ui->popup.items[i], hot ? t->on_primary : t->text, 0);
    }
}

void cu_draw(cu_ctx *ui) {
    cu_layout(ui);
    /* Keep the focused widget visible inside scroll views. Done after layout. */
    ui->clip = (cu_rect){ 0, 0, ui->surf.w, ui->surf.h };
    cu_fill(ui, ui->clip, ui->theme->ground);
    draw_widget(ui, 0);
    draw_popup(ui);
    ui->clip = (cu_rect){ 0, 0, ui->surf.w, ui->surf.h };
    ui->dirty = 0;
}

/* ---- hit testing & focus ----------------------------------------------------------------------------- */
static int hit(cu_ctx *ui, int id, int x, int y) {
    cu_widget *w = W(id);
    if ((w->flags & CU_HIDDEN) || !inside(w->r, x, y)) return CU_NONE;
    if (w->kind == CU_TABS) {
        if (y < w->r.y + TAB_H) return id;
        int c = nth_child(ui, id, w->sel);
        if (c >= 0) { int h = hit(ui, c, x, y); if (h >= 0) return h; }
        return id;
    }
    if (w->kind == CU_SCROLL) {
        cu_rect vr = scroll_view(w);
        if (inside(vr, x, y) && !(scroll_bar_on(w) && x >= vr.x + vr.w - SB_W)) {
            int c = w->first;
            if (c >= 0) { int h = hit(ui, c, x, y); if (h >= 0) return h; }
        }
        return id;
    }
    int best = CU_NONE;
    for (int c = w->first; c >= 0; c = ui->w[c].next) { int h = hit(ui, c, x, y); if (h >= 0) best = h; }
    return best >= 0 ? best : id;
}

static int focusable(const cu_ctx *ui, int id) {
    const cu_widget *w = &ui->w[id];
    return (w->flags & CU_FOCUSABLE) && shown(ui, id) && !disabled(ui, id) &&
           !(w->kind == CU_MENUBAR && w->count == 0);
}

static void ensure_visible(cu_ctx *ui, int id) {
    for (int p = ui->w[id].parent; p >= 0; p = ui->w[p].parent) {
        cu_widget *s = W(p);
        if (s->kind != CU_SCROLL) continue;
        cu_rect r = ui->w[id].r;
        if (r.y < s->r.y) s->scroll -= s->r.y - r.y + 4;
        else if (r.y + r.h > s->r.y + s->r.h) s->scroll += r.y + r.h - (s->r.y + s->r.h) + 4;
        s->scroll = imax(s->scroll, 0);
        cu_layout(ui);
    }
}

void cu_focus(cu_ctx *ui, int id) {
    if (id != CU_NONE && (!valid(ui, id) || !focusable(ui, id))) return;
    if (ui->focus != id) { ui->focus = id; ui->dirty = 1; ui->blink = 0; }
    if (id >= 0) ensure_visible(ui, id);
}
int cu_focus_get(const cu_ctx *ui) { return ui->focus; }

void cu_focus_next(cu_ctx *ui, int dir) {
    int n = ui->nw;
    int start = ui->focus >= 0 ? ui->focus : (dir > 0 ? -1 : n);
    /* creation order is tree order for widgets created depth-first, which is the
       normal construction pattern; walk it with wrap-around. */
    for (int i = 1; i <= n; i++) {
        int c = ((start + dir * i) % n + n) % n;
        if (focusable(ui, c)) { cu_focus(ui, c); return; }
    }
}

/* ---- popups ---------------------------------------------------------------------------------------------- */
static void popup_place(cu_ctx *ui, const char *const *items, int n, int x, int y) {
    int mw = 0;
    for (int i = 0; i < n; i++) mw = imax(mw, cu_text_w(items[i]));
    ui->popup.w = mw + 36; ui->popup.h = n * POP_ROW + 2 * POP_PAD;
    ui->popup.x = iclamp(x, 0, imax(ui->surf.w - ui->popup.w, 0));
    ui->popup.y = iclamp(y, 0, imax(ui->surf.h - ui->popup.h, 0));
    ui->popup.items = items; ui->popup.n = n; ui->popup.hot = n ? 0 : -1; ui->popup.active = 1;
    ui->dirty = 1;
}
void cu_popup(cu_ctx *ui, const char *const *items, int n, int x, int y,
              void (*cb)(cu_ctx *, int, void *), void *ud) {
    if (n <= 0) return;
    popup_place(ui, items, n, x, y);
    ui->popup.cb = cb; ui->popup.ud = ud; ui->popup.bar = CU_NONE; ui->popup.menu = -1;
    ui->open_menu = -1;
}
void cu_popup_close(cu_ctx *ui) {
    if (!ui->popup.active) return;
    ui->popup.active = 0; ui->open_menu = -1; ui->popup.menu = -1; ui->dirty = 1;
}
static void open_menu(cu_ctx *ui, int bar, int idx) {
    cu_rect tr; menu_title_rect(ui, bar, idx, &tr);
    popup_place(ui, ui->menus[idx].items, ui->menus[idx].n, tr.x, tr.y + tr.h + 2);
    ui->popup.cb = 0; ui->popup.bar = bar; ui->popup.menu = idx; ui->open_menu = idx;
}
static void popup_pick(cu_ctx *ui, int item) {
    if (item < 0 || item >= ui->popup.n) return;
    int bar = ui->popup.bar, menu = ui->popup.menu;
    void (*cb)(cu_ctx *, int, void *) = ui->popup.cb;
    void *ud = ui->popup.ud;
    cu_popup_close(ui);
    if (bar >= 0) {
        cu_widget *b = W(bar);
        b->sel = menu; b->aux = item;
        if (b->on_activate) b->on_activate(ui, bar, b->ud);
    } else if (cb) cb(ui, item, ud);
}
static int popup_item_at(const cu_ctx *ui, int x, int y) {
    if (x < ui->popup.x + POP_PAD || x >= ui->popup.x + ui->popup.w - POP_PAD) return -1;
    int i = (y - ui->popup.y - POP_PAD) / POP_ROW;
    return (y >= ui->popup.y + POP_PAD && i >= 0 && i < ui->popup.n) ? i : -1;
}

/* ---- widget actions ----------------------------------------------------------------------------------------- */
static void fire_change(cu_ctx *ui, int id) { cu_widget *w = W(id); if (w->on_change) w->on_change(ui, id, w->ud); }
static void fire_activate(cu_ctx *ui, int id) { cu_widget *w = W(id); if (w->on_activate) w->on_activate(ui, id, w->ud); }

static void set_slider_from_x(cu_ctx *ui, int id, int x) {
    cu_widget *w = W(id);
    int tw = imax(w->r.w - KNOB, 1);
    int v = w->vmin + ((x - w->r.x - KNOB / 2) * (w->vmax - w->vmin) + tw / 2) / tw;
    v = iclamp(v, w->vmin, w->vmax);
    if (v != w->value) { w->value = v; ui->dirty = 1; fire_change(ui, id); }
}
static void set_scroll_from_y(cu_ctx *ui, int id, int y) {
    cu_widget *s = W(id);
    int range = imax(s->aux - s->r.h, 0);
    int v = (y - s->r.y) * range / imax(s->r.h, 1);
    s->scroll = iclamp(v, 0, range); ui->dirty = 1;
}
static void list_select(cu_ctx *ui, int id, int idx) {
    cu_widget *w = W(id);
    if (!w->count) return;
    idx = iclamp(idx, 0, w->count - 1);
    int rows = imax((w->r.h - 8) / ROW_H, 1);
    if (idx < w->scroll) w->scroll = idx;
    if (idx >= w->scroll + rows) w->scroll = idx - rows + 1;
    if (idx != w->sel) { w->sel = idx; ui->dirty = 1; fire_change(ui, id); }
    ui->dirty = 1;
}
static void tabs_select(cu_ctx *ui, int id, int idx) {
    cu_widget *w = W(id);
    idx = iclamp(idx, 0, imax(w->count - 1, 0));
    if (idx != w->sel) {
        w->sel = idx; ui->dirty = 1;
        if (ui->focus >= 0 && !shown(ui, ui->focus)) ui->focus = id;   /* focus was on a hidden page */
        fire_change(ui, id);
    }
}
static void tf_changed(cu_ctx *ui, int id) { ui->dirty = 1; ui->blink = 0; fire_change(ui, id); }

static int textfield_key(cu_ctx *ui, int id, const cu_event *e) {
    cu_widget *w = W(id);
    if (!w->buf || w->cap <= 0) return 0;
    switch (e->key) {
    case CU_KEY_LEFT: if (w->cursor > 0) w->cursor--; ui->dirty = 1; return 1;
    case CU_KEY_RIGHT: if (w->cursor < w->len) w->cursor++; ui->dirty = 1; return 1;
    case CU_KEY_HOME: w->cursor = 0; ui->dirty = 1; return 1;
    case CU_KEY_END: w->cursor = w->len; ui->dirty = 1; return 1;
    case CU_KEY_BACKSPACE:
        if (w->cursor > 0) {
            cu_move(w->buf + w->cursor - 1, w->buf + w->cursor, w->len - w->cursor + 1);
            w->cursor--; w->len--; tf_changed(ui, id);
        }
        return 1;
    case CU_KEY_DELETE:
        if (w->cursor < w->len) {
            cu_move(w->buf + w->cursor, w->buf + w->cursor + 1, w->len - w->cursor);
            w->len--; tf_changed(ui, id);
        }
        return 1;
    case CU_KEY_ENTER: fire_activate(ui, id); return 1;
    default: break;
    }
    if (e->ch >= 32 && e->ch < 127 && !(e->mods & (CU_MOD_CTRL | CU_MOD_ALT))) {
        if (w->len < w->cap - 1) {
            cu_move(w->buf + w->cursor + 1, w->buf + w->cursor, w->len - w->cursor + 1);
            w->buf[w->cursor++] = (char)e->ch; w->len++; tf_changed(ui, id);
        }
        return 1;
    }
    return 0;
}

static int nearest_scroll(const cu_ctx *ui, int id) {
    for (int p = id; p >= 0; p = ui->w[p].parent) if (ui->w[p].kind == CU_SCROLL) return p;
    return CU_NONE;
}

static int scroll_by(cu_ctx *ui, int sid, int px) {
    cu_widget *s = W(sid);
    int v = iclamp(s->scroll + px, 0, imax(s->aux - s->r.h, 0));
    if (v == s->scroll) return 0;
    s->scroll = v; ui->dirty = 1; cu_layout(ui);
    return 1;
}

static int widget_key(cu_ctx *ui, int id, const cu_event *e) {
    cu_widget *w = W(id);
    switch (w->kind) {
    case CU_BUTTON:
        if (e->key == CU_KEY_ENTER || e->key == CU_KEY_SPACE) { fire_activate(ui, id); ui->dirty = 1; return 1; }
        return 0;
    case CU_CHECKBOX:
        if (e->key == CU_KEY_ENTER || e->key == CU_KEY_SPACE) { w->value = !w->value; ui->dirty = 1; fire_change(ui, id); return 1; }
        return 0;
    case CU_SLIDER: {
        int v = w->value;
        if (e->key == CU_KEY_LEFT || e->key == CU_KEY_DOWN) v -= w->step;
        else if (e->key == CU_KEY_RIGHT || e->key == CU_KEY_UP) v += w->step;
        else if (e->key == CU_KEY_HOME) v = w->vmin;
        else if (e->key == CU_KEY_END) v = w->vmax;
        else return 0;
        v = iclamp(v, w->vmin, w->vmax);
        if (v != w->value) { w->value = v; ui->dirty = 1; fire_change(ui, id); }
        return 1;
    }
    case CU_LIST: {
        int rows = imax((w->r.h - 8) / ROW_H, 1);
        switch (e->key) {
        case CU_KEY_UP: list_select(ui, id, w->sel - 1); return 1;
        case CU_KEY_DOWN: list_select(ui, id, w->sel + 1); return 1;
        case CU_KEY_PGUP: list_select(ui, id, w->sel - rows); return 1;
        case CU_KEY_PGDN: list_select(ui, id, w->sel + rows); return 1;
        case CU_KEY_HOME: list_select(ui, id, 0); return 1;
        case CU_KEY_END: list_select(ui, id, w->count - 1); return 1;
        case CU_KEY_ENTER: if (w->sel >= 0) fire_activate(ui, id); return 1;
        default: return 0;
        }
    }
    case CU_TABS:
        if (e->key == CU_KEY_LEFT) { tabs_select(ui, id, w->sel - 1); return 1; }
        if (e->key == CU_KEY_RIGHT) { tabs_select(ui, id, w->sel + 1); return 1; }
        return 0;
    case CU_TEXTFIELD: return textfield_key(ui, id, e);
    case CU_MENUBAR: {
        int n = 0, first = -1;
        for (int i = 0; i < ui->nmenus; i++) if (ui->menus[i].bar == id) { n++; if (first < 0) first = i; }
        if (!n) return 0;
        if (e->key == CU_KEY_LEFT || e->key == CU_KEY_RIGHT) {
            int cur = w->sel < first ? first : w->sel;
            cur += e->key == CU_KEY_RIGHT ? 1 : -1;
            cur = iclamp(cur, first, first + n - 1);
            w->sel = cur; ui->dirty = 1; return 1;
        }
        if (e->key == CU_KEY_ENTER || e->key == CU_KEY_SPACE || e->key == CU_KEY_DOWN) {
            open_menu(ui, id, w->sel < first ? first : w->sel); return 1;
        }
        return 0;
    }
    default: return 0;
    }
}

/* ---- event dispatch ---------------------------------------------------------------------------------------------- */
static int popup_event(cu_ctx *ui, const cu_event *e) {
    switch (e->type) {
    case CU_EV_MOUSE_MOVE: {
        int i = popup_item_at(ui, e->x, e->y);
        if (i >= 0 && i != ui->popup.hot) { ui->popup.hot = i; ui->dirty = 1; }
        if (ui->popup.bar >= 0) {                 /* slide across the menu bar */
            int h = hit(ui, ui->popup.bar, e->x, e->y);
            if (h == ui->popup.bar)
                for (int m = 0; m < ui->nmenus; m++) {
                    cu_rect tr;
                    if (ui->menus[m].bar != ui->popup.bar) continue;
                    menu_title_rect(ui, ui->popup.bar, m, &tr);
                    if (inside(tr, e->x, e->y) && m != ui->open_menu) open_menu(ui, ui->popup.bar, m);
                }
        }
        return 1;
    }
    case CU_EV_MOUSE_DOWN: {
        int i = popup_item_at(ui, e->x, e->y);
        if (i >= 0) { popup_pick(ui, i); return 1; }
        cu_popup_close(ui);
        return 1;                                 /* a click outside only dismisses */
    }
    case CU_EV_KEY: {
        if (e->key == CU_KEY_ESC) { cu_popup_close(ui); return 1; }
        if (e->key == CU_KEY_DOWN) { ui->popup.hot = (ui->popup.hot + 1) % ui->popup.n; ui->dirty = 1; return 1; }
        if (e->key == CU_KEY_UP) { ui->popup.hot = (ui->popup.hot + ui->popup.n - 1) % ui->popup.n; ui->dirty = 1; return 1; }
        if (e->key == CU_KEY_ENTER || e->key == CU_KEY_SPACE) { popup_pick(ui, ui->popup.hot); return 1; }
        if ((e->key == CU_KEY_LEFT || e->key == CU_KEY_RIGHT) && ui->popup.bar >= 0) {
            int first = -1, n = 0;
            for (int m = 0; m < ui->nmenus; m++) if (ui->menus[m].bar == ui->popup.bar) { if (first < 0) first = m; n++; }
            int cur = ui->open_menu + (e->key == CU_KEY_RIGHT ? 1 : -1);
            if (cur < first) cur = first + n - 1;
            if (cur >= first + n) cur = first;
            open_menu(ui, ui->popup.bar, cur);
            return 1;
        }
        return 1;                                 /* modal: swallow other keys */
    }
    default: return 0;
    }
}

static void mouse_down(cu_ctx *ui, const cu_event *e) {
    int id = hit(ui, 0, e->x, e->y);
    if (id < 0) return;
    cu_widget *w = W(id);
    if (disabled(ui, id)) return;
    if (e->button != 1) return;
    if (focusable(ui, id)) cu_focus(ui, id);
    else if (w->kind == CU_TABS || w->kind == CU_SCROLL) { /* containers do not take focus on body clicks */ }
    ui->pressed = id; ui->dirty = 1;
    switch (w->kind) {
    case CU_SLIDER: ui->captured = id; set_slider_from_x(ui, id, e->x); break;
    case CU_LIST: {
        uint32_t ms = e->ms ? e->ms : ui->now;
        int rows = imax((w->r.h - 8) / ROW_H, 1);
        int row = w->scroll + (e->y - w->r.y - 4) / ROW_H;
        if (e->y >= w->r.y + 4 && row < w->count && row >= w->scroll && row < w->scroll + rows) {
            int dbl = ui->last_click_widget == id && ui->last_click_row == row && (uint32_t)(ms - ui->last_click_ms) < 400;
            list_select(ui, id, row);
            if (dbl) { fire_activate(ui, id); ui->last_click_widget = CU_NONE; }
            else { ui->last_click_widget = id; ui->last_click_row = row; ui->last_click_ms = ms; }
        }
        break;
    }
    case CU_TABS: {
        if (e->y < w->r.y + TAB_H) {
            int x = w->r.x + 4;
            for (int i = 0; i < w->count; i++) {
                int tw = cu_text_w(w->items[i]) + 32;
                if (e->x >= x && e->x < x + tw) { tabs_select(ui, id, i); break; }
                x += tw;
            }
        }
        break;
    }
    case CU_TEXTFIELD: {
        int c = w->scroll + (e->x - w->r.x - 10 + CU_FONT_W / 2) / CU_FONT_W;
        w->cursor = iclamp(c, 0, w->len); ui->blink = 0;
        break;
    }
    case CU_MENUBAR:
        for (int m = 0; m < ui->nmenus; m++) {
            cu_rect tr;
            if (ui->menus[m].bar != id) continue;
            menu_title_rect(ui, id, m, &tr);
            if (inside(tr, e->x, e->y)) { w->sel = m; open_menu(ui, id, m); break; }
        }
        break;
    case CU_SCROLL:
        if (scroll_bar_on(w) && e->x >= w->r.x + w->r.w - SB_W) { ui->captured = id; set_scroll_from_y(ui, id, e->y); cu_layout(ui); }
        break;
    default: break;
    }
}

int cu_dispatch(cu_ctx *ui, const cu_event *e) {
    int handled = 0;
    switch (e->type) {
    case CU_EV_TICK: {
        ui->now = e->ms;
        int b = (int)((e->ms / 500u) & 1u);
        if (b != ui->blink) { ui->blink = b; if (ui->focus >= 0 && ui->w[ui->focus].kind == CU_TEXTFIELD) ui->dirty = 1; }
        return 0;
    }
    case CU_EV_QUIT:
        if (ui->on_quit && !ui->on_quit(ui, ui->on_quit_ud)) return 1;   /* vetoed */
        ui->quit = 1; return 1;
    case CU_EV_PAUSE: ui->paused = 1; return 1;
    case CU_EV_RESUME: ui->paused = 0; ui->dirty = 1; return 1;
    case CU_EV_THEME: ui->theme = e->key ? &th_dark : &th_light; ui->dirty = 1; return 1;
    default: break;
    }
    if (ui->paused) return 0;
    if (ui->popup.active && popup_event(ui, e)) return 1;

    switch (e->type) {
    case CU_EV_MOUSE_MOVE: {
        int h = hit(ui, 0, e->x, e->y);
        if (h != ui->hover) { ui->hover = h; ui->dirty = 1; }
        if (ui->captured >= 0) {
            cu_widget *c = W(ui->captured);
            if (c->kind == CU_SLIDER) set_slider_from_x(ui, ui->captured, e->x);
            else if (c->kind == CU_SCROLL) { set_scroll_from_y(ui, ui->captured, e->y); cu_layout(ui); }
            handled = 1;
        }
        break;
    }
    case CU_EV_MOUSE_DOWN: mouse_down(ui, e); handled = 1; break;
    case CU_EV_MOUSE_UP: {
        int p = ui->pressed;
        ui->pressed = CU_NONE; ui->captured = CU_NONE; ui->dirty = 1;
        if (e->button == 1 && p >= 0 && !disabled(ui, p) && hit(ui, 0, e->x, e->y) == p) {
            cu_widget *w = W(p);
            if (w->kind == CU_BUTTON) fire_activate(ui, p);
            else if (w->kind == CU_CHECKBOX) { w->value = !w->value; fire_change(ui, p); }
        }
        handled = 1;
        break;
    }
    case CU_EV_WHEEL: {
        int h = hit(ui, 0, e->x, e->y);
        for (; h >= 0; h = ui->w[h].parent) {
            cu_widget *w = W(h);
            if (w->kind == CU_LIST) {
                int rows = imax((w->r.h - 8) / ROW_H, 1);
                int v = iclamp(w->scroll + e->dy, 0, imax(w->count - rows, 0));
                if (v != w->scroll) { w->scroll = v; ui->dirty = 1; handled = 1; break; }
            } else if (w->kind == CU_SCROLL) {
                if (scroll_by(ui, h, e->dy * 24)) { handled = 1; break; }
            }
        }
        break;
    }
    case CU_EV_KEY: {
        int f = ui->focus;
        if (f >= 0 && !disabled(ui, f) && widget_key(ui, f, e)) { handled = 1; break; }
        if (e->key == CU_KEY_TAB) { cu_focus_next(ui, (e->mods & CU_MOD_SHIFT) ? -1 : 1); handled = 1; break; }
        int s = f >= 0 ? nearest_scroll(ui, f) : CU_NONE;
        if (s >= 0) {
            int d = e->key == CU_KEY_DOWN ? 24 : e->key == CU_KEY_UP ? -24 : e->key == CU_KEY_PGDN ? ui->w[s].r.h - 24 :
                    e->key == CU_KEY_PGUP ? 24 - ui->w[s].r.h : 0;
            if (d) { handled = scroll_by(ui, s, d); break; }
        }
        if (e->key == CU_KEY_ESC && f >= 0) { cu_focus(ui, CU_NONE); handled = 1; }
        break;
    }
    default: break;
    }
    return handled;
}

void cu_quit(cu_ctx *ui) { ui->quit = 1; }

void cu_run(cu_ctx *ui, const cu_backend *be) {
    cu_draw(ui);
    if (be->present) be->present(&ui->surf, be->ud);
    while (!ui->quit) {
        cu_event ev;
        int got = be->poll(&ev, 250, be->ud);
        if (!got) {
            cu_zero(&ev, sizeof ev);
            ev.type = CU_EV_TICK;
            ev.ms = be->now_ms ? be->now_ms(be->ud) : ui->now + 250;
            got = 1;
        }
        do {
            if (be->now_ms) { cu_event t; cu_zero(&t, sizeof t); t.type = CU_EV_TICK; t.ms = be->now_ms(be->ud); cu_dispatch(ui, &t); }
            ev.ms = ev.ms ? ev.ms : ui->now;
            cu_dispatch(ui, &ev);
        } while (!ui->quit && be->poll(&ev, 0, be->ud));
        if (ui->dirty && !ui->paused && !ui->quit) {
            cu_draw(ui);
            if (be->present) be->present(&ui->surf, be->ud);
        }
    }
}
