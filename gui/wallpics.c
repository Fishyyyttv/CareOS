/* gui/wallpics.c -- see wallpics.h. Thumbnails are read one at a time from the
 * frame loop, so opening Settings never waits for a folder full of photos. */
#include "wallpics.h"
#include "theme.h"
#include "look.h"
#include "image.h"
#include "../apps/apps_common.h"

typedef struct { char path[FS_PATH_MAX]; u32 size; u32 *px; i32 w, h; bool bad, want; } pic_t;
static pic_t s_pic[WALLPICS_MAX];
static u32   s_n, s_seen_ms;
static char  s_user[64];

bool wallpics_is_image(const char *name) {
    static const char *const EX[] = { "bmp", "tga", "cri", "qoi", "png", "jpg", "jpeg", "gif" };
    const char *dot = kstrrchr(name, '.');
    if (!dot || dot == name) return false;
    char e[8]; u32 i = 0;
    for (dot++; *dot && i < 7; dot++, i++) e[i] = (*dot >= 'A' && *dot <= 'Z') ? (char)(*dot + 32) : *dot;
    e[i] = '\0';
    for (u32 k = 0; k < sizeof EX / sizeof EX[0]; k++) if (!kstrcmp(e, EX[k])) return true;
    return false;
}

static void drop(pic_t *p) { if (p->px) kfree(p->px); kmemset(p, 0, sizeof *p); }

u32 wallpics_scan(void) {
    static pic_t now[WALLPICS_MAX];
    static const char *const SUB[] = { "/Downloads", "/Pictures", "" };
    char home[64];
    app_home_path(home);
    bool same = !kstrcmp(home, s_user);                   /* someone else's pictures are never shown */
    if (same && s_seen_ms && timer_ms() - s_seen_ms < 1000u) return s_n;
    kstrcpy(s_user, home); s_seen_ms = timer_ms() | 1u;
    u32 n = 0;
    kmemset(now, 0, sizeof now);
    for (u32 d = 0; d < 3; d++) {
        char dir[96]; ksprintf(dir, "%s%s", home, SUB[d]);
        fs_node_t *f = vfs_resolve_path(dir);
        if (!f || f->type != FS_DIR) continue;
        for (u32 i = 0; i < f->child_count && n < WALLPICS_MAX; i++) {
            fs_node_t *c = f->children[i];
            if (c->type != FS_FILE || !wallpics_is_image(c->name)) continue;
            if (kstrlen(dir) + 1 + kstrlen(c->name) >= LOOK_TEXT_MAX) continue;      /* longer than a background's path may be */
            ksprintf(now[n].path, "%s/%s", dir, c->name);
            now[n].size = (u32)c->size;
            for (u32 k = 0; same && k < s_n; k++)
                if (s_pic[k].size == now[n].size && !kstrcmp(s_pic[k].path, now[n].path)) {
                    now[n].px = s_pic[k].px; now[n].w = s_pic[k].w; now[n].h = s_pic[k].h; now[n].bad = s_pic[k].bad;
                    s_pic[k].px = NULL;
                    break;
                }
            n++;
        }
    }
    for (u32 k = 0; k < s_n; k++) drop(&s_pic[k]);
    kmemcpy(s_pic, now, sizeof now);
    return s_n = n;
}

const char *wallpics_path(u32 i) { return i < s_n ? s_pic[i].path : ""; }
bool wallpics_bad(u32 i) { return i < s_n && s_pic[i].bad; }
const u32 *wallpics_thumb(u32 i, i32 w, i32 h) {
    if (i >= s_n) return NULL;
    pic_t *p = &s_pic[i];
    if (p->px && p->w == w && p->h == h) return p->px;
    if (!p->bad) { p->want = true; if (!p->px) { p->w = w; p->h = h; } }
    return NULL;
}

/* The middle of img in the shape w x h, each pixel the mean of up to 16 of the picture. */
u32 *wallpics_shrink(const image_t *img, i32 w, i32 h) {
    u32 *out = (u32 *)kmalloc((size_t)(u32)w * (u32)h * 4u);
    if (!out) return NULL;
    u64 iw = img->width, ih = img->height, cw = iw, ch = iw * (u32)h / (u32)w;
    if (ch > ih) { ch = ih; cw = ih * (u32)w / (u32)h; }
    u64 x0 = (iw - cw) / 2, y0 = (ih - ch) / 2;
    for (i32 y = 0; y < h; y++)
        for (i32 x = 0; x < w; x++) {
            u32 r = 0, g = 0, b = 0;
            for (u32 s = 0; s < 16; s++) {
                u64 sx = x0 + ((u64)(u32)x * 4 + (s & 3)) * cw / ((u64)(u32)w * 4), sy = y0 + ((u64)(u32)y * 4 + (s >> 2)) * ch / ((u64)(u32)h * 4);
                u32 c = img->pixels[sy * iw + sx];
                r += c >> 16 & 255u; g += c >> 8 & 255u; b += c & 255u;
            }
            out[y * w + x] = (r >> 4) << 16 | (g >> 4) << 8 | b >> 4;
        }
    return out;
}

bool wallpics_tick(void) {
    for (u32 i = 0; i < s_n; i++) {
        pic_t *p = &s_pic[i];
        if (!p->want) continue;
        p->want = false;
        image_t *img = image_load(p->path);
        if (img && img->pixels && img->width && img->height) p->px = wallpics_shrink(img, p->w, p->h);
        p->bad = !p->px;
        if (img) image_free(img);
        return true;
    }
    return false;
}

bool wallpics_use(const char *path) {
    if (!theme_set("wallpaper.path", path)) return false;
    if (theme_num(LK_WALL_MODE) == 3) theme_unset("wallpaper.mode");       /* it said: none, draw one */
    return true;
}

void wallpics_none(void) {
    if (theme_changed("wallpaper.path")) theme_unset("wallpaper.path");
    if (theme_num(LK_WALL_MODE) == 3) theme_unset("wallpaper.mode");
}
