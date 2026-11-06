/* =============================================================================
 * CareOS gui/overview.c -- the desktop overview (Mission Control style)
 *
 * A bar under the menu bar with one thumbnail per desktop, a "+" tile to make a
 * new one and a name under each. Click a thumbnail to go there, double-click a
 * name to rename it, use the little x to remove a desktop (its windows move to
 * its neighbour). The bar glides down on a spring while a soft scrim dims the
 * scene. Thumbnails are drawn from the real window list, so they are always live.
 * ============================================================================= */
#include "kernel.h"
#include "gui.h"
#include "hue.h"
#include "overview_layout.h"

static bool     s_open = false;
static bool     s_ready = false;
static spring_t s_sp;
static u32      s_last_ms = 0;
static int      s_rename = -1;                 /* desktop being renamed, or -1 */
static char     s_buf[DESK_NAME_MAX];
static u32      s_len = 0;
static int      s_click_idx = -1;              /* last name clicked, for double-click */
static u32      s_click_ms = 0;
static int      s_hover = -1;                  /* tile under the pointer */

#define DBL_CLICK_MS 450

static void ensure(void) {
    if (s_ready) return;
    motion_init(&s_sp, 0, MOTION_SPATIAL);
    s_last_ms = timer_ms();
    s_ready = true;
}

static void set_open(bool open) {
    ensure();
    if (open == s_open) return;
    s_open = open;
    if (!open) s_rename = -1;
    motion_go(&s_sp, open ? SPRING_ONE : 0, open ? MOTION_SPATIAL : MOTION_EXIT);
    s_last_ms = timer_ms();
}

void overview_toggle(void) { set_open(!s_open); }
void overview_close(void)  { if (s_ready) set_open(false); }
bool overview_open(void)   { return s_open; }
bool overview_visible(void) { return s_open || (s_ready && (s_sp.pos > 0 || !spring_settled(&s_sp))); }
bool overview_animating(void) { return s_ready && !spring_settled(&s_sp); }

static void layout(ov_layout_t *L) {
    ov_layout(L, wm_desktop_count(), true, (i32)SCREEN_W, TOPBAR_H);
}

static void commit_rename(void) {
    if (s_rename >= 0) {
        s_buf[s_len] = 0;
        wm_desktop_rename((u32)s_rename, s_buf);
    }
    s_rename = -1;
}

/* -- Drawing ---------------------------------------------------------------- */
static u32 tile_color(u32 i) {
    u32 c = g_theme->is_dark ? 0xFF16424Cu : 0xFFCFE3EAu;       /* the Care wallpaper's base tone */
    hue_rotate_px(&c, 1, desks_hue(i));
    return c & 0xFFFFFFu;
}

static void draw_mini_windows(u32 desk, const ov_box_t *t) {
    const wm_chrome_palette_t *ch = theme_window_chrome();
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    u32 last_z = 0; bool first = true;
    for (int pass = 0; pass < MAX_WINDOWS; pass++) {           /* painter's order, lowest z first */
        window_t *pick = NULL;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            window_t *w = wm_get_window(i);
            if (!w || !w->active || w->minimized) continue;
            if (w->desktop != desk && w->desktop != 0xFF) continue;
            if (!first && w->z_order <= last_z) continue;
            if (!pick || w->z_order < pick->z_order) pick = w;
        }
        if (!pick) break;
        first = false; last_z = pick->z_order;
        i32 x = t->x + (i32)((i64)pick->rect.x * t->w / sw);
        i32 y = t->y + (i32)((i64)pick->rect.y * t->h / sh);
        i32 w = (i32)((i64)pick->rect.w * t->w / sw), h = (i32)((i64)pick->rect.h * t->h / sh);
        if (w < 4) w = 4;
        if (h < 4) h = 4;
        if (x < t->x) x = t->x;
        if (y < t->y) y = t->y;
        if (x + w > t->x + t->w) w = t->x + t->w - x;
        if (y + h > t->y + t->h) h = t->y + t->h - y;
        if (w < 2 || h < 2) continue;
        gfx_rect_rounded(x, y, w, h, 2, ch->body);
        i32 bh = h / 5 < 2 ? 2 : h / 5;
        gfx_rect(x + 1, y + 1, w - 2, bh, ch->bar);
        gfx_rect_rounded_outline(x, y, w, h, 2, ch->border);
    }
}

