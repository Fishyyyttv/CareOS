/* CareOS gui/screenshot.c -- screenshot utility.
 *
 *   full screen / region (drag) / window (click) captures, saved as PNG
 *   in <home>/Pictures, plus a simple "recording": a numbered frame sequence of
 *   quarter-size BMPs in <home>/Pictures/Recording-<stamp>/ (4 fps, 30 frames max
 *   because a VFS directory holds 32 entries).
 *
 * Hotkeys live in gui/shellext.c. Interactive captures are taken one frame after
 * the request so the selection overlay never appears in the image. */
#include "canvas.h"
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "shellext.h"
#include "audio_mixer.h"
#include "png_write.h"

#define REC_MAX_FRAMES  30
#define REC_PERIOD_MS   250
#define REC_SCALE       4

/* ---- Saving ------------------------------------------------------------------ */
static void stamp(char *out) {
    rtc_time_t t;
    clock_read_local(&t);
    ksprintf(out, "%04d%02d%02d-%02d%02d%02d", (int)t.year, (int)t.month, (int)t.day,
             (int)t.hour, (int)t.minute, (int)t.second);
}

/* <home>/Pictures, created on demand. home = /home/<user>, or /home with no session. */
static fs_node_t *pictures_dir(char *path_out, u32 cap) {
    char home[96];
    kstrcpy(home, "/home");
    if (user_session_active()) {
        const char *nm = user_current_name();
        if (nm && nm[0] && kstrlen(nm) < 40) { kstrcat(home, "/"); kstrcat(home, nm); }
    }
    fs_node_t *h = vfs_resolve_path(home);
    if (!h) { h = vfs_resolve_path("/home"); kstrcpy(home, "/home"); }
    if (!h) return NULL;
    fs_node_t *pics = vfs_find(h, "Pictures");
    if (!pics) pics = vfs_mkdir(h, "Pictures");
    if (pics && path_out && cap) {
        u32 n = 0;
        for (const char *s = home; *s && n + 1 < cap; s++) path_out[n++] = *s;
        for (const char *s = "/Pictures"; *s && n + 1 < cap; s++) path_out[n++] = *s;
        path_out[n] = '\0';
    }
    return pics;
}

/* Encode px (w x h, 0x00RRGGBB) as a bottom-up 24-bit BMP, box-downscaled by sc. */
static u8 *bmp_encode(const u32 *px, i32 w, i32 h, i32 sc, u32 *size_out) {
    i32 ow = w / sc, oh = h / sc;
    if (ow <= 0 || oh <= 0) return NULL;
    u32 row = ((u32)ow * 3u + 3u) & ~3u;
    u32 size = 54u + row * (u32)oh;
    u8 *bmp = (u8 *)kmalloc(size);
    if (!bmp) return NULL;
    kmemset(bmp, 0, 54);
    bmp[0] = 'B'; bmp[1] = 'M';
    *(u32 *)(bmp + 2) = size;   *(u32 *)(bmp + 10) = 54u;  *(u32 *)(bmp + 14) = 40u;
    *(i32 *)(bmp + 18) = ow;    *(i32 *)(bmp + 22) = oh;
    *(u16 *)(bmp + 26) = 1;     *(u16 *)(bmp + 28) = 24;   *(u32 *)(bmp + 34) = row * (u32)oh;
    for (i32 y = 0; y < oh; y++) {
        u8 *dst = bmp + 54 + (u32)(oh - 1 - y) * row;
        for (i32 x = 0; x < ow; x++) {
            u32 r = 0, g = 0, b = 0;
            for (i32 dy = 0; dy < sc; dy++)
                for (i32 dx = 0; dx < sc; dx++) {
                    u32 p = px[(u64)(u32)(y * sc + dy) * (u32)w + (u32)(x * sc + dx)];
                    r += (p >> 16) & 0xFF; g += (p >> 8) & 0xFF; b += p & 0xFF;
                }
            u32 n = (u32)(sc * sc);
            dst[x * 3 + 0] = (u8)(b / n);
            dst[x * 3 + 1] = (u8)(g / n);
            dst[x * 3 + 2] = (u8)(r / n);
        }
    }
    *size_out = size;
    return bmp;
}

