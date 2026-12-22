/* =============================================================================
 * CareOS gui/overview.c -- Overview (CareOS Next)
 *
 * The canvas's Overview: the desktop dimmed under --bg at 70 %, a strip of Flow
 * cards along the top (each a miniature of its windows, dot, name, count), and
 * every window of this Flow scaled into a centred grid with its app's icon and
 * name under it. Windows glide from where they are into the grid on the
 * Arrive spring and back on the way out.
 *
 *   click a window   go to it (Overview closes)
 *   drag a window    onto a Flow card to move it to that Flow
 *   click a Flow     switch to it (the current one closes Overview)
 *   Esc / Enter / a click on the dimmed desktop closes it
 *
 * The thumbnails are the windows' real pixels: on a whole frame each window is
 * drawn alone at its place (wm_window_pixels), copied, and box-filtered down to
 * its grid size. They are refreshed when the window set changes and once a
 * second while Overview is open.
 * ============================================================================= */
#include "canvas.h"
#include "kernel.h"
#include "gui.h"
#include "wl/wl_apps.h"
#include "ui.h"
#include "tokens.h"
#include "damage.h"
#include "overview_layout.h"

bool wm_window_pixels(window_t *w, u32 *dst);                                   /* gui/wm.c */
void gui_wallpaper_draw(void);                                                  /* gui/gui.c */
const char *shell_app_name(app_id_t app);                                       /* gui/taskbar.c */
void ov_grid(const ov_box_t *wins, u32 n, i32 x0, i32 y0, i32 w, i32 h, ov_box_t *out);   /* overview_layout.c */

static bool     s_open = false;
static bool     s_ready = false;
static spring_t s_sp;
static u32      s_last_ms = 0;

typedef struct { u32 inst; i32 ww, wh, tw, th; u32 *px; } thumb_t;
static thumb_t s_th[MAX_WINDOWS];
static u32     s_cap_sig = 0, s_cap_ms = 0;
static bool    s_cap_ok = false;

static u32  s_press_inst = 0;                 /* a window thumbnail under the press */
static bool s_pressed = false, s_drag_moved = false;
static i32  s_press_x, s_press_y, s_drag_ox, s_drag_oy;
static int  s_hover_flow = -1;
static u32  s_hover_inst = 0;

/* ---- Flow crossfade ----------------------------------------------------------
 * Picking another Flow here does not slide the desktop: the windows area fades
 * out (drifting a little away from the Flow we go to), then the new Flow's
 * windows fade in, drifting in from that side. The Flow cards and the hint stay
 * crisp on top. The old content is a snapshot of what was on screen; the new
 * content fades against a snapshot of the dimmed backdrop under it. */
#define FADE_OUT_MS   120u
#define FADE_IN_MS    220u
#define FADE_DRIFT_PX 28
static int  s_fade_target = -1;               /* switch on the next whole frame */
static bool s_fading = false;
static u32  s_fade_t = 0, s_fade_last = 0;
static i32  s_fade_dir = 1;                   /* +1: toward a later Flow */
static u32 *s_fade_from = NULL, *s_fade_bg = NULL;
static u32  s_desk_seen = 0xFFFFFFFFu;        /* the Flow the last frame showed */

static void fade_free(void) {
    if (s_fade_from) kfree(s_fade_from);
    if (s_fade_bg) kfree(s_fade_bg);
    s_fade_from = s_fade_bg = NULL;
    s_fading = false;
    s_fade_target = -1;
}

static u32 *fade_buf(u32 **slot) {
    if (!*slot) *slot = (u32 *)kmalloc((size_t)SCREEN_W * (SCREEN_H - TASKBAR_H) * 4u);
    return *slot;
}

/* ---- Window set ------------------------------------------------------------------ */
typedef struct { window_t *w[MAX_WINDOWS]; ov_box_t src[MAX_WINDOWS], dst[MAX_WINDOWS]; u32 n; } vis_t;

static void grid_area(i32 *x0, i32 *y0, i32 *w, i32 *h) {
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - TASKBAR_H;
    *x0 = 60; *y0 = 150; *w = sw - 120; *h = uh - 150 - 58;
    if (*h < 200) *h = 200;
}

