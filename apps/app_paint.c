/* CareOS -- apps/app_paint.c -- Paint
 *
 * A 720x480 true-colour canvas (owned by this window, w->app_state) with Pen,
 * Eraser, Line, Rectangle, Oval, Fill and Eyedropper tools, a brush-size
 * control, a 16-colour palette plus a hue/shade picker, eight levels of
 * Undo/Redo, Clear, and Save as a 24-bit .bmp in the home folder (Photos opens
 * it). Shapes are live: while the button is held the canvas is rebuilt from the
 * pre-stroke snapshot, so what you see is exactly what lands.
 *
 * The toolbar is a flow layout shared by draw and click (pnt_layout), so the two
 * can never drift apart and it wraps onto more rows in a narrow window. */
#include "apps_common.h"
#include "image.h"
#include "ui.h"

#define PNT_W        720
#define PNT_H        480
#define PNT_UNDO_MAX 8
#define PNT_ROW_H    36
#define PNT_SB_H     26
#define PNT_SIZE_MAX 64
#define PNT_WHITE    0xFFFFFFFFu

enum { T_PEN = 0, T_ERASE, T_LINE, T_RECT, T_OVAL, T_FILL, T_PICK, T_COUNT };
enum { E_TOOL0 = 0,
       E_UNDO = T_COUNT, E_REDO, E_CLEAR, E_SAVE, E_FILLED, E_SZ_MINUS, E_SZ_VAL, E_SZ_PLUS,
       E_SWATCH0, E_HUE = E_SWATCH0 + 16, E_SHADE, E_WELL, E_COUNT };

static const char *const pnt_tool_name[T_COUNT] = { "Pen", "Eraser", "Line", "Rect", "Oval", "Fill", "Pick" };

static const u32 pnt_palette[16] = {
    0xFF000000, 0xFF5A6178, 0xFFB4BBD2, 0xFFFFFFFF,
    0xFFFF5F57, 0xFFFF7A59, 0xFFF5B83D, 0xFFFFE066,
    0xFF3DD68C, 0xFF1FA562, 0xFF22D3EE, 0xFF559AFF,
    0xFF4F5EF2, 0xFFA855F7, 0xFFFF7EB6, 0xFF8B5A2B
};

typedef struct {
    image_t *img;                       /* the canvas */
    u32     *undo[PNT_UNDO_MAX]; u32 undo_n;
    u32     *redo[PNT_UNDO_MAX]; u32 redo_n;
    u32      tool, color, size, hue;
    bool     filled;                    /* Rect / Oval draw solid */
    bool     down;                      /* a stroke is in progress */
    bool     dirty;
    i32      ax, ay, lx, ly;            /* stroke anchor, previous point (canvas px) */
    i32      hx, hy;                    /* last pointer position over the canvas (-1 = off) */
    char     status[80];
    u32      status_col;
    char     path[FS_PATH_MAX];
} pnt_t;

/* ---- helpers ------------------------------------------------------------- */

static i32 imin(i32 a, i32 b) { return a < b ? a : b; }
static i32 imax(i32 a, i32 b) { return a > b ? a : b; }
static i32 iabs(i32 a) { return a < 0 ? -a : a; }

static u32 mix_rgb(u32 a, u32 b, u32 t /* 0..255 toward b */) {
    u32 r = (((a >> 16) & 255) * (255 - t) + ((b >> 16) & 255) * t) / 255;
    u32 g = (((a >> 8) & 255) * (255 - t) + ((b >> 8) & 255) * t) / 255;
    u32 bl = ((a & 255) * (255 - t) + (b & 255) * t) / 255;
    return 0xFF000000u | (r << 16) | (g << 8) | bl;
}