void overview_draw(mouse_t *m) {
    if (!overview_visible()) return;
    ensure();
    u32 now = timer_ms();
    spring_step(&s_sp, motion_scale(now - s_last_ms));
    s_last_ms = now;
    i32 p = s_sp.pos < 0 ? 0 : s_sp.pos;
    i32 pc = p > SPRING_ONE ? SPRING_ONE : p;

    ov_layout_t L; layout(&L);
    i32 w = (i32)SCREEN_W, h = (i32)SCREEN_H;
    gfx_rect_blend(0, TOPBAR_H, w, h - TOPBAR_H, COL_BLACK, (u8)(120 * pc / SPRING_ONE));   /* scrim */

    i32 dy = -(i32)(((i64)(SPRING_ONE - p) * (L.strip.h + 8)) / SPRING_ONE);            /* glide down from the menu bar */
    gfx_set_clip_base(0, TOPBAR_H, w, h - TOPBAR_H);
    gfx_rect_blend(0, L.strip.y + dy, w, L.strip.h, g_theme->is_dark ? 0x0E1318u : 0xF4F4F6u, 226);
    gfx_hline(0, L.strip.y + dy + L.strip.h - 1, w, g_theme->is_dark ? 0x2A323Au : 0xD0D3D8u);

    s_hover = -1;
    for (u32 i = 0; i < L.n; i++) {
        ov_box_t t = L.tile[i]; t.y += dy;
        ov_box_t nm = L.name[i]; nm.y += dy;
        bool cur = i == g_current_desktop;
        bool hov = m && ov_hit(&t, m->x, m->y);
        if (hov) s_hover = (int)i;
        gfx_rect_rounded(t.x, t.y, t.w, t.h, 8, tile_color(i));
        draw_mini_windows(i, &t);
        gfx_rect_rounded_outline(t.x, t.y, t.w, t.h, 8, cur ? g_theme->care : (hov ? g_theme->ink2 : (g_theme->is_dark ? 0x3A444Cu : 0xB8BCC2u)));
        if (cur) gfx_rect_rounded_outline(t.x - 1, t.y - 1, t.w + 2, t.h + 2, 9, g_theme->care);
        if (hov && L.n > 1) {
            ov_box_t c = L.close[i]; c.y += dy;
            gfx_circle_fill(c.x + 11, c.y + 11, 10, 0xD93A3Au);
            gfx_line(c.x + 7, c.y + 7, c.x + 15, c.y + 15, 0xFFFFFF);
            gfx_line(c.x + 15, c.y + 7, c.x + 7, c.y + 15, 0xFFFFFF);
        }
        if ((int)i == s_rename) {
            gfx_rect_rounded(nm.x, nm.y, nm.w, nm.h, 6, g_theme->is_dark ? 0x1E262Eu : 0xFFFFFFu);
            gfx_rect_rounded_outline(nm.x, nm.y, nm.w, nm.h, 6, g_theme->care);
            s_buf[s_len] = 0;
            i32 ty = nm.y + (nm.h - gfx_role_line_h(FONT_ROLE_UI, 1)) / 2;
            gfx_str_role_fit(nm.x + 8, ty, nm.w - 16, s_buf, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
            if (((now / 500) & 1) == 0) {
                i32 cx = nm.x + 8 + gfx_str_role_width(s_buf, FONT_ROLE_UI, 1, FONT_W_REGULAR);
                if (cx > nm.x + nm.w - 8) cx = nm.x + nm.w - 8;
                gfx_rect(cx + 1, nm.y + 4, 2, nm.h - 8, g_theme->care);
            }
        } else {
            const char *name = wm_desktop_name(i);
            i32 tw = gfx_str_role_width(name, FONT_ROLE_UI, 1, cur ? FONT_W_BOLD : FONT_W_REGULAR);
            if (tw > nm.w) tw = nm.w;
            i32 ty = nm.y + (nm.h - gfx_role_line_h(FONT_ROLE_UI, 1)) / 2;
            gfx_str_role_fit(nm.x + (nm.w - tw) / 2, ty, nm.w, name, cur ? g_theme->ink : g_theme->ink2,
                             FONT_ROLE_UI, 1, cur ? FONT_W_BOLD : FONT_W_REGULAR);
        }
    }
    if (L.has_plus) {
        ov_box_t t = L.plus; t.y += dy;
        bool hov = m && ov_hit(&t, m->x, m->y);
        if (hov) s_hover = DESK_MAX;
        u32 col = hov ? g_theme->ink : g_theme->ink2;
        gfx_rect_rounded(t.x, t.y, t.w, t.h, 8, g_theme->is_dark ? 0x1A2128u : 0xE6E8EBu);
        gfx_rect_rounded_outline(t.x, t.y, t.w, t.h, 8, hov ? g_theme->care : (g_theme->is_dark ? 0x3A444Cu : 0xB8BCC2u));
        i32 cx = t.x + t.w / 2, cy = t.y + t.h / 2;
        gfx_rect(cx - 10, cy - 1, 21, 3, col);
        gfx_rect(cx - 1, cy - 10, 3, 21, col);
    }
    gfx_clear_clip_base();
}

/* -- Input ------------------------------------------------------------------ */
bool overview_handle_mouse(mouse_t *m) {
    if (!s_open) return overview_visible();                      /* still sliding away: swallow nothing new */
    if (m->y < TOPBAR_H) return false;                           /* the menu bar stays usable */
    g_cursor_shape = CURSOR_ARROW;
    if (!m->left_clicked) return true;

    ov_layout_t L; layout(&L);
    if (m->y >= L.strip.y + L.strip.h) { commit_rename(); set_open(false); return true; }   /* a click outside the bar */

    for (u32 i = 0; i < L.n; i++) {
        if (L.n > 1 && ov_hit(&L.tile[i], m->x, m->y) && ov_hit(&L.close[i], m->x, m->y)) {
            commit_rename();
            wm_desktop_delete(i);
            return true;
        }
        if (ov_hit(&L.name[i], m->x, m->y)) {
            u32 now = timer_ms();
            if (s_rename == (int)i) return true;                 /* a click inside the text field */
            commit_rename();
            if ((int)i == s_click_idx && now - s_click_ms < DBL_CLICK_MS) {
                s_rename = (int)i;
                kstrncpy(s_buf, wm_desktop_name(i), DESK_NAME_MAX - 1);
                s_buf[DESK_NAME_MAX - 1] = 0;
                s_len = (u32)kstrlen(s_buf);
                s_click_idx = -1;
            } else {
                s_click_idx = (int)i; s_click_ms = now;
                wm_switch_desktop(i);
            }
            return true;
        }
        if (ov_hit(&L.tile[i], m->x, m->y)) {
            commit_rename();
            wm_switch_desktop(i);
            set_open(false);
            return true;
        }
    }
    if (L.has_plus && ov_hit(&L.plus, m->x, m->y)) { commit_rename(); wm_desktop_new(); return true; }
    commit_rename();
    return true;
}

bool overview_key(char c) {
    if (!s_open) return false;
    if (s_rename >= 0) {
        if (c == '\n' || c == '\r') { commit_rename(); return true; }
        if (c == 0x1B) { s_rename = -1; return true; }
        if (c == '\b' || c == 0x7F) { if (s_len) s_len--; return true; }
        if ((unsigned char)c >= 32 && (unsigned char)c < 127 && s_len < DESK_NAME_MAX - 1) s_buf[s_len++] = c;
        return true;
    }
    if (c == 0x1B || c == '\n' || c == '\r') { set_open(false); return true; }
    return false;
}
