/* =============================================================================
 * CareOS gui/dnd.c -- drag-and-drop session, target registry, visual feedback
 * ============================================================================= */
#include "canvas.h"
#include "dnd.h"
#include "wl/wl_careos.h"

#define DND_THRESHOLD 6
#define DND_DATA_MAX  1024u
#define DND_IMG_MAX   (256u * 256u)

typedef struct { u32 mask; dnd_drop_fn fn; } dnd_target_t;
static dnd_target_t s_targets[32];
static bool s_wired = false;

static dnd_payload_t s_pl;
static bool s_armed = false, s_active = false;
static i32  s_ax, s_ay;

void dnd_register_target(app_id_t app, u32 accept_mask, dnd_drop_fn fn) {
    if ((u32)app >= 32) return;
    s_targets[app].mask = accept_mask;
    s_targets[app].fn = fn;
}

static void ensure_wired(void) {
    if (s_wired) return;
    s_wired = true;
    dnd_wire_builtin_targets();
}

static void payload_free(void) {
    if (s_pl.data) kfree(s_pl.data);
    if (s_pl.more) kfree(s_pl.more);
    if (s_pl.px) kfree(s_pl.px);
    kmemset(&s_pl, 0, sizeof s_pl);
}

static void set_label(const char *s) {
    u32 o = 0;
    for (u32 i = 0; s[i] && o < sizeof s_pl.label - 1; i++) {
        char c = s[i];
        s_pl.label[o++] = (c >= 32 && c < 127) ? c : ' ';
    }
    s_pl.label[o] = '\0';
}

static bool arm_str(u32 type, window_t *src, const char *s, u32 len, const char *label, i32 x, i32 y) {
    if (!s || !len || s_active) return false;
    payload_free();
    if (len > DND_DATA_MAX) len = DND_DATA_MAX;
    s_pl.data = (char *)kmalloc(len + 1);
    if (!s_pl.data) return false;
    kmemcpy(s_pl.data, s, len);
    s_pl.data[len] = '\0';
    s_pl.len = len; s_pl.type = type; s_pl.src = src; s_pl.src_app = src ? src->app : APP_NONE;
    set_label(label && label[0] ? label : s_pl.data);
    s_armed = true; s_ax = x; s_ay = y;
    return true;
}

bool dnd_arm_text(window_t *src, const char *text, u32 len, const char *label, i32 x, i32 y) {
    return arm_str(DND_TEXT, src, text, len, label, x, y);
}
bool dnd_arm_url(window_t *src, const char *url, i32 x, i32 y) {
    return arm_str(DND_URL, src, url, url ? (u32)kstrlen(url) : 0, url, x, y);
}
bool dnd_arm_file(window_t *src, const char *path, i32 x, i32 y) {
    const char *b = path ? kstrrchr(path, '/') : NULL;
    return arm_str(DND_FILE, src, path, path ? (u32)kstrlen(path) : 0, b ? b + 1 : path, x, y);
}
bool dnd_arm_files(window_t *src, const char *paths, u32 n, i32 x, i32 y) {
    char one[FS_PATH_MAX]; u32 k = 0;
    while (paths[k] && paths[k] != '\n' && k < sizeof one - 1) { one[k] = paths[k]; k++; }
    one[k] = 0;
    if (!dnd_arm_file(src, one, x, y) || n < 2) return s_armed;
    u32 len = (u32)kstrlen(paths);
    if ((s_pl.more = (char *)kmalloc(len + 1))) { kmemcpy(s_pl.more, paths, len + 1); ksprintf(s_pl.label, "%u things", n); }
    return true;
}
bool dnd_arm_image(window_t *src, const u32 *px, u32 w, u32 h, const char *label, i32 x, i32 y) {
    if (!px || !w || !h || (u64)w * h > DND_IMG_MAX || s_active) return false;
    payload_free();
    s_pl.px = (u32 *)kmalloc((size_t)w * h * 4u);
    if (!s_pl.px) return false;
    kmemcpy(s_pl.px, px, (size_t)w * h * 4u);
    s_pl.w = w; s_pl.h = h; s_pl.type = DND_IMAGE; s_pl.src = src; s_pl.src_app = src ? src->app : APP_NONE;
    set_label(label && label[0] ? label : "Image");
    s_armed = true; s_ax = x; s_ay = y;
    return true;
}

bool dnd_active(void) { return s_active; }

void dnd_cancel(void) {
    wl_win_drag_end(false);
    s_armed = s_active = false;
    payload_free();
}

window_t *dnd_window_at(i32 x, i32 y) {
    window_t *best = NULL; u32 bz = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->minimized || !wm_on_current_desktop(w)) continue;
        if (rect_contains(w->rect, x, y) && (!best || w->z_order >= bz)) { best = w; bz = w->z_order; }
    }
    return best;
}

