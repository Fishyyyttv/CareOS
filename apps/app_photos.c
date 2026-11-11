/* CareOS v9 -- apps/app_photos.c -- Photos: view, crop and draw on images
 *
 * Reads .bmp .tga .cri .qoi through gui/image.c and .png .jpg .gif through the
 * stb_image decoder in web/engine (web_image_decode). Whatever was opened is
 * copied into one editable 0xAARRGGBB image owned by this window; edits touch
 * only that copy, and Save writes a new 24-bit .bmp next to the original, so the
 * source file is never overwritten.
 *
 * Tools: Select (drag a box, then Crop), Pen, Line, Box. Actions: Rotate, Flip,
 * Undo (one level; pressing it again redoes), Save. With no image open the
 * window shows a library of pictures found in the home folder.
 *
 * State lives in w->app_state (ph_t). The image is always drawn fit-to-view, so
 * every mouse point is mapped screen -> image through ph_view().
 */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "image.h"
#include "image_qoi.h"
#include "../web/engine/web.h"

#define PH_ROW_H      38
#define PH_TB_H       (PH_ROW_H * 2)
#define PH_SB_H       28
#define PH_BTN_W      60
#define PH_BTN_H      28
#define PH_BTN_GAP    4
#define PH_PAL_N      8
#define PH_PAL_GAP    18
#define PH_PAL_R      7
#define PH_MAX_PIXELS (2048u * 2048u)    /* larger images are shrunk on open */
#define PH_LIB_MAX    48
#define PH_LIB_TOP    76
#define PH_LIB_ROW    40

enum { PH_SEL = 0, PH_PEN = 1, PH_LINE = 2, PH_BOX = 3 };
/* Toolbar button ids: row 1 = 0..4, row 2 = 5..9 (ph_btn_rect lays them out). */
enum { B_OPEN = 0, B_SEL, B_PEN, B_LINE, B_BOX, B_CROP, B_ROT, B_FLIP, B_UNDO, B_SAVE, B_COUNT };

static const char *const ph_btn_label[B_COUNT] = {
    "Open", "Select", "Pen", "Line", "Box", "Crop", "Rotate", "Flip", "Undo", "Save"
};

static const u32 ph_palette[PH_PAL_N] = {
    0xff000000, 0xffffffff, 0xffff3030, 0xff22cc55,
    0xff4a6fff, 0xfffbba00, 0xff22d3ee, 0xffa78bfa
};

typedef struct {
    image_t *img;                 /* working copy; NULL = library view */
    image_t *undo;                /* snapshot swapped by Undo */
    char     path[FS_PATH_MAX];   /* where it came from / was last saved ("" = new) */
    char     status[96];
    u32      status_col;
    u32      tool, color, brush;
    bool     lib_mode;            /* show the library even though an image is open */
    bool     dirty;
    bool     has_sel, dragging;
    i32      ax, ay, bx, by;      /* drag anchor and current point, image coords */
    i32      lx, ly;              /* previous pen point */
    u32      lib_n;
    char     lib[PH_LIB_MAX][FS_PATH_MAX];
} ph_t;

/* -- State ----------------------------------------------------------------- */

