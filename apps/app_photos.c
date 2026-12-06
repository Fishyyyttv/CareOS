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
#include "shellext.h"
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

enum { PH_SEL = 0, PH_PEN = 1, PH_LINE = 2, PH_BOX = 3 };
/* Toolbar button ids: row 1 = 0..4, row 2 = 5..9 (ph_btn_rect lays them out). */
enum { B_OPEN = 0, B_SEL, B_PEN, B_LINE, B_BOX, B_CROP, B_ROT, B_FLIP, B_UNDO, B_SAVE, B_COUNT };

static const char *const ph_btn_label[B_COUNT] = {
    "Library", "Select", "Pen", "Line", "Box", "Crop", "Rotate", "Flip", "Undo", "Save"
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
    /* Library thumbnails: a small decode of each picture (<= PH_THUMB on the long
     * side), and a cover-cropped copy at the current tile size. */
    image_t *thumb[PH_LIB_MAX];
    image_t *cover[PH_LIB_MAX];
    bool     bad[PH_LIB_MAX];
    u32      album;               /* 0 All photos, 1 Screenshots, 2 Sketches */
} ph_t;
#define PH_THUMB 384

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

/* Decode any supported picture at path (NULL when it cannot be read). */
static image_t *ph_decode_path(const char *path) {
    fs_node_t *n = vfs_resolve_path(path);
    if (!n || n->type != FS_FILE || n->size < 16) return NULL;
    const u8 *b = (const u8 *)vfs_file_str(n);
    u32 len = n->size;
    if (!b) return NULL;
    image_t *img = NULL;
    if (b[0] == 'q' && b[1] == 'o' && b[2] == 'i' && b[3] == 'f') img = ph_decode_qoi(b, len);
    else img = image_load_mem(b, len, true);
    if (!img) {
        int dw = 0, dh = 0, shrink = 1;
        uint32_t *px = web_image_decode(b, len, &dw, &dh, &shrink);
        if (px) {
            img = image_create((u32)dw, (u32)dh);
            if (img) kmemcpy(img->pixels, px, (size_t)dw * dh * 4u);
            web_image_free(px);
        }
    }
    return img;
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

static void ph_free_thumbs(ph_t *s) {
    for (u32 i = 0; i < PH_LIB_MAX; i++) {
        if (s->thumb[i]) { image_free(s->thumb[i]); s->thumb[i] = NULL; }
        if (s->cover[i]) { image_free(s->cover[i]); s->cover[i] = NULL; }
        s->bad[i] = false;
    }
}

/* Pictures in Pictures, Downloads and the home folder. Thumbnails of pictures
 * that are still there are kept. */
typedef struct { u32 n; char lib[PH_LIB_MAX][FS_PATH_MAX]; image_t *thumb[PH_LIB_MAX], *cover[PH_LIB_MAX]; bool bad[PH_LIB_MAX]; } ph_old_t;
static void ph_scan(ph_t *s) {
    ph_old_t *old = (ph_old_t *)kmalloc(sizeof(ph_old_t));
    if (old) {
        old->n = s->lib_n;
        kmemcpy(old->lib, s->lib, sizeof s->lib);
        kmemcpy(old->thumb, s->thumb, sizeof s->thumb);
        kmemcpy(old->cover, s->cover, sizeof s->cover);
        kmemcpy(old->bad, s->bad, sizeof s->bad);
        kmemset(s->thumb, 0, sizeof s->thumb); kmemset(s->cover, 0, sizeof s->cover); kmemset(s->bad, 0, sizeof s->bad);
    } else ph_free_thumbs(s);
    char home[64], sub[96];
    s->lib_n = 0;
    app_home_path(home);
    const char *subs[] = { "/Pictures", "/pictures", "/Downloads", "" };
    for (u32 i = 0; i < 4; i++) {
        kstrcpy(sub, home);
        kstrcpy(sub + kstrlen(sub), subs[i]);
        ph_scan_dir(s, sub);
    }
    if (!old) return;
    for (u32 i = 0; i < s->lib_n; i++)
        for (u32 k = 0; k < old->n; k++)
            if ((old->thumb[k] || old->bad[k]) && !kstrcmp(old->lib[k], s->lib[i])) {
                s->thumb[i] = old->thumb[k]; s->cover[i] = old->cover[k]; s->bad[i] = old->bad[k];
                old->thumb[k] = old->cover[k] = NULL; old->bad[k] = false;
                break;
            }
    for (u32 k = 0; k < PH_LIB_MAX; k++) {
        if (old->thumb[k]) image_free(old->thumb[k]);
        if (old->cover[k]) image_free(old->cover[k]);
    }
    kfree(old);
}

/* Albums: 0 everything, 1 screenshots, 2 sketches (Paint drawings and edits). */
static bool ph_ci_prefix(const char *s, const char *p) {
    for (; *p; s++, p++) { char a = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s; if (a != *p) return false; }
    return true;
}
static bool ph_ci_has(const char *s, const char *p) { for (; *s; s++) if (ph_ci_prefix(s, p)) return true; return false; }
static bool ph_in_album(const char *path, u32 album) {
    const char *b = kstrrchr(path, '/'); b = b ? b + 1 : path;
    bool shot = ph_ci_prefix(b, "screenshot");
    bool sketch = ph_ci_prefix(b, "paint-") || ph_ci_has(b, "_edit") || ph_ci_prefix(b, "untitled") || ph_ci_has(b, "sketch");
    return album == 1 ? shot : album == 2 ? sketch : true;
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

/* -- Library layout (CareOS Next "Photos" frame) --------------------------------
 * A 168 px --pane sidebar (Library: All photos, Screenshots, Sketches), a 44 px
 * toolbar (title, count, Take screenshot), and a 4-column grid of 132 px tiles
 * (8 px gaps, 10 radius, padding 4/16/16) showing the real pictures, cropped to
 * fill. Pictures with no decoder show their name on a --card tile. */
#define PH_SIDE_W   TK_SIDE_W
#define PH_TILE_H   132
#define PH_GAP      8

typedef struct { rect_t r; u8 kind; i32 arg; } ph_hit_t;
enum { PL_ALBUM = 1, PL_SHOT, PL_TILE, PL_BACK };
static ph_hit_t s_lhit[PH_LIB_MAX + 8];
static u32 s_nlhit;
static void ph_lhit(rect_t r, u8 kind, i32 arg) {
    if (s_nlhit < sizeof s_lhit / sizeof s_lhit[0]) { s_lhit[s_nlhit].r = r; s_lhit[s_nlhit].kind = kind; s_lhit[s_nlhit].arg = arg; s_nlhit++; }
}

/* -- Drawing --------------------------------------------------------------- */

/* Next .btn.sm: 28 px, 8 radius, --card with a --line edge; the chosen tool
 * takes the accent tint. */
static void ph_button(rect_t r, const char *label, bool sel, bool enabled) {
    i32 mx, my; wm_pointer(&mx, &my);
    u32 bg = sel ? g_theme->ac_soft : ((enabled && rect_contains(r, mx, my)) ? g_theme->hover2 : g_theme->card);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, bg);
    if (!sel) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->line);
    i32 tw = gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(r.x + (r.w - tw) / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_BOLD), label,
                 sel ? g_theme->ac_tx : (enabled ? g_theme->ink : g_theme->tx3), FONT_ROLE_UI, 1, FONT_W_BOLD);
}