/* The Flow's windows in the canvas's order (by x, then y), and their grid boxes. */
static void collect(vis_t *V) {
    V->n = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        window_t *w = wm_get_window(i);
        if (!w || !w->active || w->minimized) continue;
        if (w->desktop != g_current_desktop && w->desktop != 0xFF) continue;
        V->w[V->n++] = w;
    }
    for (u32 a = 0; a < V->n; a++)
        for (u32 b = a + 1; b < V->n; b++) {
            rect_t ra = V->w[a]->rect, rb = V->w[b]->rect;
            if (rb.x < ra.x || (rb.x == ra.x && rb.y < ra.y)) { window_t *t = V->w[a]; V->w[a] = V->w[b]; V->w[b] = t; }
        }
    for (u32 i = 0; i < V->n; i++) {
        rect_t r = canvas_rect(V->w[i]->rect);
        V->src[i] = (ov_box_t){ r.x, r.y, r.w, r.h };
    }
    i32 x0, y0, w, h;
    grid_area(&x0, &y0, &w, &h);
    ov_grid(V->src, V->n, x0, y0, w, h, V->dst);
}

static u32 set_signature(const vis_t *V) {
    u32 s = 2166136261u ^ g_current_desktop;
    for (u32 i = 0; i < V->n; i++) {
        s = (s ^ V->w[i]->instance_id) * 16777619u;
        s = (s ^ (u32)V->src[i].w) * 16777619u;
        s = (s ^ (u32)V->src[i].h) * 16777619u;
    }
    return s ^ V->n;
}

static void thumbs_free(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (s_th[i].px) kfree(s_th[i].px);
        s_th[i].px = NULL; s_th[i].inst = 0;
    }
    s_cap_ok = false;
}

static thumb_t *thumb_for(u32 inst) {
    for (int i = 0; i < MAX_WINDOWS; i++) if (s_th[i].px && s_th[i].inst == inst) return &s_th[i];
    return NULL;
}

/* Box filter: average the opaque pixels of each source block; coverage -> alpha. */
static void box_down(const u32 *src, i32 sw, i32 sh, u32 *dst, i32 dw, i32 dh) {
    for (i32 dy = 0; dy < dh; dy++) {
        i32 y0 = dy * sh / dh, y1 = (dy + 1) * sh / dh;
        if (y1 <= y0) y1 = y0 + 1;
        for (i32 dx = 0; dx < dw; dx++) {
            i32 x0 = dx * sw / dw, x1 = (dx + 1) * sw / dw;
            if (x1 <= x0) x1 = x0 + 1;
            u32 r = 0, g = 0, b = 0, n = 0, tot = 0;
            for (i32 y = y0; y < y1 && y < sh; y++) {
                const u32 *row = src + (u32)y * (u32)sw;
                for (i32 x = x0; x < x1 && x < sw; x++) {
                    u32 p = row[x];
                    tot++;
                    if (!(p >> 24)) continue;
                    r += (p >> 16) & 0xFF; g += (p >> 8) & 0xFF; b += p & 0xFF; n++;
                }
            }
            dst[(u32)dy * (u32)dw + (u32)dx] = n ? ((n * 255u / tot) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n) : 0;
        }
    }
}

/* Draw each window alone (lowest first), copy it and shrink it to its grid box.
 * The back buffer then holds the same scene again; the caller covers it. */
static void capture(const vis_t *V) {
    thumbs_free();
    window_t *order[MAX_WINDOWS]; u32 n = V->n;
    for (u32 i = 0; i < n; i++) order[i] = V->w[i];
    for (u32 a = 0; a < n; a++)
        for (u32 b = a + 1; b < n; b++)
            if (order[b]->z_order < order[a]->z_order) { window_t *t = order[a]; order[a] = order[b]; order[b] = t; }
    for (u32 k = 0; k < n; k++) {
        window_t *w = order[k];
        u32 idx = 0;
        for (u32 i = 0; i < n; i++) if (V->w[i] == w) idx = i;
        i32 ww = w->rect.w, wh = w->rect.h, tw = V->dst[idx].w, th = V->dst[idx].h;
        if (ww <= 0 || wh <= 0 || tw <= 0 || th <= 0) continue;
        u32 *full = (u32 *)kmalloc((size_t)ww * (size_t)wh * 4u);
        if (!full) continue;
        if (wm_window_pixels(w, full)) {
            u32 *px = (u32 *)kmalloc((size_t)tw * (size_t)th * 4u);
            if (px) {
                box_down(full, ww, wh, px, tw, th);
                s_th[k] = (thumb_t){ w->instance_id, ww, wh, tw, th, px };
            }
        }
        kfree(full);
    }
    s_cap_ok = true;
    s_cap_sig = set_signature(V);
    s_cap_ms = timer_ms();
}