static bool s_wl;                                          /* the program under it would take it */
static bool accepts(window_t *w) {
    if (!w || (u32)w->app >= 32) return false;
    ensure_wired();
    if (w->app == APP_LINUX) return s_wl;                  /* its program says */
    return s_targets[w->app].fn && (s_targets[w->app].mask & s_pl.type);
}

bool dnd_handle_mouse(mouse_t *m) {
    i32 wx = m->x, wy = m->y;                  /* where windows and apps see the pointer */
    canvas_to_world(&wx, &wy);
    if (s_armed && !s_active) {
        if (!m->left) { dnd_cancel(); return false; }
        i32 dx = wx - s_ax, dy = wy - s_ay;
        if (dx * dx + dy * dy >= DND_THRESHOLD * DND_THRESHOLD) { s_active = true; s_wl = false; wl_win_drag_begin(&s_pl); }
        else return false;
    }
    if (!s_active) return false;

    g_cursor_shape = CURSOR_MOVE;
    window_t *t = taskbar_contains(m->x, m->y) ? NULL : dnd_window_at(wx, wy);
    s_wl = wl_win_drag(t, wx, wy);
    if (!m->left) {                       /* drop */
        if (t && t->app == APP_LINUX) { wm_focus(t); wl_win_drag_end(true); }     /* its program may still be thinking about it */
        else if (t && accepts(t)) {
            wm_focus(t);
            if (!s_targets[t->app].fn(t, &s_pl, wx, wy))
                notify_push("Drop", "That app couldn't use the dropped item", COL_YELLOW);
        }
        dnd_cancel();
        return true;
    }
    return true;
}

bool dnd_handle_key(char c) {
    if (!s_active) return false;
    if (c == 0x1B) dnd_cancel();
    return true;                           /* keys are ignored mid-drag */
}

void dnd_draw(const mouse_t *m) {
    if (!s_active) return;
    i32 wx = m->x, wy = m->y;
    canvas_to_world(&wx, &wy);
    window_t *t = taskbar_contains(m->x, m->y) ? NULL : dnd_window_at(wx, wy);
    bool ok = t && accepts(t);

    if (ok) {
        rect_t cr = canvas_rect(wm_client_rect(t)), tr = canvas_rect(t->rect);
        gfx_rect_blend(cr.x, cr.y, cr.w, cr.h, COL_GREEN, 28);
        gfx_rect_rounded_outline(tr.x, tr.y, tr.w, tr.h, TK_R(10), COL_GREEN);
        gfx_rect_rounded_outline(tr.x + 1, tr.y + 1, tr.w - 2, tr.h - 2, TK_R(10), COL_GREEN);
    }

    /* Ghost chip: kind tag + label, offset from the pointer. */
    const char *tag = s_pl.type == DND_IMAGE ? "IMG" : s_pl.type == DND_FILE ? "FILE"
                    : s_pl.type == DND_URL ? "URL" : "TXT";
    i32 tw = gfx_str_role_width(s_pl.label, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (tw > 220) tw = 220;
    i32 gw = 62 + tw + 14, gh = 34;
    i32 gx = m->x + 16, gy = m->y + 14;
    if (gx + gw > (i32)SCREEN_W) gx = (i32)SCREEN_W - gw;
    if (gy + gh > (i32)SCREEN_H) gy = (i32)SCREEN_H - gh;
    gfx_shadow_soft(gx, gy, gw, gh, 12);
    gfx_rect_rounded_blend(gx, gy, gw, gh, TK_R(12), COL_SURFACE, 235);
    gfx_rect_rounded_outline(gx, gy, gw, gh, TK_R(12), ok ? COL_GREEN : COL_BORDER);
    u32 tint = s_pl.type == DND_FILE ? COL_ORANGE : s_pl.type == DND_IMAGE ? COL_PURPLE : COL_PRIMARY;
    gfx_rect_rounded(gx + 5, gy + 5, 46, gh - 10, TK_R(8), tint);
    gfx_str_role(gx + 5 + (46 - gfx_str_role_width(tag, FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2,
                 gfx_role_label_y(gy, gh, FONT_ROLE_UI, 0, FONT_W_REGULAR), tag, COL_WHITE, FONT_ROLE_UI, 0, FONT_W_BOLD);
    gfx_str_role_fit(gx + 58, gfx_role_label_y(gy, gh, FONT_ROLE_UI, 1, FONT_W_REGULAR), tw, s_pl.label,
                     COL_TEXT, FONT_ROLE_UI, 1, FONT_W_REGULAR);

    /* Accept / reject badge on the pointer. */
    i32 bx = m->x + 8, by = m->y + 8;
    gfx_circle_fill(bx, by, 8, ok ? COL_GREEN : COL_RED);
    gfx_str_role(bx - 4, by - 8, ok ? "+" : "x", COL_WHITE, FONT_ROLE_UI, 0, FONT_W_BOLD);
}