static bool save_into(fs_node_t *dir, const char *name, const u8 *data, u32 size) {
    fs_node_t *f = vfs_find(dir, name);
    if (!f) f = vfs_mkfile(dir, name);
    return f && vfs_write(f, (const char *)data, size) == (int)size;
}

static rect_t clip_to_screen(rect_t r) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > sw) r.w = sw - r.x;
    if (r.y + r.h > sh) r.h = sh - r.y;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

bool screenshot_save_rect(const rect_t *rect, char *path_out, u32 cap) {
    rect_t r = rect ? *rect : rect_make(0, 0, (i32)SCREEN_W, (i32)SCREEN_H);
    r = clip_to_screen(r);
    if (path_out && cap) path_out[0] = '\0';
    if (r.w < 2 || r.h < 2) return false;
    u32 *px = (u32 *)kmalloc((size_t)r.w * (size_t)r.h * 4u);
    if (!px) return false;
    gfx_snapshot_rect(r.x, r.y, r.w, r.h, px);
    /* The shutter sounds the moment the pixels are taken, not after the
     * encode + save (a full-screen BMP took 1-2 s). */
    if (wm_pref_ui_sounds()) audio_sound(SND_SCREENSHOT);
    u32 size = 0;
    u8 *file = png_write(px, (u32)r.w, (u32)r.h, &size);
    kfree(px);
    if (!file) return false;

    char dirpath[128];
    fs_node_t *pics = pictures_dir(dirpath, sizeof dirpath);
    bool ok = false;
    char name[48], ts[24];
    stamp(ts);
    for (u32 n = 0; pics && n < 100 && !ok; n++) {
        if (n) ksprintf(name, "Screenshot-%s-%u.png", ts, n);
        else   ksprintf(name, "Screenshot-%s.png", ts);
        if (vfs_find(pics, name)) continue;
        ok = save_into(pics, name, file, size);
        if (!ok) break;                                  /* directory full or disk error */
    }
    kfree(file);
    if (ok && path_out && cap) ksprintf(path_out, "%s/%s", dirpath, name);
    return ok;
}

bool screenshot_save_window(const window_t *w, char *path_out, u32 cap) {
    if (!w) return false;
    rect_t r = canvas_rect(w->rect);
    return screenshot_save_rect(&r, path_out, cap);
}

static void report(bool ok, const char *path) {
    char msg[200];
    if (ok) ksprintf(msg, "Saved to %s", path);
    else    kstrcpy(msg, "Could not save the picture (Pictures folder full, or out of memory/disk).");
    notify_push_ex(APP_NONE, ok ? "Screenshot saved" : "Screenshot failed", msg, NULL, NULL, NULL);
}

/* ---- Recording ------------------------------------------------------------------ */
static bool       s_rec = false;
static fs_node_t *s_rec_dir = NULL;
static char       s_rec_path[160];
static u32        s_rec_frames = 0, s_rec_last = 0;

static void rec_stop(const char *why) {
    if (!s_rec) return;
    s_rec = false;
    char msg[200];
    ksprintf(msg, "%u frames (%s) in %s", s_rec_frames, why, s_rec_path);
    notify_push_ex(APP_NONE, "Recording saved", msg, NULL, NULL, NULL);
}

static void rec_start(void) {
    char dirpath[128], ts[24];
    fs_node_t *pics = pictures_dir(dirpath, sizeof dirpath);
    stamp(ts);
    char name[48];
    ksprintf(name, "Recording-%s", ts);
    s_rec_dir = pics ? (vfs_find(pics, name) ? vfs_find(pics, name) : vfs_mkdir(pics, name)) : NULL;
    if (!s_rec_dir) {
        notify_push_ex(APP_NONE, "Recording failed", "Could not create a folder in Pictures.", NULL, NULL, NULL);
        return;
    }
    ksprintf(s_rec_path, "%s/%s", dirpath, name);
    s_rec_frames = 0; s_rec_last = 0; s_rec = true;
    notify_push_ex(APP_NONE, "Recording started", "Press Ctrl+Alt+V again to stop (4 frames/s, 30 max).", NULL, NULL, NULL);
}