static ph_t *ph_get(window_t *w) {
    if (!w->app_state) {
        ph_t *s = (ph_t *)kmalloc(sizeof(ph_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof(*s));
        s->tool = PH_SEL;
        s->color = 2;
        s->brush = 3;
        w->app_state = s;
    }
    return (ph_t *)w->app_state;
}

static void ph_say(ph_t *s, const char *msg, u32 col) {
    kstrncpy(s->status, msg, sizeof(s->status) - 1);
    s->status[sizeof(s->status) - 1] = '\0';
    s->status_col = col;
}

static const char *ph_base(const char *path) {
    const char *sl = kstrrchr(path, '/');
    return sl ? sl + 1 : path;
}

static void ph_title(window_t *w, ph_t *s) {
    char t[32];
    const char *n = s->path[0] ? ph_base(s->path) : (s->img ? "New canvas" : "");
    if (!n[0]) {
        kstrcpy(t, "Photos");
    } else {
        u32 l = 0;
        if (s->dirty) { t[0] = '*'; t[1] = ' '; l = 2; }
        kstrncpy(t + l, n, 31 - l);
        t[31] = '\0';
    }
    kstrncpy(w->title, t, sizeof(w->title) - 1);
    w->title[sizeof(w->title) - 1] = '\0';
}

static bool ph_in_library(const ph_t *s) { return !s->img || s->lib_mode; }

/* -- Image helpers --------------------------------------------------------- */

static image_t *ph_clone(const image_t *src) {
    image_t *c = image_create(src->width, src->height);
    if (c) kmemcpy(c->pixels, src->pixels, (size_t)src->width * src->height * 4u);
    return c;
}

/* Make `img` safe to edit: it must own its pixels and fit PH_MAX_PIXELS. */
static image_t *ph_editable(image_t *img, bool *shrunk) {
    *shrunk = false;
    if (!img) return NULL;
    u64 npx = (u64)img->width * img->height;
    if (npx > PH_MAX_PIXELS) {
        u32 k = 2;
        while ((u64)(img->width / k) * (img->height / k) > PH_MAX_PIXELS) k++;
        u32 nw = img->width / k, nh = img->height / k;
        image_t *sm = (nw && nh) ? image_scaled(img, nw, nh) : NULL;
        image_free(img);
        *shrunk = true;
        return sm;
    }
    if (img->flags & IMG_OWNS_PIXELS) return img;
    image_t *c = ph_clone(img);
    image_free(img);
    return c;
}

static image_t *ph_decode_qoi(const u8 *b, u32 len) {
    if (len < 22) return NULL;
    u32 w = ((u32)b[4] << 24) | ((u32)b[5] << 16) | ((u32)b[6] << 8) | b[7];
    u32 h = ((u32)b[8] << 24) | ((u32)b[9] << 16) | ((u32)b[10] << 8) | b[11];
    if (!w || !h || w > IMAGE_MAX_DIM || h > IMAGE_MAX_DIM) return NULL;
    image_t *img = image_create(w, h);
    if (!img) return NULL;
    u32 qw, qh;
    if (qoi_decode_argb(b, len, img->pixels, w * h * 4u, &qw, &qh) != 0) {
        image_free(img);
        return NULL;
    }
    return img;
}

static void ph_snapshot(ph_t *s) {
    if (!s->img) return;
    if (s->undo) { image_free(s->undo); s->undo = NULL; }
    s->undo = ph_clone(s->img);
}

static void ph_set_image(window_t *w, ph_t *s, image_t *img, const char *path) {
    if (s->img)  image_free(s->img);
    if (s->undo) image_free(s->undo);
    s->img = img;
    s->undo = NULL;
    s->lib_mode = false;
    s->has_sel = s->dragging = false;
    s->dirty = false;
    kstrncpy(s->path, path ? path : "", sizeof(s->path) - 1);
    s->path[sizeof(s->path) - 1] = '\0';
    u32 m = img->width > img->height ? img->width : img->height;
    s->brush = m / 160 < 1 ? 1 : (m / 160 > 32 ? 32 : m / 160);
    ph_title(w, s);
}

static bool ph_load(window_t *w, ph_t *s, const char *path) {
    fs_node_t *n = vfs_resolve_path(path);
    if (!n || n->type != FS_FILE || n->size < 16) { ph_say(s, "Can't read that file", g_theme->error); return false; }
    const u8 *b = (const u8 *)vfs_file_str(n);
    u32 len = n->size;
    if (!b) { ph_say(s, "Can't read that file", g_theme->error); return false; }

    image_t *img = NULL;
    if (b[0] == 'q' && b[1] == 'o' && b[2] == 'i' && b[3] == 'f') img = ph_decode_qoi(b, len);
    else img = image_load_mem(b, len, true);
    if (!img) {                                  /* PNG / JPEG / GIF */
        int dw = 0, dh = 0, shrink = 1;
        uint32_t *px = web_image_decode(b, len, &dw, &dh, &shrink);
        if (px) {
            img = image_create((u32)dw, (u32)dh);
            if (img) kmemcpy(img->pixels, px, (size_t)dw * dh * 4u);
            web_image_free(px);
        }
    }
    if (!img) { ph_say(s, "Unsupported or damaged image", g_theme->error); return false; }

    bool shrunk;
    img = ph_editable(img, &shrunk);
    if (!img) { ph_say(s, "Out of memory", g_theme->error); return false; }
    ph_set_image(w, s, img, path);
    ph_say(s, shrunk ? "Opened (shrunk to fit memory limits)" : "Opened", g_theme->muted);
    return true;
}

/* -- Library --------------------------------------------------------------- */

static bool ph_is_image_name(const char *name) {
    const char *dot = kstrrchr(name, '.');
    if (!dot || dot == name) return false;
    char e[8]; u32 i = 0;
    for (dot++; *dot && i < 7; dot++, i++) e[i] = (*dot >= 'A' && *dot <= 'Z') ? (char)(*dot + 32) : *dot;
    e[i] = '\0';
    static const char *const ex[] = { "bmp", "tga", "cri", "qoi", "png", "jpg", "jpeg", "gif" };
    for (u32 k = 0; k < sizeof ex / sizeof ex[0]; k++)
        if (!kstrcmp(e, ex[k])) return true;
    return false;
}

static void ph_scan_dir(ph_t *s, const char *dir) {
    fs_node_t *d = vfs_resolve_path(dir);
    if (!d || d->type != FS_DIR) return;
    for (u32 i = 0; i < d->child_count && s->lib_n < PH_LIB_MAX; i++) {
        fs_node_t *c = d->children[i];
        if (c->type != FS_FILE || !ph_is_image_name(c->name)) continue;
        char *out = s->lib[s->lib_n];
        kstrncpy(out, dir, FS_PATH_MAX - 2);
        out[FS_PATH_MAX - 2] = '\0';
        u32 l = (u32)kstrlen(out);
        if (l && out[l - 1] != '/') { out[l++] = '/'; out[l] = '\0'; }
        kstrncpy(out + l, c->name, FS_PATH_MAX - 1 - l);
        out[FS_PATH_MAX - 1] = '\0';
        s->lib_n++;
    }
}

static void ph_scan(ph_t *s) {
    char home[64], sub[96];
    s->lib_n = 0;
    app_home_path(home);
    ph_scan_dir(s, home);
    const char *subs[] = { "/Pictures", "/Downloads", "/pictures" };
    for (u32 i = 0; i < 3; i++) {
        kstrcpy(sub, home);
        kstrcpy(sub + kstrlen(sub), subs[i]);
        ph_scan_dir(s, sub);
    }
    ph_scan_dir(s, "/");
}

static void ph_new_canvas(window_t *w, ph_t *s) {
    image_t *img = image_create(640, 480);
    if (!img) { ph_say(s, "Out of memory", g_theme->error); return; }
    for (u32 i = 0; i < 640u * 480u; i++) img->pixels[i] = 0xffffffffu;
    img->format = IMG_FMT_XRGB32;
    ph_set_image(w, s, img, "");
    ph_say(s, "New 640x480 canvas", g_theme->muted);
}

/* -- Pixel drawing --------------------------------------------------------- */

static void ph_disc(image_t *im, i32 cx, i32 cy, i32 r, u32 c) {
    for (i32 dy = -r; dy <= r; dy++)
        for (i32 dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy > r * r + r) continue;
            i32 x = cx + dx, y = cy + dy;
            if (x >= 0 && y >= 0 && (u32)x < im->width && (u32)y < im->height)
                im->pixels[(u32)y * im->width + (u32)x] = c;
        }
}