/* ---- Open / close -------------------------------------------------------------- */
static void ensure(void) {
    if (s_ready) return;
    motion_init(&s_sp, 0, MOTION_SPATIAL);
    s_last_ms = timer_ms();
    s_ready = true;
}

static void set_open(bool open) {
    ensure();
    s_pressed = false; s_drag_moved = false;
    if (open == s_open) return;
    s_open = open;
    fade_free();
    if (open) { s_cap_ok = false; s_desk_seen = g_current_desktop; }   /* fresh pixels on the next whole frame */
    motion_go(&s_sp, open ? SPRING_ONE : 0, open ? MOTION_SPATIAL : MOTION_EXIT);
    s_last_ms = timer_ms();
    gui_damage_full();
}

void overview_toggle(void) {
    if (canvas_on()) { canvas_see_all(); return; }       /* there the camera steps back instead */
    set_open(!s_open);
}
/* Gone at once: something covers the screen. */
void overview_drop(void) { if (s_ready) { s_open = false; fade_free(); motion_init(&s_sp, 0, MOTION_SPATIAL); } }
void overview_close(void)  { if (s_ready) set_open(false); }
bool overview_open(void)   { return s_open; }
bool overview_visible(void) { return s_open || (s_ready && (s_sp.pos > 0 || !spring_settled(&s_sp))); }
bool overview_animating(void) { return s_ready && (!spring_settled(&s_sp) || s_fading || s_fade_target >= 0); }
/* With thumbnails in hand, overview_draw paints the whole area itself (backdrop
 * included), so the windows underneath need not be drawn. */
bool overview_covers_scene(void) { return s_ready && s_cap_ok && overview_visible(); }

static void layout(ov_layout_t *L) {
    ov_layout(L, wm_desktop_count(), false, (i32)SCREEN_W, TOPBAR_H);
}

/* ---- Drawing ------------------------------------------------------------------ */
static i32 lerp(i32 a, i32 b, i32 p) { return a + (i32)(((i64)(b - a) * p) / SPRING_ONE); }

/* A Flow card: .ovflow -- window colour, 12 radius, 1.5 px edge (accent when
 * current, accent + 4 px soft ring as a drop target), a 62 px miniature with a
 * 5 px Shelf, then dot, name and window count. */