void screenshot_record_toggle(void) { if (s_rec) rec_stop("stopped"); else rec_start(); }
bool screenshot_recording(void) { return s_rec; }

static void rec_frame(void) {
    u32 now = timer_ms();
    if (s_rec_frames && (u32)(now - s_rec_last) < REC_PERIOD_MS) return;
    i32 w = (i32)SCREEN_W, h = (i32)SCREEN_H;
    u32 *px = (u32 *)kmalloc((size_t)w * (size_t)h * 4u);
    if (!px) { rec_stop("out of memory"); return; }
    gfx_snapshot_rect(0, 0, w, h, px);
    u32 size = 0;
    u8 *bmp = bmp_encode(px, w, h, REC_SCALE, &size);
    kfree(px);
    if (!bmp) { rec_stop("out of memory"); return; }
    char name[24];
    ksprintf(name, "frame-%04u.bmp", s_rec_frames + 1);
    bool ok = save_into(s_rec_dir, name, bmp, size);
    kfree(bmp);
    s_rec_last = now;
    if (!ok) { rec_stop("folder or disk full"); return; }
    if (++s_rec_frames >= REC_MAX_FRAMES) rec_stop("limit reached");
}

/* ---- Interactive capture state machine -------------------------------------------- */
typedef enum { ST_IDLE, ST_FULL_NEXT, ST_REGION_WAIT, ST_REGION_DRAG, ST_WINDOW_PICK, ST_CAPTURE_NEXT } st_t;
static st_t   s_st = ST_IDLE;
static rect_t s_cap;                 /* rect for ST_CAPTURE_NEXT */
static i32    s_x0, s_y0, s_x1, s_y1;
static const window_t *s_hover_win = NULL;

void screenshot_request(shot_mode_t mode) {
    if (mode == SHOT_REGION) s_st = ST_REGION_WAIT;
    else if (mode == SHOT_WINDOW) { s_st = ST_WINDOW_PICK; s_hover_win = NULL; }
    else s_st = ST_FULL_NEXT;
}

bool screenshot_busy(void) { return s_st == ST_REGION_WAIT || s_st == ST_REGION_DRAG || s_st == ST_WINDOW_PICK; }
bool screenshot_active(void) { return s_st != ST_IDLE || s_rec; }

void screenshot_cancel(void) { if (screenshot_busy()) s_st = ST_IDLE; }

static const window_t *window_at(i32 x, i32 y) {
    const window_t *best = NULL;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        const window_t *w = wm_get_window(i);
        if (!w || !w->active || w->minimized) continue;
        if (w->desktop != g_current_desktop && w->desktop != 0xFF) continue;
        if (!rect_contains(canvas_rect(w->rect), x, y)) continue;
        if (!best || w->z_order > best->z_order) best = w;
    }
    return best;
}

static rect_t drag_rect(void) {
    i32 x = s_x0 < s_x1 ? s_x0 : s_x1, y = s_y0 < s_y1 ? s_y0 : s_y1;
    i32 w = s_x0 < s_x1 ? s_x1 - s_x0 : s_x0 - s_x1, h = s_y0 < s_y1 ? s_y1 - s_y0 : s_y0 - s_y1;
    return rect_make(x, y, w + 1, h + 1);
}

bool screenshot_handle_mouse(mouse_t *m) {
    if (!screenshot_busy() || !m) return false;
    g_cursor_shape = CURSOR_ARROW;
    if (s_st == ST_REGION_WAIT) {
        if (m->left_clicked) { s_st = ST_REGION_DRAG; s_x0 = s_x1 = m->x; s_y0 = s_y1 = m->y; }
        if (m->right_clicked) s_st = ST_IDLE;
    } else if (s_st == ST_REGION_DRAG) {
        s_x1 = m->x; s_y1 = m->y;
        if (!m->left) {
            rect_t r = drag_rect();
            if (r.w < 6 || r.h < 6) s_st = ST_REGION_WAIT;       /* a click, not a drag */
            else { s_cap = r; s_st = ST_CAPTURE_NEXT; }
        }
    } else if (s_st == ST_WINDOW_PICK) {
        s_hover_win = window_at(m->x, m->y);
        if (m->left_clicked && s_hover_win) { s_cap = canvas_rect(s_hover_win->rect); s_st = ST_CAPTURE_NEXT; }
        else if (m->left_clicked || m->right_clicked) s_st = ST_IDLE;
    }
    return true;
}