static void ph_line(image_t *im, i32 x0, i32 y0, i32 x1, i32 y1, i32 r, u32 c) {
    i32 dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    i32 dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    i32 err = dx + dy;
    for (;;) {
        ph_disc(im, x0, y0, r, c);
        if (x0 == x1 && y0 == y1) break;
        i32 e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void ph_box(image_t *im, i32 x0, i32 y0, i32 x1, i32 y1, i32 r, u32 c) {
    ph_line(im, x0, y0, x1, y0, r, c);
    ph_line(im, x1, y0, x1, y1, r, c);
    ph_line(im, x1, y1, x0, y1, r, c);
    ph_line(im, x0, y1, x0, y0, r, c);
}

/* -- Edits ----------------------------------------------------------------- */

static void ph_sel_rect(const ph_t *s, i32 *x0, i32 *y0, i32 *x1, i32 *y1) {
    *x0 = s->ax < s->bx ? s->ax : s->bx;  *x1 = s->ax < s->bx ? s->bx : s->ax;
    *y0 = s->ay < s->by ? s->ay : s->by;  *y1 = s->ay < s->by ? s->by : s->ay;
}

static void ph_mark(window_t *w, ph_t *s) { s->dirty = true; ph_title(w, s); }

static void ph_crop(window_t *w, ph_t *s) {
    if (!s->img || !s->has_sel) { ph_say(s, "Use Select to drag a box first", g_theme->warning); return; }
    i32 x0, y0, x1, y1;
    ph_sel_rect(s, &x0, &y0, &x1, &y1);
    u32 cw = (u32)(x1 - x0 + 1), ch = (u32)(y1 - y0 + 1);
    image_t *n = image_create(cw, ch);
    if (!n) { ph_say(s, "Out of memory", g_theme->error); return; }
    for (u32 y = 0; y < ch; y++)
        kmemcpy(n->pixels + (size_t)y * cw,
                s->img->pixels + (size_t)((u32)y0 + y) * s->img->width + (u32)x0, (size_t)cw * 4u);
    n->format = s->img->format;
    ph_snapshot(s);
    image_free(s->img);
    s->img = n;
    s->has_sel = s->dragging = false;
    char m[48]; ksprintf(m, "Cropped to %ux%u", cw, ch);
    ph_say(s, m, g_theme->muted);
    ph_mark(w, s);
}

static void ph_rotate(window_t *w, ph_t *s) {
    if (!s->img) return;
    u32 iw = s->img->width, ih = s->img->height;
    image_t *n = image_create(ih, iw);
    if (!n) { ph_say(s, "Out of memory", g_theme->error); return; }
    for (u32 y = 0; y < ih; y++)
        for (u32 x = 0; x < iw; x++)
            n->pixels[(size_t)x * ih + (ih - 1 - y)] = s->img->pixels[(size_t)y * iw + x];
    n->format = s->img->format;
    ph_snapshot(s);
    image_free(s->img);
    s->img = n;
    s->has_sel = s->dragging = false;
    ph_say(s, "Rotated 90 degrees", g_theme->muted);
    ph_mark(w, s);
}

static void ph_flip(window_t *w, ph_t *s, bool vertical) {
    if (!s->img) return;
    u32 iw = s->img->width, ih = s->img->height;
    ph_snapshot(s);
    u32 *p = s->img->pixels;
    if (vertical) {
        for (u32 y = 0; y < ih / 2; y++)
            for (u32 x = 0; x < iw; x++) {
                u32 t = p[(size_t)y * iw + x];
                p[(size_t)y * iw + x] = p[(size_t)(ih - 1 - y) * iw + x];
                p[(size_t)(ih - 1 - y) * iw + x] = t;
            }
    } else {
        for (u32 y = 0; y < ih; y++)
            for (u32 x = 0; x < iw / 2; x++) {
                u32 t = p[(size_t)y * iw + x];
                p[(size_t)y * iw + x] = p[(size_t)y * iw + (iw - 1 - x)];
                p[(size_t)y * iw + (iw - 1 - x)] = t;
            }
    }
    s->has_sel = s->dragging = false;
    ph_say(s, vertical ? "Flipped vertically" : "Flipped horizontally", g_theme->muted);
    ph_mark(w, s);
}

static void ph_undo(window_t *w, ph_t *s) {
    if (!s->img || !s->undo) { ph_say(s, "Nothing to undo", g_theme->warning); return; }
    image_t *t = s->img; s->img = s->undo; s->undo = t;   /* a second Undo redoes */
    s->has_sel = s->dragging = false;
    ph_say(s, "Undone (press again to redo)", g_theme->muted);
    ph_mark(w, s);
}

/* -- Saving ---------------------------------------------------------------- */

static bool ph_write_bmp(const image_t *im, const char *path) {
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
            u32 p = im->pixels[(size_t)y * w + x], a = p >> 24;
            u32 r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            if (a != 255) {                                        /* flatten onto white */
                r = (r * a + 255u * (255u - a)) / 255u;
                g = (g * a + 255u * (255u - a)) / 255u;
                b = (b * a + 255u * (255u - a)) / 255u;
            }
            o[x * 3] = (u8)b; o[x * 3 + 1] = (u8)g; o[x * 3 + 2] = (u8)r;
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

/* "<dir>/<base>_edit.bmp"; a brand-new canvas goes to "<home>/untitled.bmp". */
static void ph_out_path(const ph_t *s, char *out) {
    if (!s->path[0]) {
        app_home_path(out);
        kstrcpy(out + kstrlen(out), "/untitled.bmp");
        return;
    }
    kstrncpy(out, s->path, FS_PATH_MAX - 16);
    out[FS_PATH_MAX - 16] = '\0';
    char *dot = kstrrchr(out, '.');
    char *sl  = kstrrchr(out, '/');
    if (dot && (!sl || dot > sl)) *dot = '\0';
    u32 l = (u32)kstrlen(out);
    if (!(l >= 5 && !kstrcmp(out + l - 5, "_edit"))) kstrcpy(out + l, "_edit");
    kstrcpy(out + kstrlen(out), ".bmp");
}

static void ph_save(window_t *w, ph_t *s) {
    if (!s->img) return;
    char out[FS_PATH_MAX];
    ph_out_path(s, out);
    if (ph_write_bmp(s->img, out)) {
        kstrncpy(s->path, out, sizeof(s->path) - 1);
        s->path[sizeof(s->path) - 1] = '\0';
        s->dirty = false;
        char m[96]; ksprintf(m, "Saved %s", ph_base(out));
        ph_say(s, m, g_theme->success);
        ph_title(w, s);
    } else {
        ph_say(s, "Save failed (disk full or folder missing)", g_theme->error);
    }
}

/* -- Geometry -------------------------------------------------------------- */

static rect_t ph_canvas(rect_t cr) {
    return rect_make(cr.x, cr.y + PH_TB_H + 1, cr.w, cr.h - PH_TB_H - 1 - PH_SB_H);
}

/* Where the fit-to-view image lands inside the canvas. */
static void ph_view(const ph_t *s, rect_t c, i32 *ox, i32 *oy, i32 *dw, i32 *dh) {
    i32 aw = c.w - 16, ah = c.h - 16;
    if (aw < 1) aw = 1;
    if (ah < 1) ah = 1;
    i32 iw = (i32)s->img->width, ih = (i32)s->img->height;
    if (iw * ah >= ih * aw) { *dw = aw; *dh = ih * aw / iw; }
    else                    { *dh = ah; *dw = iw * ah / ih; }
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    *ox = c.x + (c.w - *dw) / 2;
    *oy = c.y + (c.h - *dh) / 2;
}

static void ph_to_image(const ph_t *s, rect_t c, i32 sx, i32 sy, i32 *ix, i32 *iy) {
    i32 ox, oy, dw, dh;
    ph_view(s, c, &ox, &oy, &dw, &dh);
    i32 x = (sx - ox) * (i32)s->img->width / dw;
    i32 y = (sy - oy) * (i32)s->img->height / dh;
    i32 mx = (i32)s->img->width - 1, my = (i32)s->img->height - 1;
    *ix = x < 0 ? 0 : (x > mx ? mx : x);
    *iy = y < 0 ? 0 : (y > my ? my : y);
}

static rect_t ph_btn_rect(rect_t cr, u32 id) {
    u32 row = id / 5, col = id % 5;
    return rect_make(cr.x + 8 + (i32)col * (PH_BTN_W + PH_BTN_GAP),
                     cr.y + (i32)row * PH_ROW_H + (PH_ROW_H - PH_BTN_H) / 2, PH_BTN_W, PH_BTN_H);
}

static i32 ph_pal_x(rect_t cr) { return cr.x + cr.w - PH_PAL_N * PH_PAL_GAP - 4; }

static rect_t ph_size_btn(rect_t cr, bool plus) {
    return rect_make(cr.x + cr.w - (plus ? 28 : 100), cr.y + (PH_ROW_H - PH_BTN_H) / 2, 22, PH_BTN_H);
}

static rect_t ph_lib_new_btn(rect_t cr) { return rect_make(cr.x + cr.w - 18 - 108, cr.y + 20, 108, 28); }
static rect_t ph_lib_back_btn(rect_t cr) { return rect_make(cr.x + cr.w - 18 - 108 - 78, cr.y + 20, 72, 28); }

/* -- Drawing --------------------------------------------------------------- */

static void ph_button(rect_t r, const char *label, bool sel, bool enabled) {
    /* Next: a neutral control; the chosen tool takes the accent tint. */
    i32 mx, my; wm_pointer(&mx, &my);
    u32 bg = sel ? g_theme->ac_soft : ((enabled && rect_contains(r, mx, my)) ? g_theme->hover2 : g_theme->card);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, 7, bg);
    if (!sel) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, 7, tk_hair(bg));
    i32 tw = gfx_str_role_width(label, FONT_ROLE_UI, 0, FONT_W_BOLD);
    gfx_str_role(r.x + (r.w - tw) / 2, r.y + (r.h - gfx_role_line_h(FONT_ROLE_UI, 0)) / 2, label,
                 sel ? g_theme->ac_tx : (enabled ? g_theme->ink : g_theme->tx3), FONT_ROLE_UI, 0, FONT_W_BOLD);
}

static void ph_draw_library(window_t *w, ph_t *s, rect_t cr) {
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    gfx_str_role(cr.x + 18, cr.y + 16, "Photos", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    gfx_str_role_fit(cr.x + 18, cr.y + 16 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 2, cr.w - 36 - 210,
                     "Pick a picture to open it, or start a blank canvas.", g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    ph_button(ph_lib_new_btn(cr), "New canvas", false, true);
    if (s->img) ph_button(ph_lib_back_btn(cr), "Back", false, true);

    if (s->lib_n == 0) {
        gfx_str_role_fit(cr.x + 18, cr.y + PH_LIB_TOP + 8, cr.w - 36,
                         "No pictures found. Open one from Files, or press N for a new canvas.",
                         g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    i32 vis = (cr.h - PH_LIB_TOP) / PH_LIB_ROW;
    if (vis < 1) vis = 1;
    i32 maxs = (i32)s->lib_n > vis ? (i32)s->lib_n - vis : 0;
    if ((i32)w->scroll > maxs) w->scroll = (u32)maxs;
    gfx_set_clip(cr.x, cr.y + PH_LIB_TOP, cr.w, cr.h - PH_LIB_TOP);
    for (i32 r = 0; r < vis && (u32)((i32)w->scroll + r) < s->lib_n; r++) {
        const char *p = s->lib[(u32)w->scroll + (u32)r];
        i32 y = cr.y + PH_LIB_TOP + r * PH_LIB_ROW;
        i32 rh = PH_LIB_ROW - 4, lh1 = gfx_role_line_h(FONT_ROLE_UI, 1);
        i32 pmx, pmy; wm_pointer(&pmx, &pmy);
        bool hot = pmx >= cr.x + 14 && pmx < cr.x + cr.w - 14 && pmy >= y && pmy < y + rh;
        gfx_rect_rounded(cr.x + 14, y, cr.w - 28, rh, TK_R_CONTROL, hot ? g_theme->hover2 : g_theme->card);
        ui_glyph(UI_GLYPH_IMAGE, cr.x + 24, y + (rh - 16) / 2, 16, g_theme->ink2);
        gfx_str_role_fit(cr.x + 50, y + (rh - lh1) / 2, cr.w / 2 - 60, ph_base(p), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(cr.x + cr.w / 2, y + (rh - gfx_role_line_h(FONT_ROLE_UI, 0)) / 2, cr.w / 2 - 28, p, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
    gfx_clear_clip();
}

static void ph_draw_overlay(const ph_t *s, i32 ox, i32 oy, i32 dw, i32 dh) {
    i32 iw = (i32)s->img->width, ih = (i32)s->img->height;
    if (s->tool == PH_SEL && s->has_sel) {
        i32 x0, y0, x1, y1;
        ph_sel_rect(s, &x0, &y0, &x1, &y1);
        i32 sx0 = ox + x0 * dw / iw, sx1 = ox + (x1 + 1) * dw / iw;
        i32 sy0 = oy + y0 * dh / ih, sy1 = oy + (y1 + 1) * dh / ih;
        if (sy0 > oy)           gfx_rect_alpha(ox, oy, dw, sy0 - oy, COL_BLACK, 140);
        if (sy1 < oy + dh)      gfx_rect_alpha(ox, sy1, dw, oy + dh - sy1, COL_BLACK, 140);
        if (sx0 > ox)           gfx_rect_alpha(ox, sy0, sx0 - ox, sy1 - sy0, COL_BLACK, 140);
        if (sx1 < ox + dw)      gfx_rect_alpha(sx1, sy0, ox + dw - sx1, sy1 - sy0, COL_BLACK, 140);
        gfx_rect_outline(sx0, sy0, sx1 - sx0, sy1 - sy0, 0xFFFFFF);
        if (sx1 - sx0 > 4 && sy1 - sy0 > 4)
            gfx_rect_outline(sx0 + 1, sy0 + 1, sx1 - sx0 - 2, sy1 - sy0 - 2, g_theme->ac);
    } else if (s->dragging && (s->tool == PH_LINE || s->tool == PH_BOX)) {
        u32 col = ph_palette[s->color] & 0xffffff;
        i32 ax = ox + s->ax * dw / iw + dw / iw / 2, ay = oy + s->ay * dh / ih + dh / ih / 2;
        i32 bx = ox + s->bx * dw / iw + dw / iw / 2, by = oy + s->by * dh / ih + dh / ih / 2;
        if (s->tool == PH_LINE) {
            gfx_line(ax, ay, bx, by, col);
        } else {
            i32 x0 = ax < bx ? ax : bx, y0 = ay < by ? ay : by;
            gfx_rect_outline(x0, y0, (ax < bx ? bx - ax : ax - bx) + 1, (ay < by ? by - ay : ay - by) + 1, col);
        }
    }
}

void app_photos_init(window_t *w) {
    ph_t *s = ph_get(w);
    if (!s) return;
    ph_scan(s);
    ph_say(s, "Ready", g_theme->muted);
}

void app_photos_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    ph_t *s = ph_get(w);
    if (!s) {
        gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
        gfx_str_role(cr.x + 18, cr.y + 16, "Not enough memory to open Photos", g_theme->error, FONT_ROLE_UI, 1, FONT_W_BOLD);
        return;
    }
    if (ph_in_library(s)) { ph_draw_library(w, s, cr); return; }

    /* Toolbar */
    gfx_rect(cr.x, cr.y, cr.w, PH_TB_H, g_theme->pane);
    gfx_hline(cr.x, cr.y + PH_TB_H, cr.w, g_theme->line);
    for (u32 i = 0; i < B_COUNT; i++) {
        bool sel = (i >= B_SEL && i <= B_BOX && s->tool == i - B_SEL);
        bool en = true;
        if (i == B_CROP) en = s->has_sel;
        if (i == B_UNDO) en = s->undo != NULL;
        ph_button(ph_btn_rect(cr, i), ph_btn_label[i], sel, en);
    }
    char sz[12]; ksprintf(sz, "%u", s->brush);
    ph_button(ph_size_btn(cr, false), "-", false, true);
    ph_button(ph_size_btn(cr, true), "+", false, true);
    rect_t mr = ph_size_btn(cr, false);
    gfx_str_role(mr.x + 22 + (50 - gfx_str_role_width(sz, FONT_ROLE_UI, 1, FONT_W_BOLD)) / 2, mr.y + (PH_BTN_H - gfx_role_line_h(FONT_ROLE_UI, 1)) / 2, sz,
                 g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    for (u32 i = 0; i < PH_PAL_N; i++) {
        i32 px = ph_pal_x(cr) + (i32)i * PH_PAL_GAP + PH_PAL_R;
        i32 py = cr.y + PH_ROW_H + PH_ROW_H / 2;
        gfx_circle_fill(px, py, PH_PAL_R, ph_palette[i] & 0xffffff);
        gfx_circle(px, py, PH_PAL_R, tk_hair2(g_theme->pane));
        if (i == s->color) {                       /* the chosen colour: a ring a little way out */
            gfx_circle(px, py, PH_PAL_R + 3, g_theme->ink);
            gfx_circle(px, py, PH_PAL_R + 2, g_theme->ink);
        }
    }

    /* Canvas */
    rect_t c = ph_canvas(cr);
    gfx_rect(c.x, c.y, c.w, c.h, g_theme->field);
    i32 ox, oy, dw, dh;
    ph_view(s, c, &ox, &oy, &dw, &dh);
    gfx_set_clip(c.x, c.y, c.w, c.h);
    gfx_rect(ox - 1, oy - 1, dw + 2, dh + 2, g_theme->line2);
    gfx_rect(ox, oy, dw, dh, 0xffffff);                 /* under transparent pixels */
    gfx_draw_image_scaled(s->img, ox, oy, dw, dh);
    ph_draw_overlay(s, ox, oy, dw, dh);
    gfx_clear_clip();

    /* Status bar */
    i32 sy = cr.y + cr.h - PH_SB_H;
    gfx_rect(cr.x, sy, cr.w, PH_SB_H, g_theme->window_body);
    gfx_hline(cr.x, sy, cr.w, g_theme->line);
    char info[64];
    if (s->has_sel) {
        i32 x0, y0, x1, y1;
        ph_sel_rect(s, &x0, &y0, &x1, &y1);
        ksprintf(info, "%ux%u   sel %dx%d", s->img->width, s->img->height, x1 - x0 + 1, y1 - y0 + 1);
    } else {
        ksprintf(info, "%ux%u", s->img->width, s->img->height);
    }
    i32 sty = sy + (PH_SB_H - gfx_role_line_h(FONT_ROLE_UI, 0)) / 2;
    gfx_str_role(cr.x + 12, sty, info, g_theme->ink2, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
    i32 ix = cr.x + 12 + gfx_str_role_width(info, FONT_ROLE_MONO, 0, FONT_W_REGULAR) + 20;
    gfx_str_role_fit(ix, sty, cr.x + cr.w - ix - 12, s->status, s->status_col, FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* -- Input ----------------------------------------------------------------- */

static bool ph_hit(rect_t r, i32 x, i32 y) { return rect_contains(r, x, y); }

static void ph_do_button(window_t *w, ph_t *s, u32 id) {
    switch (id) {
    case B_OPEN: s->lib_mode = true; ph_scan(s); w->scroll = 0; break;
    case B_SEL: case B_PEN: case B_LINE: case B_BOX:
        s->tool = id - B_SEL; s->dragging = false;
        if (s->tool != PH_SEL) s->has_sel = false;
        break;
    case B_CROP: ph_crop(w, s); break;
    case B_ROT:  ph_rotate(w, s); break;
    case B_FLIP: ph_flip(w, s, false); break;
    case B_UNDO: ph_undo(w, s); break;
    case B_SAVE: ph_save(w, s); break;
    }
}

void app_photos_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    ph_t *s = ph_get(w);
    if (!s) return;
    rect_t cr = wm_client_rect(w);
    bool fresh = m && m->left_clicked;

    if (ph_in_library(s)) {
        if (!fresh) return;
        if (ph_hit(ph_lib_new_btn(cr), x, y)) { ph_new_canvas(w, s); return; }
        if (s->img && ph_hit(ph_lib_back_btn(cr), x, y)) { s->lib_mode = false; return; }
        if (y < cr.y + PH_LIB_TOP) return;
        u32 idx = (u32)w->scroll + (u32)((y - cr.y - PH_LIB_TOP) / PH_LIB_ROW);
        if (idx < s->lib_n) {
            char p[FS_PATH_MAX];
            kstrcpy(p, s->lib[idx]);
            ph_load(w, s, p);
        }
        return;
    }

    if (y < cr.y + PH_TB_H) {
        if (!fresh) return;
        for (u32 i = 0; i < B_COUNT; i++)
            if (ph_hit(ph_btn_rect(cr, i), x, y)) { ph_do_button(w, s, i); return; }
        if (ph_hit(ph_size_btn(cr, false), x, y)) { if (s->brush > 1) s->brush--; return; }
        if (ph_hit(ph_size_btn(cr, true), x, y))  { if (s->brush < 64) s->brush++; return; }
        for (u32 i = 0; i < PH_PAL_N; i++) {
            i32 px = ph_pal_x(cr) + (i32)i * PH_PAL_GAP + PH_PAL_R;
            i32 py = cr.y + PH_ROW_H + PH_ROW_H / 2;
            if (x >= px - PH_PAL_R - 3 && x < px + PH_PAL_R + 3 && y >= py - PH_PAL_R - 3 && y < py + PH_PAL_R + 3) {
                s->color = i;
                return;
            }
        }
        return;
    }

    rect_t c = ph_canvas(cr);
    i32 ix, iy;
    if (fresh) {
        i32 ox, oy, dw, dh;
        ph_view(s, c, &ox, &oy, &dw, &dh);
        if (x < ox || y < oy || x >= ox + dw || y >= oy + dh) return;   /* start on the image */
        ph_to_image(s, c, x, y, &ix, &iy);
        s->dragging = true;
        s->ax = s->bx = s->lx = ix;
        s->ay = s->by = s->ly = iy;
        switch (s->tool) {
        case PH_SEL: s->has_sel = true; break;
        case PH_PEN:
            ph_snapshot(s);
            ph_disc(s->img, ix, iy, (i32)s->brush / 2, ph_palette[s->color]);
            ph_mark(w, s);
            break;
        default: break;
        }
        return;
    }
    if (!s->dragging) return;
    ph_to_image(s, c, x, y, &ix, &iy);
    s->bx = ix; s->by = iy;
    if (s->tool == PH_PEN) {
        ph_line(s->img, s->lx, s->ly, ix, iy, (i32)s->brush / 2, ph_palette[s->color]);
        s->lx = ix; s->ly = iy;
    }
}

/* Left button let go: commit the drag. wm.c calls this on the focused window. */
void app_photos_release(window_t *w, i32 x, i32 y) {
    ph_t *s = ph_get(w);
    if (!s || !s->dragging || !s->img) return;
    rect_t c = ph_canvas(wm_client_rect(w));
    i32 ix, iy;
    ph_to_image(s, c, x, y, &ix, &iy);
    s->bx = ix; s->by = iy;
    s->dragging = false;
    switch (s->tool) {
    case PH_SEL:
        if (s->ax == s->bx || s->ay == s->by) { s->has_sel = false; break; }   /* a click, not a box */
        { char m[64]; i32 x0, y0, x1, y1; ph_sel_rect(s, &x0, &y0, &x1, &y1);
          ksprintf(m, "Selected %dx%d - press Crop (or Enter)", x1 - x0 + 1, y1 - y0 + 1);
          ph_say(s, m, g_theme->muted); }
        break;
    case PH_LINE:
        ph_snapshot(s);
        ph_line(s->img, s->ax, s->ay, s->bx, s->by, (i32)s->brush / 2, ph_palette[s->color]);
        ph_mark(w, s);
        break;
    case PH_BOX:
        ph_snapshot(s);
        ph_box(s->img, s->ax, s->ay, s->bx, s->by, (i32)s->brush / 2, ph_palette[s->color]);
        ph_mark(w, s);
        break;
    default: break;
    }
}

void app_photos_key(window_t *w, char c) {
    ph_t *s = ph_get(w);
    if (!s) return;
    if (ph_in_library(s)) {
        if (c == 'n' || c == 'N') ph_new_canvas(w, s);
        else if (c == 27 && s->img) s->lib_mode = false;
        return;
    }
    switch (c) {
    case '1': ph_do_button(w, s, B_SEL);  break;
    case '2': ph_do_button(w, s, B_PEN);  break;
    case '3': ph_do_button(w, s, B_LINE); break;
    case '4': ph_do_button(w, s, B_BOX);  break;
    case '+': case '=': if (s->brush < 64) s->brush++; break;
    case '-': if (s->brush > 1) s->brush--; break;
    case 'c': case 'C': case '\n': case '\r': ph_crop(w, s); break;
    case 'r': case 'R': ph_rotate(w, s); break;
    case 'f': case 'F': ph_flip(w, s, false); break;
    case 'v': case 'V': ph_flip(w, s, true); break;
    case 'u': case 'U': case 'z': case 'Z': ph_undo(w, s); break;
    case 's': case 'S': ph_save(w, s); break;
    case 'o': case 'O': ph_do_button(w, s, B_OPEN); break;
    case 27: s->has_sel = s->dragging = false; break;
    default: break;
    }
}

void app_photos_close(window_t *w) {
    ph_t *s = (ph_t *)w->app_state;
    if (!s) return;
    if (s->img)  { image_free(s->img);  s->img = NULL; }
    if (s->undo) { image_free(s->undo); s->undo = NULL; }
    /* wm_finish_close() kfree()s app_state itself. */
}

/* Open Photos on `path` (Files calls this for image files); NULL = library. */
window_t *app_photos_open(const char *path) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H, ww, wh;
    app_default_size(APP_PHOTOS, sw, sh, &ww, &wh);
    window_t *w = wm_open(APP_PHOTOS, "Photos", (sw - ww) / 2, (sh - wh) / 2 - 10, ww, wh);
    if (!w) return NULL;
    ph_t *s = ph_get(w);
    if (s && path && path[0]) ph_load(w, s, path);
    return w;
}

/* For the session file: the picture this window shows, and loading one back. */
void app_photos_doc(window_t *w, char *out, u32 cap) {
    ph_t *s = ph_get(w);
    out[0] = '\0';
    if (s && s->img && s->path[0]) { kstrncpy(out, s->path, cap - 1); out[cap - 1] = '\0'; }
}
bool app_photos_load(window_t *w, const char *path) {
    ph_t *s = ph_get(w);
    return s && path && path[0] && ph_load(w, s, path);
}

/* -- Clipboard (central Ctrl+C / X / V dispatch, see gui/clipboard.h) ------------ */
bool app_photos_clip_copy(window_t *w, bool cut) {
    (void)cut;
    ph_t *s = ph_get(w);
    if (!s || !s->img) return false;
    image_t *src = s->img, *tmp = NULL;
    if ((u64)src->width * src->height > CLIP_IMAGE_MAX_PIXELS) {
        u32 k = 2;
        while ((u64)(src->width / k) * (src->height / k) > CLIP_IMAGE_MAX_PIXELS) k++;
        tmp = image_scaled(src, src->width / k, src->height / k);
        if (!tmp) return false;
        src = tmp;
    }
    bool ok = clip_set_image(src->pixels, src->width, src->height);
    if (tmp) image_free(tmp);
    return ok;
}

bool app_photos_clip_paste(window_t *w) {
    u32 iw = 0, ih = 0;
    const u32 *px = clip_image(&iw, &ih);
    if (!px) return false;
    ph_t *s = ph_get(w);
    if (!s) return false;
    if (s->img && s->dirty) {                    /* never overwrite unsaved edits */
        w = app_photos_open(NULL);
        s = w ? ph_get(w) : NULL;
        if (!s) return false;
    }
    image_t *img = image_create(iw, ih);
    if (!img) { ph_say(s, "Out of memory", g_theme->error); return true; }
    for (u32 i = 0; i < iw * ih; i++) img->pixels[i] = 0xFF000000u | (px[i] & 0x00FFFFFFu);
    img->format = IMG_FMT_XRGB32;
    ph_set_image(w, s, img, "");
    ph_say(s, "Pasted from clipboard", g_theme->muted);
    return true;
}
