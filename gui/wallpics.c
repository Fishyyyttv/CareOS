/* gui/wallpics.c -- see wallpics.h. Pictures are read one at a time in the
 * background, so nothing waits for a folder full of photos. */
#include "wallpics.h"
#include "theme.h"
#include "look.h"
#include "image.h"
#include "resource_cache.h"
#include "../apps/apps_common.h"

typedef struct { char path[FS_PATH_MAX]; u32 size; u32 *px; i32 w, h; bool bad, want; } pic_t;
static pic_t s_pic[WALLPICS_MAX];
static u32   s_n, s_seen_ms;
static char  s_user[64];

bool wallpics_is_image(const char *name) {
    static const char *const EX[] = { "bmp", "tga", "cri", "qoi", "png", "jpg", "jpeg", "gif", "webp" };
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

/* ---- Reading: a photo takes a fifth of a second, so a task of its own does it ------------
 * One at a time. The file is copied first: it may be changed or deleted meanwhile. */
static struct { volatile bool busy, done; bool whole, unwanted; char path[FS_PATH_MAX]; u32 size, uid; u8 *data; i32 w, h; image_t *img; u32 *px; } s_job;
static char s_use[FS_PATH_MAX];                           /* the background somebody asked for; read before any thumbnail */

static void job_run(void) {
    image_t *img = image_load_mem(s_job.data, s_job.size, true);
    if (img && (!img->pixels || !img->width || !img->height)) { image_free(img); img = NULL; }
    if (img && !s_job.whole) { s_job.px = wallpics_shrink(img, s_job.w, s_job.h); image_free(img); img = NULL; }
    s_job.img = img;
    kfree(s_job.data); s_job.data = NULL;
    __asm__ volatile("" ::: "memory");
    s_job.done = true;
}
static void job_task(void) { job_run(); task_exit(); }
/* One task does every picture: a task's stack (2 MB) is only given back when it is
 * reaped, so it is started again in its own slot instead of anew each time. */
static int s_task = -1;
static bool job_finished(void) { return s_job.done && (s_task < 0 || task_has_exited(s_task)); }

static bool job_start(const char *path, bool whole, i32 w, i32 h) {
    fs_node_t *f = vfs_resolve_path(path);
    const u8 *from = f && f->type == FS_FILE && f->size ? (const u8 *)vfs_file_str(f) : NULL;
    kmemset(&s_job, 0, sizeof s_job);
    kstrncpy(s_job.path, path, sizeof s_job.path - 1);
    s_job.whole = whole; s_job.w = w; s_job.h = h; s_job.uid = user_current_uid();
    if (!from || !(s_job.data = (u8 *)kmalloc(f->size))) return false;
    s_job.size = (u32)f->size;
    kmemcpy(s_job.data, from, s_job.size);
    s_job.busy = true;
    bool on = s_task >= 0 ? task_restart(s_task, job_task) : (s_task = task_create("picture", job_task)) >= 0;
    if (on) task_set_timeslice(s_task, 1);                      /* 4 ms at a time: the desktop keeps moving */
    else job_run();
    return true;
}
static void background_bad(void) { notify_push("Background", "That picture can't be read", g_theme->warning); }
static void background(const char *path) {
    theme_set("wallpaper.path", path);
    if (theme_num(LK_WALL_MODE) == 3) theme_unset("wallpaper.mode");       /* it said: none, draw one */
}

bool wallpics_tick(void) {
    if (s_job.busy) {
        if (!job_finished()) return false;
        s_job.busy = false;
        bool mine = s_job.uid == user_current_uid() && !s_job.unwanted;
        if (s_job.whole) {
            if (!mine) { if (s_job.img) image_free(s_job.img); }
            else if (s_job.img) { res_put(s_job.path, s_job.img); background(s_job.path); }
            else background_bad();
            return mine;
        }
        for (u32 i = 0; i < s_n; i++) {
            pic_t *p = &s_pic[i];
            if (p->size != s_job.size || kstrcmp(p->path, s_job.path)) continue;
            if (p->px) kfree(p->px);
            p->px = s_job.px; p->w = s_job.w; p->h = s_job.h; p->bad = !p->px;
            return true;
        }
        if (s_job.px) kfree(s_job.px);                    /* gone from the list meanwhile */
        return false;
    }
    if (s_use[0]) {
        char path[FS_PATH_MAX]; kstrcpy(path, s_use); s_use[0] = '\0';
        if (!job_start(path, true, 0, 0)) { background_bad(); return true; }
        return false;
    }
    for (u32 i = 0; i < s_n; i++) {
        pic_t *p = &s_pic[i];
        if (!p->want) continue;
        p->want = false;
        if (job_start(p->path, false, p->w, p->h)) return false;
        p->bad = true;
        return true;
    }
    return false;
}

bool wallpics_use(const char *path) {
    fs_node_t *f = vfs_resolve_path(path);
    if (!wallpics_is_image(path) || kstrlen(path) >= LOOK_TEXT_MAX || !f || f->type != FS_FILE || !f->size) return false;
    if (s_job.busy && s_job.whole) s_job.unwanted = true;          /* the last choice counts */
    kstrncpy(s_use, path, sizeof s_use - 1);
    return true;
}

void wallpics_none(void) {
    s_use[0] = '\0';
    if (s_job.busy && s_job.whole) s_job.unwanted = true;
    if (theme_changed("wallpaper.path")) theme_unset("wallpaper.path");
    if (theme_num(LK_WALL_MODE) == 3) theme_unset("wallpaper.mode");
}