static void hint(const char *text) {
    i32 tw = gfx_str_role_width(text, FONT_ROLE_UI, 2, FONT_W_BOLD);
    i32 w = tw + 40, h = 40, x = ((i32)SCREEN_W - w) / 2, y = TOPBAR_H + 16;
    ui_panel(rect_make(x, y, w, h), TK_R(20), g_theme->is_dark ? theme_neutral(CD_PANEL) : g_theme->surface, UI_GLASS_HAIRLINE | UI_GLASS_SHADOW_M);
    gfx_str_role(x + 20, gfx_role_label_y(y, h, FONT_ROLE_UI, 2, FONT_W_REGULAR), text, g_theme->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
}

/* Dim everything except `keep`, outline it. */
static void dim_around(rect_t keep) {
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    keep = clip_to_screen(keep);
    gfx_rect_blend(0, 0, sw, keep.y, COL_BLACK, 110);
    gfx_rect_blend(0, keep.y + keep.h, sw, sh - keep.y - keep.h, COL_BLACK, 110);
    gfx_rect_blend(0, keep.y, keep.x, keep.h, COL_BLACK, 110);
    gfx_rect_blend(keep.x + keep.w, keep.y, sw - keep.x - keep.w, keep.h, COL_BLACK, 110);
    gfx_rect_outline(keep.x - 1, keep.y - 1, keep.w + 2, keep.h + 2, g_theme->care);
}

void screenshot_draw(const mouse_t *m) {
    (void)m;
    if (s_st == ST_REGION_WAIT) {
        gfx_rect_blend(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, COL_BLACK, 70);
        hint("Drag to select an area  -  Esc to cancel");
    } else if (s_st == ST_REGION_DRAG) {
        dim_around(drag_rect());
        char dim[24];
        rect_t r = drag_rect();
        ksprintf(dim, "%d x %d", (int)r.w, (int)r.h);
        i32 tw = gfx_str_role_width(dim, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 ly = r.y > 30 ? r.y - 26 : r.y + r.h + 6;
        gfx_rect_rounded(r.x, ly, tw + 16, 22, 11, g_theme->care);
        gfx_str_role(r.x + 8, gfx_role_label_y(ly, 22, FONT_ROLE_UI, 1, FONT_W_REGULAR), dim, g_theme->on_care, FONT_ROLE_UI, 1, FONT_W_BOLD);
    } else if (s_st == ST_WINDOW_PICK) {
        if (s_hover_win) dim_around(canvas_rect(s_hover_win->rect));
        else gfx_rect_blend(0, 0, (i32)SCREEN_W, (i32)SCREEN_H, COL_BLACK, 70);
        hint("Click a window to capture it  -  Esc to cancel");
    }
    if (s_rec) {                       /* REC badge, top centre, never part of a frame we keep */
        char b[24];
        ksprintf(b, "REC %u", s_rec_frames);
        i32 tw = gfx_str_role_width(b, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 w = tw + 38, x = ((i32)SCREEN_W - w) / 2, y = 6;
        gfx_rect_rounded(x, y, w, 28, 14, CD_RECORDING);
        gfx_circle_fill(x + 16, y + 14, 5, CD_WHITE);
        gfx_str_role(x + 28, gfx_role_label_y(y, 28, FONT_ROLE_UI, 1, FONT_W_REGULAR), b, CD_WHITE, FONT_ROLE_UI, 1, FONT_W_BOLD);
    }
}

/* After the frame is composed (overlay already skipped for capture states). */
void screenshot_post_frame(void) {
    if (s_st == ST_FULL_NEXT || s_st == ST_CAPTURE_NEXT) {
        char path[160];
        bool ok = screenshot_save_rect(s_st == ST_FULL_NEXT ? NULL : &s_cap, path, sizeof path);
        s_st = ST_IDLE;
        report(ok, path);
    }
    if (s_rec) rec_frame();
}

bool screenshot_capture_pending(void) { return s_st == ST_FULL_NEXT || s_st == ST_CAPTURE_NEXT; }