static i32 ph_gbtn_w(ui_glyph_t g, const char *label) { return 10 + 14 + 8 + gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 10; }
static void ph_gbtn(rect_t r, ui_glyph_t g, const char *label) {
    i32 mx, my; wm_pointer(&mx, &my);
    u32 bg = rect_contains(r, mx, my) ? g_theme->hover2 : g_theme->card;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, bg);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->line);
    ui_glyph(g, r.x + 10, r.y + (r.h - 14) / 2, 14, g_theme->ink);
    gfx_str_role(r.x + 10 + 14 + 8, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_BOLD), label, g_theme->ink,
                 FONT_ROLE_UI, 1, FONT_W_BOLD);
}

/* The tile picture for entry i at tw x th, cropped to fill (cached). */
static image_t *ph_cover(ph_t *s, u32 i, i32 tw, i32 th) {
    if (s->cover[i] && (i32)s->cover[i]->width == tw && (i32)s->cover[i]->height == th) return s->cover[i];
    if (s->bad[i] || tw <= 0 || th <= 0) return NULL;
    if (!s->thumb[i]) {
        image_t *img = ph_decode_path(s->lib[i]);
        if (!img) { s->bad[i] = true; return NULL; }
        u32 iw = img->width, ih = img->height, m = iw > ih ? iw : ih;
        if (m > PH_THUMB) {
            u32 nw = iw * PH_THUMB / m, nh = ih * PH_THUMB / m;
            image_t *t = image_scaled(img, nw ? nw : 1, nh ? nh : 1);
            image_free(img);
            img = t;
        } else if (!(img->flags & IMG_OWNS_PIXELS)) {
            image_t *t = ph_clone(img); image_free(img); img = t;
        }
        if (!img) { s->bad[i] = true; return NULL; }
        s->thumb[i] = img;
    }
    image_t *t = s->thumb[i];
    /* Centre crop to the tile's aspect, then scale. */
    u32 cw = t->width, ch = t->height;
    if ((u64)cw * (u32)th > (u64)ch * (u32)tw) cw = ch * (u32)tw / (u32)th; else ch = cw * (u32)th / (u32)tw;
    if (!cw) cw = 1;
    if (!ch) ch = 1;
    image_t *crop = image_create(cw, ch);
    if (!crop) return NULL;
    u32 ox = (t->width - cw) / 2, oy = (t->height - ch) / 2;
    for (u32 y = 0; y < ch; y++) kmemcpy(crop->pixels + (size_t)y * cw, t->pixels + (size_t)(oy + y) * t->width + ox, (size_t)cw * 4u);
    image_t *cov = image_scaled(crop, (u32)tw, (u32)th);
    image_free(crop);
    if (!cov) return NULL;
    for (u32 k = 0; k < (u32)(tw * th); k++) cov->pixels[k] |= 0xFF000000u;   /* opaque, for the row blit */
    if (s->cover[i]) image_free(s->cover[i]);
    s->cover[i] = cov;
    return cov;
}