/* Full-saturation colour for a hue in 0..359. */
static u32 hue_rgb(u32 h) {
    u32 region = h / 60, f = (h % 60) * 255 / 60;
    u32 r = 0, g = 0, b = 0;
    switch (region) {
    case 0: r = 255; g = f; break;
    case 1: r = 255 - f; g = 255; break;
    case 2: g = 255; b = f; break;
    case 3: g = 255 - f; b = 255; break;
    case 4: r = f; b = 255; break;
    default: r = 255; b = 255 - f; break;
    }
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static u32 shade_rgb(u32 hue, u32 t /* 0..255 */) {
    u32 base = hue_rgb(hue);
    return t < 128 ? mix_rgb(0xFF000000u, base, t * 2) : mix_rgb(base, 0xFFFFFFFFu, (t - 128) * 2);
}

static void say(pnt_t *s, const char *msg, u32 col) {
    kstrncpy(s->status, msg, sizeof(s->status) - 1);
    s->status[sizeof(s->status) - 1] = '\0';
    s->status_col = col;
}

static pnt_t *pnt_get(window_t *w) {
    if (!w->app_state) {
        pnt_t *s = (pnt_t *)kmalloc(sizeof(pnt_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof(*s));
        s->img = image_create(PNT_W, PNT_H);
        if (!s->img) { kfree(s); return NULL; }
        for (u32 i = 0; i < PNT_W * PNT_H; i++) s->img->pixels[i] = PNT_WHITE;
        s->tool = T_PEN;
        s->color = 0xFF000000u;
        s->size = 4;
        s->hue = 12;
        s->hx = s->hy = -1;
        say(s, "Ready", g_theme->muted);
        w->app_state = s;
    }
    return (pnt_t *)w->app_state;
}

static void pnt_title(window_t *w, const pnt_t *s) {
    char t[32];
    kstrcpy(t, s->dirty ? "* Paint" : "Paint");
    kstrncpy(w->title, t, sizeof(w->title) - 1);
    w->title[sizeof(w->title) - 1] = '\0';
}

/* ---- undo / redo ---------------------------------------------------------- */

#define PNT_BYTES ((size_t)PNT_W * PNT_H * 4u)

static void stack_clear(u32 **st, u32 *n) {
    for (u32 i = 0; i < *n; i++) { kfree(st[i]); st[i] = NULL; }
    *n = 0;
}

static bool stack_push_copy(u32 **st, u32 *n, const u32 *px) {
    u32 *c = (u32 *)kmalloc(PNT_BYTES);
    if (!c) return false;
    kmemcpy(c, px, PNT_BYTES);
    if (*n == PNT_UNDO_MAX) {                         /* drop the oldest */
        kfree(st[0]);
        for (u32 i = 1; i < PNT_UNDO_MAX; i++) st[i - 1] = st[i];
        (*n)--;
    }
    st[(*n)++] = c;
    return true;
}

/* Call before any change to the canvas. */
static void pnt_checkpoint(pnt_t *s) {
    stack_clear(s->redo, &s->redo_n);
    stack_push_copy(s->undo, &s->undo_n, s->img->pixels);
}

static void pnt_undo(window_t *w, pnt_t *s) {
    if (s->down) return;
    if (!s->undo_n) { say(s, "Nothing to undo", g_theme->warning); return; }
    stack_push_copy(s->redo, &s->redo_n, s->img->pixels);
    u32 *top = s->undo[--s->undo_n];
    kmemcpy(s->img->pixels, top, PNT_BYTES);
    kfree(top); s->undo[s->undo_n] = NULL;
    s->dirty = true; pnt_title(w, s);
    say(s, "Undone", g_theme->muted);
}

static void pnt_redo(window_t *w, pnt_t *s) {
    if (s->down) return;
    if (!s->redo_n) { say(s, "Nothing to redo", g_theme->warning); return; }
    stack_push_copy(s->undo, &s->undo_n, s->img->pixels);
    u32 *top = s->redo[--s->redo_n];
    kmemcpy(s->img->pixels, top, PNT_BYTES);
    kfree(top); s->redo[s->redo_n] = NULL;
    s->dirty = true; pnt_title(w, s);
    say(s, "Redone", g_theme->muted);
}

/* ---- raster primitives ----------------------------------------------------- */

static void put(pnt_t *s, i32 x, i32 y, u32 c) {
    if (x < 0 || y < 0 || x >= PNT_W || y >= PNT_H) return;
    s->img->pixels[(size_t)y * PNT_W + (size_t)x] = c;
}

static void span(pnt_t *s, i32 x0, i32 x1, i32 y, u32 c) {
    if (y < 0 || y >= PNT_H) return;
    x0 = imax(x0, 0); x1 = imin(x1, PNT_W - 1);
    u32 *row = s->img->pixels + (size_t)y * PNT_W;
    for (i32 x = x0; x <= x1; x++) row[x] = c;
}

/* A filled disc of diameter `size` (1 = a single pixel). */
static void disc(pnt_t *s, i32 cx, i32 cy, u32 size, u32 c) {
    if (size <= 1) { put(s, cx, cy, c); return; }
    i32 r = (i32)size / 2;
    i32 r2 = r * r + r;
    for (i32 dy = -r; dy <= r; dy++) {
        i32 hw = (i32)gfx_isqrt((u32)(r2 - dy * dy));
        span(s, cx - hw, cx + hw, cy + dy, c);
    }
}

static void stroke_line(pnt_t *s, i32 x0, i32 y0, i32 x1, i32 y1, u32 size, u32 c) {
    i32 dx = iabs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    i32 dy = -iabs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    i32 err = dx + dy;
    for (;;) {
        disc(s, x0, y0, size, c);
        if (x0 == x1 && y0 == y1) break;
        i32 e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void shape_rect(pnt_t *s, i32 x0, i32 y0, i32 x1, i32 y1, u32 size, bool filled, u32 c) {
    i32 lx = imin(x0, x1), hx = imax(x0, x1), ly = imin(y0, y1), hy = imax(y0, y1);
    if (filled) { for (i32 y = ly; y <= hy; y++) span(s, lx, hx, y, c); return; }
    stroke_line(s, lx, ly, hx, ly, size, c);
    stroke_line(s, hx, ly, hx, hy, size, c);
    stroke_line(s, hx, hy, lx, hy, size, c);
    stroke_line(s, lx, hy, lx, ly, size, c);
}

/* Half width of an ellipse (radii rx, ry) at vertical offset dy. */
static i32 ell_hw(i32 rx, i32 ry, i32 dy) {
    if (ry <= 0) return rx;
    i64 num = (i64)rx * rx * ((i64)ry * ry - (i64)dy * dy);
    if (num < 0) return 0;
    return (i32)gfx_isqrt((u32)(num / ((i64)ry * ry)));
}

static void shape_oval(pnt_t *s, i32 x0, i32 y0, i32 x1, i32 y1, u32 size, bool filled, u32 c) {
    i32 lx = imin(x0, x1), hx = imax(x0, x1), ly = imin(y0, y1), hy = imax(y0, y1);
    i32 cx = (lx + hx) / 2, cy = (ly + hy) / 2;
    i32 rx = (hx - lx) / 2, ry = (hy - ly) / 2;
    i32 th = (i32)size;
    i32 rx2 = rx - th, ry2 = ry - th;
    for (i32 dy = -ry; dy <= ry; dy++) {
        i32 ow = ell_hw(rx, ry, dy);
        if (filled || rx2 <= 0 || ry2 <= 0 || iabs(dy) >= ry2) {
            span(s, cx - ow, cx + ow, cy + dy, c);
        } else {
            i32 iw = ell_hw(rx2, ry2, dy);
            span(s, cx - ow, cx - iw, cy + dy, c);
            span(s, cx + iw, cx + ow, cy + dy, c);
        }
    }
}

/* Scanline flood fill on exact colour match. */
static void flood(pnt_t *s, i32 sx, i32 sy, u32 c) {
    u32 from = s->img->pixels[(size_t)sy * PNT_W + (size_t)sx];
    if (from == c) return;
    const u32 cap = 8192;
    i32 *stk = (i32 *)kmalloc(cap * 2 * sizeof(i32));
    if (!stk) return;
    u32 sp = 0;
    stk[sp * 2] = sx; stk[sp * 2 + 1] = sy; sp++;
    u32 *px = s->img->pixels;
    while (sp) {
        sp--;
        i32 x = stk[sp * 2], y = stk[sp * 2 + 1];
        while (x > 0 && px[(size_t)y * PNT_W + (size_t)(x - 1)] == from) x--;
        bool up = false, dn = false;
        while (x < PNT_W && px[(size_t)y * PNT_W + (size_t)x] == from) {
            px[(size_t)y * PNT_W + (size_t)x] = c;
            if (y > 0) {
                bool m = px[(size_t)(y - 1) * PNT_W + (size_t)x] == from;
                if (m && !up && sp < cap) { stk[sp * 2] = x; stk[sp * 2 + 1] = y - 1; sp++; }
                up = m;
            }
            if (y < PNT_H - 1) {
                bool m = px[(size_t)(y + 1) * PNT_W + (size_t)x] == from;
                if (m && !dn && sp < cap) { stk[sp * 2] = x; stk[sp * 2 + 1] = y + 1; sp++; }
                dn = m;
            }
            x++;
        }
    }
    kfree(stk);
}

/* ---- save ------------------------------------------------------------------ */

static bool write_bmp(const image_t *im, const char *path) {
    u32 w = im->width, h = im->height;
    u32 rowb = (w * 3u + 3u) & ~3u;
    u32 total = 54u + rowb * h;
    if (total > FS_FILE_MAX_BYTES) return false;
    u8 *buf = (u8 *)kmalloc(total);
    if (!buf) return false;
    kmemset(buf, 0, total);
    buf[0] = 'B'; buf[1] = 'M';
    #define PUT32(o, v) do { buf[o] = (u8)(v); buf[(o)+1] = (u8)((v) >> 8); buf[(o)+2] = (u8)((v) >> 16); buf[(o)+3] = (u8)((v) >> 24); } while (0)
    PUT32(2, total); PUT32(10, 54u); PUT32(14, 40u);
    PUT32(18, w); PUT32(22, h);
    buf[26] = 1; buf[28] = 24;
    PUT32(34, rowb * h);
    #undef PUT32
    for (u32 y = 0; y < h; y++) {
        u8 *o = buf + 54u + (size_t)(h - 1 - y) * rowb;           /* BMP rows are bottom-up */
        for (u32 x = 0; x < w; x++) {
            u32 p = im->pixels[(size_t)y * w + x];
            o[x * 3] = (u8)p; o[x * 3 + 1] = (u8)(p >> 8); o[x * 3 + 2] = (u8)(p >> 16);
        }
    }
    char dir[FS_PATH_MAX];
    const char *sl = kstrrchr(path, '/');
    u32 dl = sl ? (u32)(sl - path) : 0;
    if (dl == 0) kstrcpy(dir, "/");
    else { kmemcpy(dir, path, dl); dir[dl] = '\0'; }
    fs_node_t *d = vfs_resolve_path(dir);
    bool ok = false;
    if (d && d->type == FS_DIR) {
        const char *name = sl ? sl + 1 : path;
        fs_node_t *f = vfs_find(d, name);
        if (!f) f = vfs_mkfile(d, name);
        ok = f && vfs_write(f, (const char *)buf, total) == (int)total;
    }
    kfree(buf);
    return ok;
}

static void pnt_save(window_t *w, pnt_t *s) {
    char home[64], out[FS_PATH_MAX], name[24];
    app_home_path(home);
    fs_node_t *d = vfs_resolve_path(home);
    if (!d) { say(s, "Save failed: no home folder", g_theme->error); return; }
    if (s->path[0]) {
        kstrcpy(out, s->path);                      /* saving again overwrites the same file */
    } else {
        u32 n = 1;
        for (; n < 1000; n++) {
            ksprintf(name, "paint-%u.bmp", n);
            if (!vfs_find(d, name)) break;
        }
        ksprintf(out, "%s/%s", home, name);
    }
    if (write_bmp(s->img, out)) {
        kstrncpy(s->path, out, sizeof(s->path) - 1);
        s->path[sizeof(s->path) - 1] = '\0';
        s->dirty = false; pnt_title(w, s);
        const char *b = kstrrchr(out, '/');
        char m[80]; ksprintf(m, "Saved %s to your home folder", b ? b + 1 : out);
        say(s, m, g_theme->success);
    } else {
        say(s, "Save failed (disk full?)", g_theme->error);
    }
}

/* ---- layout (shared by draw and click) -------------------------------------- */

typedef struct { rect_t r[E_COUNT]; i32 tb_h; } pnt_layout_t;

static void pnt_layout(rect_t cr, pnt_layout_t *L) {
    i32 x = cr.x + 10, y = cr.y + 6, right = cr.x + cr.w - 10;
    const i32 h = 28, gap = 6;
    #define PLACE(id, wd) do { \
        if (x + (wd) > right && x > cr.x + 10) { x = cr.x + 10; y += PNT_ROW_H; } \
        L->r[id] = rect_make(x, y, (wd), h); x += (wd) + gap; } while (0)
    for (u32 i = 0; i < T_COUNT; i++) PLACE(E_TOOL0 + i, i == T_ERASE ? 62 : 54);
    x += 10;
    PLACE(E_UNDO, 54); PLACE(E_REDO, 54); PLACE(E_CLEAR, 56); PLACE(E_SAVE, 54);
    x += 10;
    PLACE(E_FILLED, 64); PLACE(E_SZ_MINUS, 28); PLACE(E_SZ_VAL, 30); PLACE(E_SZ_PLUS, 28);
    x += 10;
    if (x + 140 > right) { x = cr.x + 10; y += PNT_ROW_H; }   /* colours start a fresh row */
    PLACE(E_WELL, 28);
    for (u32 i = 0; i < 16; i++) PLACE(E_SWATCH0 + i, 24);
    x += 6;
    PLACE(E_HUE, 128); PLACE(E_SHADE, 112);
    #undef PLACE
    L->tb_h = (y - cr.y) + PNT_ROW_H + 2;
}

static rect_t pnt_canvas_area(rect_t cr, const pnt_layout_t *L) {
    return rect_make(cr.x, cr.y + L->tb_h, cr.w, cr.h - L->tb_h - PNT_SB_H);
}

/* Where the canvas lands inside its area: whole-number zoom when it fits,
 * otherwise scaled down to fit. */
static void pnt_view(rect_t a, i32 *ox, i32 *oy, i32 *dw, i32 *dh) {
    i32 aw = imax(a.w - 24, 1), ah = imax(a.h - 24, 1);
    i32 kx = aw / PNT_W, ky = ah / PNT_H, k = imin(kx, ky);
    if (k >= 1) { *dw = PNT_W * k; *dh = PNT_H * k; }
    else if (PNT_W * ah >= PNT_H * aw) { *dw = aw; *dh = PNT_H * aw / PNT_W; }
    else { *dh = ah; *dw = PNT_W * ah / PNT_H; }
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    *ox = a.x + (a.w - *dw) / 2;
    *oy = a.y + (a.h - *dh) / 2;
}

static bool pnt_to_canvas(rect_t a, i32 sx, i32 sy, bool clamp, i32 *cx, i32 *cy) {
    i32 ox, oy, dw, dh;
    pnt_view(a, &ox, &oy, &dw, &dh);
    i32 x = (sx - ox) * PNT_W / dw, y = (sy - oy) * PNT_H / dh;
    bool inside = sx >= ox && sy >= oy && sx < ox + dw && sy < oy + dh;
    if (!inside && !clamp) return false;
    *cx = imax(0, imin(x, PNT_W - 1));
    *cy = imax(0, imin(y, PNT_H - 1));
    return true;
}

/* ---- drawing ---------------------------------------------------------------- */

static void button(rect_t r, const char *label, bool sel, bool enabled) {
    u32 bg = sel ? g_theme->care : g_theme->raised;
    u32 fg = sel ? g_theme->on_care : (enabled ? g_theme->ink : g_theme->muted);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, 9, bg);
    i32 tw = gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(r.x + (r.w - tw) / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR),
                 label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

void app_paint_init(window_t *w) {
    pnt_t *s = pnt_get(w);
    if (s) pnt_title(w, s);
}

void app_paint_close(window_t *w) {
    pnt_t *s = (pnt_t *)w->app_state;
    if (!s) return;
    stack_clear(s->undo, &s->undo_n);
    stack_clear(s->redo, &s->redo_n);
    if (s->img) { image_free(s->img); s->img = NULL; }
    /* wm_finish_close() kfree()s app_state itself. */
}

void app_paint_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    pnt_t *s = pnt_get(w);
    if (!s) {
        gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
        gfx_str_role(cr.x + 16, cr.y + 16, "Out of memory", g_theme->error, FONT_ROLE_UI, 2, FONT_W_BOLD);
        return;
    }
    pnt_layout_t L;
    pnt_layout(cr, &L);

    /* Toolbar */
    gfx_rect(cr.x, cr.y, cr.w, L.tb_h, g_theme->surface);
    gfx_hline(cr.x, cr.y + L.tb_h - 1, cr.w, g_theme->border);
    for (u32 i = 0; i < T_COUNT; i++) button(L.r[E_TOOL0 + i], pnt_tool_name[i], s->tool == i, true);
    button(L.r[E_UNDO], "Undo", false, s->undo_n > 0);
    button(L.r[E_REDO], "Redo", false, s->redo_n > 0);
    button(L.r[E_CLEAR], "Clear", false, true);
    button(L.r[E_SAVE], "Save", false, true);
    button(L.r[E_FILLED], s->filled ? "Solid" : "Outline", s->filled, true);
    button(L.r[E_SZ_MINUS], "-", false, s->size > 1);
    button(L.r[E_SZ_PLUS], "+", false, s->size < PNT_SIZE_MAX);
    {   /* size readout between the - and + buttons */
        rect_t m = L.r[E_SZ_VAL];
        char num[8]; ksprintf(num, "%u", s->size);
        i32 tw = gfx_str_role_width(num, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(m.x + (m.w - tw) / 2, gfx_role_label_y(m.y, m.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), num,
                     g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
    {   /* current colour well */
        rect_t r = L.r[E_WELL];
        gfx_rect_rounded(r.x, r.y, r.w, r.h, 8, g_theme->ink2);
        gfx_rect_rounded(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 7, s->color & 0xFFFFFF);
    }
    for (u32 i = 0; i < 16; i++) {
        rect_t r = L.r[E_SWATCH0 + i];
        i32 cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        bool on = s->color == pnt_palette[i];
        if (on) gfx_circle_fill(cx, cy, 13, g_theme->care);
        gfx_circle_fill(cx, cy, on ? 11 : 12, g_theme->border);
        gfx_circle_fill(cx, cy, on ? 10 : 11, pnt_palette[i] & 0xFFFFFF);
    }
    {   /* hue strip and shade strip */
        rect_t r = L.r[E_HUE];
        gfx_set_clip(r.x, r.y, r.w, r.h);
        gfx_rect_rounded(r.x, r.y, r.w, r.h, 9, g_theme->border);
        for (i32 px = 2; px < r.w - 2; px++)
            gfx_rect(r.x + px, r.y + 3, 1, r.h - 6, hue_rgb((u32)(px - 2) * 359 / (u32)(r.w - 5)) & 0xFFFFFF);
        i32 mx = r.x + 2 + (i32)(s->hue * (u32)(r.w - 5) / 359);
        gfx_rect(mx - 1, r.y, 3, r.h, g_theme->ink);
        gfx_clear_clip();
        r = L.r[E_SHADE];
        gfx_set_clip(r.x, r.y, r.w, r.h);
        gfx_rect_rounded(r.x, r.y, r.w, r.h, 9, g_theme->border);
        for (i32 px = 2; px < r.w - 2; px++)
            gfx_rect(r.x + px, r.y + 3, 1, r.h - 6, shade_rgb(s->hue, (u32)(px - 2) * 255 / (u32)(r.w - 5)) & 0xFFFFFF);
        gfx_clear_clip();
    }

    /* Canvas */
    rect_t a = pnt_canvas_area(cr, &L);
    gfx_rect(a.x, a.y, a.w, a.h, g_theme->ground);
    i32 ox, oy, dw, dh;
    pnt_view(a, &ox, &oy, &dw, &dh);
    gfx_set_clip(a.x, a.y, a.w, a.h);
    gfx_rect_alpha(ox - 2, oy - 2, dw + 4, dh + 6, 0x000000, 60);              /* soft drop shadow */
    gfx_rect(ox - 1, oy - 1, dw + 2, dh + 2, g_theme->border);
    gfx_draw_image_scaled(s->img, ox, oy, dw, dh);
    gfx_clear_clip();

    /* Status bar */
    i32 sy = cr.y + cr.h - PNT_SB_H;
    gfx_rect(cr.x, sy, cr.w, PNT_SB_H, g_theme->surface);
    gfx_hline(cr.x, sy, cr.w, g_theme->border);
    char info[64];
    if (s->hx >= 0) ksprintf(info, "%ux%u   %d, %d   %s %u px", PNT_W, PNT_H, s->hx, s->hy, pnt_tool_name[s->tool], s->size);
    else            ksprintf(info, "%ux%u   %s %u px", PNT_W, PNT_H, pnt_tool_name[s->tool], s->size);
    i32 ty = gfx_role_label_y(sy, PNT_SB_H, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role(cr.x + 10, ty, info, g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    i32 ix = cr.x + 10 + gfx_str_role_width(info, FONT_ROLE_UI, 0, FONT_W_REGULAR) + 24;
    if (ix < cr.x + cr.w - 20)
        gfx_str_role_fit(ix, ty, cr.x + cr.w - ix - 10, s->status, s->status_col, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* ---- input ------------------------------------------------------------------- */

static void set_tool(pnt_t *s, u32 t) { s->tool = t < T_COUNT ? t : T_PEN; s->down = false; }

static void pnt_clear(window_t *w, pnt_t *s) {
    if (s->down) return;
    pnt_checkpoint(s);
    for (u32 i = 0; i < PNT_W * PNT_H; i++) s->img->pixels[i] = PNT_WHITE;
    s->dirty = true; pnt_title(w, s);
    say(s, "Canvas cleared (Undo brings it back)", g_theme->muted);
}

/* Redraw the in-progress shape from the pre-stroke snapshot. */
static void shape_preview(pnt_t *s, i32 x, i32 y) {
    if (!s->undo_n) return;
    kmemcpy(s->img->pixels, s->undo[s->undo_n - 1], PNT_BYTES);
    switch (s->tool) {
    case T_LINE: stroke_line(s, s->ax, s->ay, x, y, s->size, s->color); break;
    case T_RECT: shape_rect(s, s->ax, s->ay, x, y, s->size, s->filled, s->color); break;
    case T_OVAL: shape_oval(s, s->ax, s->ay, x, y, s->size, s->filled, s->color); break;
    default: break;
    }
}

void app_paint_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    pnt_t *s = pnt_get(w);
    if (!s) return;
    rect_t cr = wm_client_rect(w);
    bool fresh = m && m->left_clicked;
    pnt_layout_t L;
    pnt_layout(cr, &L);
    rect_t a = pnt_canvas_area(cr, &L);

    /* Toolbar: only on the press itself, except the colour strips which scrub. */
    if (!s->down && y < cr.y + L.tb_h) {
        for (u32 id = 0; id < E_COUNT; id++) {
            rect_t r = L.r[id];
            if (!rect_contains(r, x, y)) continue;
            if (id == E_HUE || id == E_SHADE) {
                i32 rel = x - r.x - 2, span_w = r.w - 5;
                rel = imax(0, imin(rel, span_w));
                if (id == E_HUE) s->hue = (u32)rel * 359 / (u32)span_w;
                s->color = id == E_HUE ? hue_rgb(s->hue) : shade_rgb(s->hue, (u32)rel * 255 / (u32)span_w);
                if (s->tool == T_ERASE) s->tool = T_PEN;
                return;
            }
            if (!fresh) return;
            if (id < T_COUNT) set_tool(s, id);
            else if (id == E_UNDO) pnt_undo(w, s);
            else if (id == E_REDO) pnt_redo(w, s);
            else if (id == E_CLEAR) pnt_clear(w, s);
            else if (id == E_SAVE) pnt_save(w, s);
            else if (id == E_FILLED) s->filled = !s->filled;
            else if (id == E_SZ_MINUS) { if (s->size > 1) s->size = s->size > 8 ? s->size - 2 : s->size - 1; }
            else if (id == E_SZ_PLUS) { if (s->size < PNT_SIZE_MAX) s->size = s->size >= 8 ? s->size + 2 : s->size + 1; }
            else if (id >= E_SWATCH0 && id < E_SWATCH0 + 16) {
                s->color = pnt_palette[id - E_SWATCH0];
                if (s->tool == T_ERASE || s->tool == T_PICK) s->tool = T_PEN;   /* picking a colour means "draw" */
            }
            return;
        }
        return;
    }

    /* Canvas */
    i32 cx, cy;
    if (!pnt_to_canvas(a, x, y, s->down, &cx, &cy)) { if (!s->down) s->hx = s->hy = -1; return; }
    s->hx = cx; s->hy = cy;

    if (fresh && !s->down) {
        switch (s->tool) {
        case T_PICK:
            s->color = s->img->pixels[(size_t)cy * PNT_W + (size_t)cx] | 0xFF000000u;
            s->tool = T_PEN;
            say(s, "Picked colour", g_theme->muted);
            return;
        case T_FILL:
            pnt_checkpoint(s);
            flood(s, cx, cy, s->color);
            s->dirty = true; pnt_title(w, s);
            return;
        case T_PEN: case T_ERASE:
            pnt_checkpoint(s);
            s->down = true; s->lx = cx; s->ly = cy;
            disc(s, cx, cy, s->size, s->tool == T_ERASE ? PNT_WHITE : s->color);
            s->dirty = true; pnt_title(w, s);
            return;
        default:                                    /* shapes */
            pnt_checkpoint(s);
            s->down = true; s->ax = cx; s->ay = cy;
            shape_preview(s, cx, cy);
            s->dirty = true; pnt_title(w, s);
            return;
        }
    }
    if (!s->down) return;
    if (s->tool == T_PEN || s->tool == T_ERASE) {
        stroke_line(s, s->lx, s->ly, cx, cy, s->size, s->tool == T_ERASE ? PNT_WHITE : s->color);
        s->lx = cx; s->ly = cy;
    } else if (s->tool == T_LINE || s->tool == T_RECT || s->tool == T_OVAL) {
        shape_preview(s, cx, cy);
    }
}

void app_paint_release(window_t *w, i32 x, i32 y) {
    pnt_t *s = (pnt_t *)w->app_state;
    if (!s || !s->down) return;
    if (s->tool == T_LINE || s->tool == T_RECT || s->tool == T_OVAL) {
        rect_t cr = wm_client_rect(w);
        pnt_layout_t L;
        pnt_layout(cr, &L);
        i32 cx, cy;
        if (pnt_to_canvas(pnt_canvas_area(cr, &L), x, y, true, &cx, &cy)) shape_preview(s, cx, cy);
    }
    s->down = false;
    s->hx = s->hy = -1;
}

void app_paint_key(window_t *w, char c) {
    pnt_t *s = pnt_get(w);
    if (!s) return;
    switch (c) {
    case 'p': case 'P': case 'b': case 'B': set_tool(s, T_PEN); break;
    case 'e': case 'E': set_tool(s, T_ERASE); break;
    case 'l': case 'L': set_tool(s, T_LINE); break;
    case 'r': case 'R': set_tool(s, T_RECT); break;
    case 'o': case 'O': set_tool(s, T_OVAL); break;
    case 'f': case 'F': set_tool(s, T_FILL); break;
    case 'i': case 'I': set_tool(s, T_PICK); break;
    case 'u': case 'U': case 'z': case 'Z': pnt_undo(w, s); break;
    case 'y': case 'Y': pnt_redo(w, s); break;
    case 'c': case 'C': pnt_clear(w, s); break;
    case 's': case 'S': pnt_save(w, s); break;
    case 'x': case 'X': s->filled = !s->filled; break;
    case '+': case '=': case ']': if (s->size < PNT_SIZE_MAX) s->size++; break;
    case '-': case '[': if (s->size > 1) s->size--; break;
    default:
        if (c >= '1' && c <= '7') set_tool(s, (u32)(c - '1'));
        break;
    }
}

/* -- Clipboard (central Ctrl+C / X / V dispatch, see gui/clipboard.h) ------------
 * The canvas (PNT_W x PNT_H) is larger than CLIP_IMAGE_MAX_PIXELS allows, so Copy
 * stores a nearest-neighbour reduction at CLIP_W wide; Paste lays an image at the
 * canvas origin (1:1 when it fits, otherwise reduced to fit). Both go through
 * the undo stack. */
#define CLIP_W 512u
bool app_paint_clip_copy(window_t *w, bool cut) {
    pnt_t *s = pnt_get(w);
    if (!s) return false;
    u32 cw = CLIP_W, ch = (u32)PNT_H * CLIP_W / PNT_W;
    u32 *px = (u32 *)kmalloc((size_t)cw * ch * 4u);
    if (!px) return false;
    for (u32 y = 0; y < ch; y++)
        for (u32 x = 0; x < cw; x++)
            px[y * cw + x] = s->img->pixels[(size_t)(y * PNT_H / ch) * PNT_W + (size_t)(x * PNT_W / cw)];
    bool ok = clip_set_image(px, cw, ch);
    kfree(px);
    if (ok && cut) {
        pnt_checkpoint(s);
        for (u32 i = 0; i < PNT_W * PNT_H; i++) s->img->pixels[i] = PNT_WHITE;
        s->dirty = true; pnt_title(w, s);
    }
    return ok;
}

bool app_paint_clip_paste(window_t *w) {
    pnt_t *s = pnt_get(w);
    u32 iw = 0, ih = 0;
    const u32 *px = clip_image(&iw, &ih);
    if (!s || !px || !iw || !ih) return false;
    pnt_checkpoint(s);
    u32 dw = iw, dh = ih;
    if (dw > PNT_W || dh > PNT_H) {                       /* reduce to fit, keeping the aspect ratio */
        if ((u64)iw * PNT_H >= (u64)ih * PNT_W) { dw = PNT_W; dh = ih * PNT_W / iw; }
        else                                    { dh = PNT_H; dw = iw * PNT_H / ih; }
        if (!dw) dw = 1;
        if (!dh) dh = 1;
    }
    for (u32 y = 0; y < dh; y++)
        for (u32 x = 0; x < dw; x++)
            s->img->pixels[(size_t)y * PNT_W + x] = 0xFF000000u | px[(size_t)(y * ih / dh) * iw + (x * iw / dw)];
    s->dirty = true; pnt_title(w, s);
    say(s, "Pasted", g_theme->muted);
    return true;
}