static void draw_flow_card(const ov_layout_t *L, u32 i, i32 dy, bool drop) {
    ov_box_t t = L->tile[i], nm = L->name[i];
    rect_t c = rect_make(t.x, t.y + dy, t.w, t.h + nm.h);
    bool cur = i == g_current_desktop;
    u32 ac = theme_accent_color(wm_flow_accent(i), g_theme->is_dark);
    if (drop) {
        u32 soft = tk_soft(g_theme->ground);
        for (i32 k = 4; k >= 1; k--) gfx_rect_rounded_outline(c.x - k, c.y - k, c.w + 2 * k, c.h + 2 * k, TK_R_WINDOW + k, soft);
    }
    gfx_rect_rounded(c.x, c.y, c.w, c.h, TK_R_WINDOW, g_theme->surface);
    u32 edge = (cur || drop) ? ac : g_theme->line;
    gfx_rect_rounded_outline(c.x, c.y, c.w, c.h, TK_R_WINDOW, edge);
    if (cur || drop) gfx_rect_rounded_outline(c.x + 1, c.y + 1, c.w - 2, c.h - 2, TK_R_WINDOW - 1, edge);

    rect_t mini = rect_make(c.x + 8, c.y + 8, c.w - 16, 62);
    gfx_rect_rounded(mini.x, mini.y, mini.w, mini.h, TK_R_CONTROL, g_theme->ground);
    gfx_set_clip(mini.x, mini.y, mini.w, mini.h);
    i32 sw = (i32)SCREEN_W, sh = (i32)SCREEN_H;
    for (int k = 0; k < MAX_WINDOWS; k++) {
        window_t *w = wm_get_window(k);
        if (!w || !w->active || w->minimized || w->desktop != i) continue;
        i32 x = mini.x + w->rect.x * mini.w / sw, y = mini.y + w->rect.y * mini.h / sh;
        i32 ww = w->rect.w * mini.w / sw, wh = w->rect.h * mini.h / sh;
        if (ww < 5) ww = 5;
        if (wh < 4) wh = 4;
        gfx_rect_rounded(x, y, ww, wh, 3, g_theme->surface);
        gfx_rect_rounded_outline(x, y, ww, wh, 3, g_theme->line2);
    }
    gfx_rect(mini.x, mini.y + mini.h - 5, mini.w, 5, g_theme->shelf);
    gfx_hline(mini.x, mini.y + mini.h - 5, mini.w, g_theme->line);
    gfx_clear_clip();

    i32 ry = mini.y + mini.h + 7, rh = 18;
    ui_dot(c.x + 8 + 4, ry + rh / 2, 4, ac);
    char meta[12];
    u32 wc = wm_flow_window_count(i);
    if (wc == 0) kstrcpy(meta, "Empty"); else ksprintf(meta, "%u", wc);
    i32 mw = gfx_str_role_width(meta, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role_fit(c.x + 8 + 8 + 7, gfx_role_label_y(ry, rh, FONT_ROLE_UI, 1, FONT_W_REGULAR), c.w - 16 - 15 - mw - 6,
                     wm_desktop_name(i), g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(c.x + c.w - 8 - mw, gfx_role_label_y(ry, rh, FONT_ROLE_UI, 0, FONT_W_REGULAR), meta, g_theme->tx3,
                 FONT_ROLE_UI, 0, FONT_W_REGULAR);
}

/* One window's thumbnail at box b (sh2, the window's 1 px edge; hover: accent
 * edge, 3 px soft ring and sh3). */
static void draw_thumb(window_t *w, rect_t b, bool hover, bool lifted, u8 alpha) {
    thumb_t *t = thumb_for(w->instance_id);
    i32 rr = w->rect.w > 0 ? TK_R_WINDOW * b.w / w->rect.w : 6;
    if (rr < 3) rr = 3;
    if (lifted) gfx_shadow_soft_ex(b.x, b.y, b.w, b.h, rr, 50, g_theme->is_dark ? 128 : 60, 26);
    else ui_shadow(rect_make(b.x, b.y, b.w, b.h), rr, hover);
    if (hover && !lifted) {
        u32 soft = tk_soft(g_theme->ground);
        for (i32 k = 3; k >= 1; k--) gfx_rect_rounded_outline(b.x - k, b.y - k, b.w + 2 * k, b.h + 2 * k, rr + k, soft);
    }
    if (t && t->tw > 0) {
        u32 scale = (u32)(((u64)b.w << 16) / (u32)t->tw);
        gfx_blit_argb_scaled(b.x + b.w / 2, b.y + b.h / 2, t->px, t->tw, t->th, scale, alpha);
    } else {
        gfx_rect_rounded(b.x, b.y, b.w, b.h, rr, g_theme->surface);
    }
    u32 edge = hover || lifted ? g_theme->ac : (w->focused ? g_theme->ac_line : g_theme->line);
    gfx_rect_rounded_outline(b.x, b.y, b.w, b.h, rr, edge);
}

/* "a . b" in 12.5 px --tx3, centred; the font has no middle dot, so it is drawn. */
static void draw_hint(i32 y) {
    const char *a = "Click a window to go to it", *b = "Drag it onto a Flow to move it there";
    i32 aw = gfx_str_role_width(a, FONT_ROLE_UI, 1, FONT_W_REGULAR), bw = gfx_str_role_width(b, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    i32 x = ((i32)SCREEN_W - (aw + 14 + bw)) / 2;
    gfx_str_role(x, y, a, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    gfx_rect(x + aw + 6, y + gfx_role_line_h(FONT_ROLE_UI, 1) / 2 - 1, 2, 2, g_theme->tx3);
    gfx_str_role(x + aw + 14, y, b, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
}

void overview_draw(mouse_t *m) {
    if (!overview_visible()) {
        if (s_ready && s_th[0].px == NULL) return;
        thumbs_free();
        return;
    }
    ensure();
    u32 now = timer_ms();
    spring_step(&s_sp, motion_step_dt(now - s_last_ms));          /* a capture frame delays, never jumps */
    s_last_ms = now;
    i32 p = s_sp.pos < 0 ? 0 : (s_sp.pos > SPRING_ONE ? SPRING_ONE : s_sp.pos);
    i32 sw = (i32)SCREEN_W, uh = (i32)SCREEN_H - TASKBAR_H;
    bool whole = !gfx_frame_partial();

    /* A Flow change Overview did not start (a shortcut, the Shelf): fade the new one in. */
    if (s_open && whole && !s_fading && s_fade_target < 0 &&
        s_desk_seen != 0xFFFFFFFFu && s_desk_seen != g_current_desktop) {
        s_fading = true; s_fade_t = FADE_OUT_MS; s_fade_last = now;
        s_fade_dir = g_current_desktop > s_desk_seen ? 1 : -1;
    }
    if (s_fading) {
        s_fade_t += motion_step_dt(now - s_fade_last);
        s_fade_last = now;
        if (s_fade_t >= FADE_OUT_MS + FADE_IN_MS) { int keep = s_fade_target; fade_free(); s_fade_target = keep; }
    }
    bool fade_out = s_fading && s_fade_t < FADE_OUT_MS && s_fade_from;
    bool fade_in  = s_fading && !fade_out;
    i32 fe = fade_out ? motion_ease(s_fade_t, FADE_OUT_MS)
                      : fade_in ? motion_ease(s_fade_t - FADE_OUT_MS, FADE_IN_MS) : SPRING_ONE;
    i32 fx = fade_in ? (i32)(((i64)s_fade_dir * FADE_DRIFT_PX * (SPRING_ONE - fe)) / SPRING_ONE) : 0;

    vis_t V; collect(&V);
    if (s_open && (!s_cap_ok || set_signature(&V) != s_cap_sig || (now - s_cap_ms > 1000u && !s_fading))) {
        if (whole) capture(&V);
        else gui_damage_full();
    }

    /* The scene without its windows (they are the thumbnails now), then --bg at 70 %. */
    if (s_cap_ok) {
        if (!gfx_desktop_cache_blit()) { gui_wallpaper_draw(); desktop_draw(); }
    }
    gfx_rect_blend(0, 0, sw, uh, g_theme->ground, (u8)(179 * p / SPRING_ONE));

    ov_layout_t L; layout(&L);
    i32 dy = -(i32)(((i64)(SPRING_ONE - p) * 16) / SPRING_ONE);      /* nx-drop: from 16 px above */
    bool dragging = s_pressed && s_drag_moved;

    /* Hover: a Flow card, else the topmost thumbnail under the pointer. */
    s_hover_flow = -1; s_hover_inst = 0;
    if (m && s_open) {
        for (u32 i = 0; i < L.n; i++) {
            ov_box_t c = { L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h + L.name[i].h };
            if (ov_hit(&c, m->x, m->y)) s_hover_flow = (int)i;
        }
        if (s_hover_flow < 0 && !dragging && !s_fading)
            for (u32 i = 0; i < V.n; i++) if (ov_hit(&V.dst[i], m->x, m->y)) s_hover_inst = V.w[i]->instance_id;
    }

    window_t *lift = NULL; rect_t lift_r = { 0, 0, 0, 0 };
    if (fade_out) {
        /* The old Flow's windows, fading away over the new backdrop. */
        u8 a = (u8)(255 - (255 * fe) / SPRING_ONE);
        if (a > 5) gfx_blend_image(0, 0, s_fade_from, sw, uh, a);
    } else if (s_cap_ok) {
        u32 *bg = (fade_in && whole) ? fade_buf(&s_fade_bg) : NULL;
        if (bg) gfx_snapshot_rect(0, 0, sw, uh, bg);              /* what the new windows fade in over */
        for (u32 i = 0; i < V.n; i++) {
            window_t *w = V.w[i];
            rect_t b = rect_make(lerp(V.src[i].x, V.dst[i].x, p) + fx, lerp(V.src[i].y, V.dst[i].y, p),
                                 lerp(V.src[i].w, V.dst[i].w, p), lerp(V.src[i].h, V.dst[i].h, p));
            if (b.w < 4 || b.h < 4) continue;
            if (dragging && w->instance_id == s_press_inst && m) {
                lift = w; lift_r = rect_make(m->x - s_drag_ox, m->y - s_drag_oy, V.dst[i].w, V.dst[i].h);
                continue;
            }
            draw_thumb(w, b, w->instance_id == s_hover_inst && p >= SPRING_ONE - 64, false, 255);
            if (p >= SPRING_ONE * 7 / 8) {                            /* .ovlbl: icon 18 + app name */
                const char *nm = shell_win_name(w);
                if (w->app == APP_SCRIPT || !kstrcmp(nm, "App")) nm = w->title;
                i32 nw = gfx_str_role_width(nm, FONT_ROLE_UI, 1, FONT_W_BOLD);
                i32 lw = 18 + 7 + nw, lx = V.dst[i].x + fx + (V.dst[i].w - lw) / 2, ly = V.dst[i].y + V.dst[i].h + 8;
                if (lw > V.dst[i].w) { lx = V.dst[i].x + fx; nw = V.dst[i].w - 25; }
                shell_win_icon(w, lx, ly, 18);
                gfx_str_role_fit(lx + 25, gfx_role_label_y(ly, 18, FONT_ROLE_UI, 1, FONT_W_REGULAR), nw, nm, g_theme->ink,
                                 FONT_ROLE_UI, 1, FONT_W_BOLD);
            }
        }
        if (bg) {
            u8 a = (u8)(255 - (255 * fe) / SPRING_ONE);               /* backdrop over the new windows, thinning out */
            if (a > 5) gfx_blend_image(0, 0, bg, sw, uh, a);
        }
    }

    /* A Flow card was clicked: keep what is on screen now as the fade's start,
     * then switch. The cards below already show the new Flow as current. */
    if (s_fade_target >= 0 && whole) {
        u32 to = (u32)s_fade_target;
        s_fade_target = -1;
        if (to < wm_desktop_count() && to != g_current_desktop) {
            u32 *from = fade_buf(&s_fade_from);
            if (from) gfx_snapshot_rect(0, 0, sw, uh, from);
            s_fade_dir = to > g_current_desktop ? 1 : -1;
            wm_switch_desktop(to);
            s_cap_ok = false;                                         /* the new Flow's thumbnails next frame */
            s_fading = true;
            s_fade_t = from ? 0 : FADE_OUT_MS;                        /* no memory: fade in only */
            s_fade_last = timer_ms();
        }
    }
    if (s_open) s_desk_seen = g_current_desktop;

    for (u32 i = 0; i < L.n; i++)
        draw_flow_card(&L, i, dy, s_cap_ok && dragging && s_hover_flow == (int)i && i != g_current_desktop);
    if (lift) draw_thumb(lift, lift_r, false, true, 235);
    if (p > SPRING_ONE / 2) draw_hint(uh - 14 - gfx_role_line_h(FONT_ROLE_UI, 1));
}

/* ---- Input ------------------------------------------------------------------ */
bool overview_handle_mouse(mouse_t *m) {
    if (!s_open) return overview_visible();                      /* still gliding away: swallow nothing new */
    if (m->y < TOPBAR_H) return false;
    if (m->y >= (i32)SCREEN_H - TASKBAR_H && !s_pressed) return false;   /* the Shelf stays usable */
    g_cursor_shape = CURSOR_ARROW;
    ov_layout_t L; layout(&L);
    vis_t V; collect(&V);

    if (s_pressed) {
        window_t *w = wm_find_instance(s_press_inst);
        if (!w) { s_pressed = false; return true; }
        if (m->left) {                                           /* still held */
            i32 ddx = m->x - s_press_x, ddy = m->y - s_press_y;
            if (!s_drag_moved && ddx * ddx + ddy * ddy > 25) s_drag_moved = true;
            if (s_drag_moved) gui_damage_full();
            return true;
        }
        s_pressed = false;
        if (s_drag_moved) {                                      /* dropped */
            s_drag_moved = false;
            for (u32 i = 0; i < L.n; i++) {
                ov_box_t c = { L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h + L.name[i].h };
                if (i == g_current_desktop || !ov_hit(&c, m->x, m->y)) continue;
                wm_desktop_move_window(w, i);
                notify_push("Flows", "The window moved to another Flow.", g_theme->ac);
                break;
            }
            gui_damage_full();
            return true;
        }
        wm_focus(w);                                             /* a click: go to it */
        set_open(false);
        return true;
    }
    if (!m->left_clicked) return true;

    for (u32 i = 0; i < L.n; i++) {                              /* a Flow card */
        ov_box_t c = { L.tile[i].x, L.tile[i].y, L.tile[i].w, L.tile[i].h + L.name[i].h };
        if (!ov_hit(&c, m->x, m->y)) continue;
        if (i == g_current_desktop) set_open(false);
        else { s_fade_target = (int)i; gui_damage_full(); }      /* switched and faded in overview_draw */
        return true;
    }
    for (u32 i = V.n; i-- > 0;) {                                /* a window's thumbnail */
        if (!ov_hit(&V.dst[i], m->x, m->y)) continue;
        s_pressed = true; s_drag_moved = false;
        s_press_inst = V.w[i]->instance_id;
        s_press_x = m->x; s_press_y = m->y;
        s_drag_ox = m->x - V.dst[i].x; s_drag_oy = m->y - V.dst[i].y;
        return true;
    }
    set_open(false);                                             /* the dimmed desktop */
    return true;
}

bool overview_key(char c) {
    if (!s_open) return false;
    if (c == 0x1B || c == '\n' || c == '\r') { set_open(false); return true; }
    return false;
}