static void ph_draw_library(window_t *w, ph_t *s, rect_t cr) {
    i32 mx, my; wm_pointer(&mx, &my);
    s_nlhit = 0;
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    bool side = cr.w >= PH_SIDE_W + 320;
    i32 sw = side ? PH_SIDE_W : 0;

    /* Counts per album. */
    u32 cnt[3] = { 0, 0, 0 };
    for (u32 i = 0; i < s->lib_n; i++) for (u32 a = 0; a < 3; a++) if (ph_in_album(s->lib[i], a)) cnt[a]++;
    if (s->album > 2) s->album = 0;
    static const char *const ALB[3] = { "All photos", "Screenshots", "Sketches" };
    static const ui_glyph_t ALG[3] = { UI_GLYPH_IMAGE, UI_GLYPH_SHOT, UI_GLYPH_EDIT };

    if (side) {
        rect_t sd = rect_make(cr.x, cr.y, sw, cr.h);
        gfx_rect(sd.x, sd.y, sd.w, sd.h, g_theme->pane);
        gfx_vline(sd.x + sd.w - 1, sd.y, sd.h, g_theme->line);
        i32 x = sd.x + 8, rw = sd.w - 16 - 1, y = sd.y + 10;
        ui_label(x + 10, y + 6, "Library");
        y += 6 + gfx_role_line_h(FONT_ROLE_UI, 0) + 4;
        for (u32 a = 0; a < 3; a++) {
            rect_t r = rect_make(x, y, rw, TK_ROW_H);
            bool on = s->album == a, h = rect_contains(r, mx, my);
            ui_row(r, ALG[a], ALB[a], h, on, g_theme->pane);
            char c[8]; ksprintf(c, "%u", cnt[a]);
            i32 tw = gfx_str_role_width(c, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            gfx_str_role(r.x + r.w - 10 - tw, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), c, g_theme->tx3,
                         FONT_ROLE_UI, 0, FONT_W_REGULAR);
            ph_lhit(r, PL_ALBUM, (i32)a);
            y += TK_ROW_H + 2;
        }
        const char *foot = "Photos shows what is in Pictures, Downloads and your home folder. Nothing leaves this computer.";
        i32 fh = gfx_str_role_wrap(0, 0, rw - 20, foot, COL_TRANSPARENT, FONT_ROLE_UI, 0, FONT_W_REGULAR, 2);
        i32 fy = sd.y + sd.h - 10 - 6 - fh;
        if (fy > y + 8) gfx_str_role_wrap(x + 10, fy, rw - 20, foot, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR, 2);
    }

    /* Toolbar. */
    rect_t m = rect_make(cr.x + sw, cr.y, cr.w - sw, cr.h);
    gfx_hline(m.x, m.y + TK_TBAR_H, m.w, g_theme->line);
    i32 x = m.x + 10;
    if (s->img) {   /* back to the open picture */
        rect_t b = rect_make(x, m.y + (TK_TBAR_H - TK_IB) / 2, TK_IB, TK_IB);
        bool h = rect_contains(b, mx, my);
        if (h) gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R_CONTROL, g_theme->hover);
        ui_glyph(UI_GLYPH_CHEVRON_L, b.x + 7, b.y + 7, 16, h ? g_theme->ink : g_theme->dim);
        ph_lhit(b, PL_BACK, 0);
        x += TK_IB + 6;
    } else x += 6;
    gfx_str_role(x, gfx_role_label_y(m.y, TK_TBAR_H, FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR), ALB[s->album], g_theme->ink,
                 FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR);
    x += gfx_str_role_width(ALB[s->album], FONT_ROLE_DISPLAY, 0, FONT_W_REGULAR) + 6 + 4;
    char cl[24]; ksprintf(cl, "%u picture%s", cnt[s->album], cnt[s->album] == 1 ? "" : "s");
    gfx_str_role(x, gfx_role_label_y(m.y, TK_TBAR_H, FONT_ROLE_UI, 1, FONT_W_REGULAR), cl, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    i32 bw = ph_gbtn_w(UI_GLYPH_SHOT, "Take screenshot");
    rect_t shot = rect_make(m.x + m.w - 10 - bw, m.y + (TK_TBAR_H - TK_BTN_SM_H) / 2, bw, TK_BTN_SM_H);
    ph_gbtn(shot, UI_GLYPH_SHOT, "Take screenshot");
    ph_lhit(shot, PL_SHOT, 0);

    /* Grid. */
    rect_t g = rect_make(m.x + 16, m.y + TK_TBAR_H + 1 + 4, m.w - 32, m.y + m.h - 16 - (m.y + TK_TBAR_H + 1 + 4));
    if (!cnt[s->album]) {
        i32 cy = g.y + g.h / 2 - 40;
        ui_glyph(UI_GLYPH_IMAGE, g.x + (g.w - 30) / 2, cy, 30, g_theme->dim);
        const char *t1 = "No pictures here yet", *t2 = "Screenshots and images you save land in Pictures.";
        i32 y1 = cy + 30 + 8;
        gfx_str_role(g.x + (g.w - gfx_str_role_width(t1, FONT_ROLE_UI, 2, FONT_W_BOLD)) / 2, y1, t1, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        y1 += gfx_role_line_h(FONT_ROLE_UI, 2) + 8;
        gfx_str_role(g.x + (g.w - gfx_str_role_width(t2, FONT_ROLE_UI, 1, FONT_W_REGULAR)) / 2, y1, t2, g_theme->dim, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        return;
    }
    i32 cols = 4;
    i32 tw = (g.w - (cols - 1) * PH_GAP) / cols;
    i32 rows_vis = (g.h + PH_GAP) / (PH_TILE_H + PH_GAP); if (rows_vis < 1) rows_vis = 1;
    i32 nrows = ((i32)cnt[s->album] + cols - 1) / cols;
    i32 maxs = nrows > rows_vis ? nrows - rows_vis : 0;
    if ((i32)w->scroll > maxs) w->scroll = (u32)maxs;
    gfx_set_clip(g.x - 4, g.y, g.w + 8, g.h + 12);
    i32 k = 0;
    for (u32 i = 0; i < s->lib_n; i++) {
        if (!ph_in_album(s->lib[i], s->album)) continue;
        i32 r = k / cols - (i32)w->scroll, c = k % cols;
        k++;
        if (r < 0) continue;
        if (r > rows_vis) break;
        i32 tx = g.x + c * (g.w + PH_GAP) / cols, tx1 = g.x + (c + 1) * (g.w + PH_GAP) / cols - PH_GAP;
        rect_t t = rect_make(tx, g.y + r * (PH_TILE_H + PH_GAP), tx1 - tx, PH_TILE_H);
        bool h = rect_contains(t, mx, my);
        if (h) ui_shadow(t, TK_R_TILE, false);
        image_t *cov = ph_cover(s, i, t.w, t.h);
        if (cov) gfx_blit_argb_rounded(t.x, t.y, cov->pixels, t.w, t.h, TK_R_TILE);
        else {
            gfx_rect_rounded(t.x, t.y, t.w, t.h, TK_R_TILE, g_theme->card);
            ui_glyph(UI_GLYPH_IMAGE, t.x + (t.w - 24) / 2, t.y + (t.h - 24) / 2 - 8, 24, g_theme->tx3);
        }
        if (h || !cov) {   /* the name: a caption over a dark fade (always, when there is no picture) */
            i32 lh = gfx_role_line_h(FONT_ROLE_UI, 0), ch = 16 + lh + 6;
            if (cov) for (i32 yy = 0; yy < ch; yy++) gfx_rect_alpha(t.x + (yy > ch - 4 ? 3 : 0), t.y + t.h - ch + yy, t.w - (yy > ch - 4 ? 6 : 0), 1, 0x000000, (u8)(115 * yy / ch));
            gfx_str_role_fit(t.x + 8, t.y + t.h - 6 - lh, t.w - 16, ph_base(s->lib[i]), cov ? 0xFFFFFF : g_theme->dim,
                             FONT_ROLE_UI, 0, FONT_W_BOLD);
        }
        ph_lhit(t, PL_TILE, (i32)i);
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
    gfx_str_role(mr.x + 22 + (50 - gfx_str_role_width(sz, FONT_ROLE_UI, 1, FONT_W_BOLD)) / 2, gfx_role_label_y(mr.y, PH_BTN_H, FONT_ROLE_UI, 1, FONT_W_REGULAR), sz,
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
    i32 sty = gfx_role_label_y(sy, PH_SB_H, FONT_ROLE_UI, 0, FONT_W_REGULAR);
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
        for (i32 i = (i32)s_nlhit - 1; i >= 0; i--) {
            const ph_hit_t *h = &s_lhit[i];
            if (!ph_hit(h->r, x, y)) continue;
            switch (h->kind) {
            case PL_ALBUM: s->album = (u32)h->arg; w->scroll = 0; break;
            case PL_BACK:  if (s->img) s->lib_mode = false; break;
            case PL_SHOT: {
                char p[FS_PATH_MAX];
                if (screenshot_save_rect(NULL, p, sizeof p)) ph_scan(s);
                break;
            }
            case PL_TILE:
                if (h->arg >= 0 && (u32)h->arg < s->lib_n) {
                    char p[FS_PATH_MAX];
                    kstrcpy(p, s->lib[h->arg]);
                    ph_load(w, s, p);
                }
                break;
            default: break;
            }
            return;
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
    ph_free_thumbs(s);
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
