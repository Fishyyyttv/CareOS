/* gui/ui.c -- the CareOS Next UI kit (Component library artboard).
 *
 * Everything reads the theme tokens (gui/tokens.h, theme_t); nothing here
 * hard-codes a palette colour except the white switch knob. Depth without
 * glass: surfaces are opaque, Dusk lifts them by lightness and Daylight by
 * shadow. With the spatial look on, the shell's panels are glass instead. */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "ui_icons.h"
#include "ui_glyph_raster.h"

#define WHITE CD_WHITE

u32 ui_mix(u32 bg, u32 fg, u8 alpha) {
    u32 a = alpha, ia = 255u - a;
    u32 r = (((bg >> 16) & 0xFF) * ia + ((fg >> 16) & 0xFF) * a) / 255u;
    u32 g = (((bg >>  8) & 0xFF) * ia + ((fg >>  8) & 0xFF) * a) / 255u;
    u32 b = (( bg        & 0xFF) * ia + ( fg        & 0xFF) * a) / 255u;
    return (r << 16) | (g << 8) | b;
}

void ui_hairline(rect_t r, i32 radius, u32 under) {
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, radius, tk_hair(under));
}

/* --sh2: resting windows, cards that float. --sh3: focused window, popovers. */
void ui_shadow(rect_t r, i32 radius, bool raised) {
    bool d = g_theme->is_dark;
    if (raised) gfx_shadow_soft_ex(r.x, r.y, r.w, r.h, radius, 40, d ? 128 : 56, d ? 20 : 16);
    else        gfx_shadow_soft_ex(r.x, r.y, r.w, r.h, radius, 20, d ? 82 : 31, d ? 6 : 4);
}

static void shadow_for(rect_t r, i32 radius, u32 flags) {
    if (flags & UI_GLASS_SHADOW_L)                             ui_shadow(r, radius, true);
    else if (flags & (UI_GLASS_SHADOW_M | UI_GLASS_SHADOW_S))  ui_shadow(r, radius, false);
}

/* ---- Frame hooks -------------------------------------------------------------
 * The v10 glass cache is gone with the glass; the hooks stay so gui_run and
 * the damage callers do not change. */
static bool g_reduce_transparency = false;
void ui_frame_begin(void) {}
void ui_frame_end(u32 frame_ms) { (void)frame_ms; }
void ui_damage(rect_t r) { (void)r; }
void ui_damage_all(void) {}
void ui_glass_forget(u32 id) { (void)id; }
void ui_set_reduce_transparency(bool on) { g_reduce_transparency = on; }
bool ui_glass_tint_only(void) { return true; }

/* A floating panel's surface: glass in the spatial look, else solid. */
void ui_surface(rect_t r, i32 radius, u32 tint) {
    theme_glass_t g = theme_glass();
    if (gfx_glass_rect(r.x, r.y, r.w, r.h, radius, tint, g.panel))
        gfx_ring_blend(r.x + 1, r.y + 1, r.w - 2, r.h - 2, radius - 1, WHITE, g.rim);
    else gfx_rect_rounded(r.x, r.y, r.w, r.h, radius, tint);
}
bool ui_reduce_transparency(void) { return g_reduce_transparency; }

/* ---- Surfaces ------------------------------------------------------------------ */
void ui_glass(u32 id, rect_t r, i32 radius, u32 tint, u8 alpha, i32 blur, u32 flags) {
    (void)id; (void)alpha; (void)blur;
    if (r.w <= 0 || r.h <= 0) return;
    shadow_for(r, radius, flags);
    ui_surface(r, radius, tint);
    if (flags & UI_GLASS_HAIRLINE) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, radius, tk_hair2(tint));
}

void ui_panel(rect_t r, i32 radius, u32 fill, u32 flags) {
    shadow_for(r, radius, flags);
    gfx_rect_rounded(r.x, r.y, r.w, r.h, radius, fill);
    if (flags & UI_GLASS_HAIRLINE) ui_hairline(r, radius, fill);
}

/* A popover: --pop surface, 14 radius, stronger hairline, --sh3. */
void ui_pop(rect_t r) {
    ui_shadow(r, TK_R_POP, true);
    ui_surface(r, TK_R_POP, g_theme->pop);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_POP, tk_hair2(g_theme->pop));
}

/* A settings-style group: 12 radius outline on the surface it sits on. */
void ui_group(rect_t r, u32 under) {
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, tk_hair(under));
}

/* A card: --card fill, hairline, 12 radius. */
void ui_card(rect_t r) {
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, g_theme->card);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, tk_hair(g_theme->card));
}

/* ---- Controls ------------------------------------------------------------------- */
ui_state_t ui_state_for(rect_t r, const mouse_t *m, bool pressed, bool disabled) {
    if (disabled) return UI_DISABLED;
    if (!m || !rect_contains(r, m->x, m->y)) return UI_NORMAL;
    return pressed ? UI_PRESSED : UI_HOVER;
}

static void label_centered(rect_t r, const char *s, u32 fg, font_weight_t w) {
    i32 tw = gfx_str_role_width(s, FONT_ROLE_UI, 1, w);
    gfx_str_role(r.x + (r.w - tw) / 2, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, w), s, fg, FONT_ROLE_UI, 1, w);
}

/* Focus shows a 2 px ring in the Flow accent, 2 px out. Never a glow. A 1 px
 * window-colour hairline sits between, so the ring reads on accent buttons. */
void ui_focus_ring(rect_t r, i32 radius) {
    gfx_rect_rounded_outline(r.x - 1, r.y - 1, r.w + 2, r.h + 2, radius + 1, g_theme->surface);
    gfx_rect_rounded_outline(r.x - 2, r.y - 2, r.w + 4, r.h + 4, radius + 2, g_theme->ac);
    gfx_rect_rounded_outline(r.x - 3, r.y - 3, r.w + 6, r.h + 6, radius + 3, g_theme->ac);
}

void ui_button(rect_t r, const char *label, ui_button_kind_t kind, ui_state_t st) {
    bool hot = (st == UI_HOVER || st == UI_PRESSED);
    u32 bg = hot ? g_theme->hover2 : g_theme->card, fg = g_theme->ink;
    bool fill = true, border = true;
    switch (kind) {
    case UI_BTN_PRIMARY:    bg = g_theme->ac;    fg = g_theme->ac_ink; border = false; break;
    case UI_BTN_DANGER:     bg = g_theme->error; fg = g_theme->is_dark ? CD_DANGER_INK : WHITE; border = false; break;
    case UI_BTN_PILL_LIGHT: bg = g_theme->ink;   fg = g_theme->ground; border = false; break;
    case UI_BTN_GHOST:      fill = hot; border = false; bg = g_theme->hover2; break;
    default: break;
    }
    /* A press shrinks the control to 97 %. */
    if (st == UI_PRESSED) {
        i32 dx = r.w * 3 / 200, dy = r.h * 3 / 200;
        if (dx < 1) dx = 1;
        if (dy < 1) dy = 1;
        r = rect_make(r.x + dx, r.y + dy, r.w - 2 * dx, r.h - 2 * dy);
    }
    i32 rad = r.h >= TK_BTN_LG_H ? TK_R_WINDOW : r.h <= TK_BTN_SM_H ? TK_R_CONTROL : TK_R_BUTTON;
    if (kind == UI_BTN_PILL_LIGHT) rad = r.h / 2;
    if (rad * 2 > r.h) rad = r.h / 2;
    if (fill) gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, bg);
    if (border && fill) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, rad, tk_hair(bg));
    if (hot && (kind == UI_BTN_PRIMARY || kind == UI_BTN_DANGER || kind == UI_BTN_PILL_LIGHT))
        gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, rad, WHITE, 20);       /* brightness 1.08 */
    label_centered(r, label, st == UI_DISABLED ? g_theme->tx3 : fg, FONT_W_BOLD);
    if (st == UI_FOCUSED) ui_focus_ring(r, rad);
}

void ui_icon_button(rect_t r, ui_glyph_t g, ui_state_t st, bool active) {
    u32 fg = g_theme->dim;
    if (active) {
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->ac_soft);
        fg = g_theme->ac_tx;
    } else if (st == UI_HOVER || st == UI_PRESSED) {
        gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_CONTROL,
                               g_theme->is_dark ? WHITE : g_theme->ink, g_theme->is_dark ? 15 : 14);
        fg = g_theme->ink;
    }
    i32 s = r.h < 26 ? r.h - 10 : 16;
    if (s < 10) s = 10;
    ui_glyph(g, r.x + (r.w - s) / 2, r.y + (r.h - s) / 2, s, st == UI_DISABLED ? g_theme->tx3 : fg);
}

/* Switch: 38 x 22, a 16 px white knob, accent when on. */
void ui_toggle(i32 x, i32 y, bool on, ui_state_t st) {
    gfx_rect_rounded(x, y, UI_TOGGLE_W, UI_TOGGLE_H, UI_TOGGLE_H / 2, on ? g_theme->ac : g_theme->line2);
    if (st == UI_HOVER) gfx_rect_rounded_blend(x, y, UI_TOGGLE_W, UI_TOGGLE_H, UI_TOGGLE_H / 2, WHITE, 16);
    i32 kx = on ? x + UI_TOGGLE_W - 3 - 16 : x + 3;
    gfx_circle_fill(kx + 8, y + UI_TOGGLE_H / 2, 8, WHITE);
}

void ui_slider(rect_t r, u32 value_pct, ui_state_t st) {
    (void)st;
    if (value_pct > 100) value_pct = 100;
    i32 ty = r.y + r.h / 2 - 2;
    gfx_rect_rounded(r.x, ty, r.w, 5, 2, g_theme->line2);
    i32 fw = r.w * (i32)value_pct / 100;
    if (fw > 2) gfx_rect_rounded(r.x, ty, fw, 5, 2, g_theme->ac);
    gfx_circle_fill(r.x + fw, r.y + r.h / 2, 8, g_theme->ac);
    gfx_circle_fill(r.x + fw, r.y + r.h / 2, 5, WHITE);
}

/* Chip: 28 px, 14 radius. Selected chips take the accent tint. */
void ui_chip(rect_t r, const char *label, ui_icon_t icon, bool selected, ui_state_t st) {
    u32 bg = selected ? g_theme->ac_soft : (st == UI_HOVER ? g_theme->hover2 : g_theme->card);
    u32 fg = selected ? g_theme->ac_tx : g_theme->dim;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, r.h / 2, bg);
    if (!selected) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, r.h / 2, tk_hair(bg));
    i32 tx = r.x + (r.w - gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD)) / 2;   /* centred when there is no icon */
    if (tx < r.x + 10) tx = r.x + 10;
    if (icon < UI_ICON_COUNT) { i32 s = r.h - 10; ui_app_icon(icon, r.x + 6, r.y + 5, s); tx = r.x + 6 + s + 6; }
    gfx_str_role(tx, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), label, fg, FONT_ROLE_UI, 1, FONT_W_BOLD);
}

/* Field: --field fill, stronger hairline; focus = accent border + 3 px soft ring. */
void ui_field_frame(rect_t r, i32 radius, bool focused) {
    if (focused) {
        u32 soft = tk_soft(g_theme->surface);
        for (i32 k = 3; k >= 1; k--)
            gfx_rect_rounded_outline(r.x - k, r.y - k, r.w + 2 * k, r.h + 2 * k, radius + k, soft);
    }
    gfx_rect_rounded(r.x, r.y, r.w, r.h, radius, g_theme->field);
    gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, radius, focused ? g_theme->ac : tk_hair2(g_theme->field));
}

void ui_input(rect_t r, const textinput_t *t, const char *placeholder, ui_glyph_t icon, bool focused) {
    i32 rad = r.h >= 50 ? TK_R_FIND : TK_R_BUTTON;
    u32 slot = r.h >= 50 ? 3u : 1u;
    ui_field_frame(r, rad, focused);
    i32 pad = r.h >= 50 ? 16 : 12, tx = r.x + pad;
    if (icon != UI_GLYPH_NONE) {
        i32 gs = r.h >= 50 ? 20 : 16;
        ui_glyph(icon, r.x + pad, r.y + (r.h - gs) / 2, gs, g_theme->dim);
        tx += gs + (r.h >= 50 ? 12 : 8);
    }
    i32 ty = gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, slot, FONT_W_REGULAR);
    i32 maxw = r.x + r.w - pad - tx;
    if (t && t->len) gfx_str_role_fit(tx, ty, maxw, t->buf, g_theme->ink, FONT_ROLE_UI, slot, FONT_W_REGULAR);
    else if (placeholder) gfx_str_role_fit(tx, ty, maxw, placeholder, g_theme->tx3, FONT_ROLE_UI, slot, FONT_W_REGULAR);
}

/* Meter: 5 px, 3 radius. */
void ui_progress(rect_t r, u32 pct, u32 color) {
    if (pct > 100) pct = 100;
    i32 rad = r.h / 2 < 3 ? r.h / 2 : 3;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, rad, g_theme->line);
    i32 fw = r.w * (i32)pct / 100;
    if (fw >= r.h) gfx_rect_rounded(r.x, r.y, fw, r.h, rad, color);
    else if (fw > 0) gfx_rect(r.x, r.y, fw, r.h, color);
}

i32 ui_kbd(i32 x, i32 y, const char *label) {
    i32 w = gfx_str_role_width(label, FONT_ROLE_MONO, 0, FONT_W_REGULAR) + 12;
    gfx_rect_rounded(x, y, w, 20, TK_R_TINY, g_theme->card);
    gfx_rect_rounded_outline(x, y, w, 20, TK_R_TINY, tk_hair(g_theme->card));
    gfx_str_role(x + 6, gfx_role_label_y(y, 20, FONT_ROLE_MONO, 0, FONT_W_REGULAR), label,
                 g_theme->dim, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
    return w;
}

/* A menu / sidebar row: 34 px, 8 radius, optional leading glyph. `under` is the
 * surface it sits on, so hover and selection tint that surface. */
void ui_row(rect_t r, ui_glyph_t g, const char *label, bool hover, bool on, u32 under) {
    u32 fg = g_theme->dim;
    font_weight_t w = FONT_W_REGULAR;
    if (on)         { gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_soft(under)); fg = g_theme->ink; w = FONT_W_BOLD; }
    else if (hover) { gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(under)); fg = g_theme->ink; }
    i32 tx = r.x + 10;
    if (g != UI_GLYPH_NONE) { ui_glyph(g, tx, r.y + (r.h - 16) / 2, 16, on ? g_theme->ac_tx : fg); tx += 16 + 10; }
    if (label)
        gfx_str_role_fit(tx, gfx_role_label_y(r.y, r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), r.x + r.w - 10 - tx, label,
                         fg, FONT_ROLE_UI, 1, w);
}

/* Segmented control: n equal buttons in a 3 px padded --card track. */
void ui_seg(rect_t r, const char *const *labels, u32 n, u32 sel, const mouse_t *m) {
    if (!n) return;
    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_BUTTON, g_theme->card);
    i32 bw = (r.w - 6 - (i32)(n - 1) * 2) / (i32)n;
    for (u32 i = 0; i < n; i++) {
        rect_t b = rect_make(r.x + 3 + (i32)i * (bw + 2), r.y + 3, bw, r.h - 6);
        bool hov = m && rect_contains(b, m->x, m->y);
        if (i == sel) {
            gfx_rect_rounded(b.x, b.y, b.w, b.h, TK_R(7), g_theme->surface);
            gfx_rect_rounded_outline(b.x, b.y, b.w, b.h, TK_R(7), tk_hair(g_theme->surface));
        }
        label_centered(b, labels[i], (i == sel || hov) ? g_theme->ink : g_theme->dim, FONT_W_BOLD);
    }
}
i32 ui_seg_hit(rect_t r, u32 n, i32 mx, i32 my) {
    if (!n || !rect_contains(r, mx, my)) return -1;
    i32 bw = (r.w - 6 - (i32)(n - 1) * 2) / (i32)n;
    i32 i = (mx - r.x - 3) / (bw + 2);
    return i < 0 ? 0 : i >= (i32)n ? (i32)n - 1 : i;
}

/* Section label: 11 px bold caps in the quietest text colour. */
void ui_label(i32 x, i32 y, const char *s) {
    char up[64]; u32 i = 0;
    for (; s[i] && i < sizeof up - 1; i++) up[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
    up[i] = 0;
    gfx_str_role(x, y, up, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
}

void ui_dot(i32 cx, i32 cy, i32 r, u32 color) { gfx_circle_fill(cx, cy, r, color); }

/* The v10 traffic lights are gone; windows carry one capsule (window_chrome.h).
 * Start screens that still ask for them get nothing. */
void ui_traffic_lights(i32 x, i32 y, bool hover, bool focused) { (void)x; (void)y; (void)hover; (void)focused; }
i32  ui_traffic_hit(i32 x, i32 y, i32 mx, i32 my) { (void)x; (void)y; (void)mx; (void)my; return -1; }

/* The CareOS mark: a disc in the accent with the heart in the accent's ink. */
void ui_care_logo(i32 x, i32 y, i32 size) {
    i32 r = size / 2, cx = x + r, cy = y + r;
    gfx_circle_fill(cx, cy, r, g_theme->ac);
    /* The disc is centred on pixel (cx, cy), i.e. at cx + 0.5. The heart's ink
     * spans x 5..19 and y 6..20 of its 24-unit box, so its centre is (12, 13):
     * put that on the disc's centre (rounded), not the box's corner at
     * (size - hs) / 2, which left the heart a pixel left of centre. */
    i32 hs = size * 13 / 20;
    ui_glyph(UI_GLYPH_HEART, cx - hs / 2, cy - hs * 13 / 24, hs, g_theme->ac_ink);
}

/* App icons (NxIcon): the canvas's layered gradient tiles, baked by Chromium
 * (gui/nx_icons.c) and cached per (icon, size, day). The old flat raster is
 * the fallback if the baked data cannot be decoded. */
#include "nx_icons.h"
#define ICON_CACHE 64
typedef struct { u8 icon, size, mday; u32 *px; } icon_slot_t;

/* Today's weekday (0 = Sunday) and day of month, for the Calendar tile. */
static void icon_today(u32 *wday, u32 *mday) {
    rtc_time_t t; rtc_read(&t);
    i32 y = t.year, m = t.month, d = t.day;
    if (m < 1 || m > 12 || d < 1 || d > 31) { *wday = 7; *mday = 0; return; }
    static const i32 k[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    *wday = (u32)((y + y / 4 - y / 100 + y / 400 + k[m - 1] + d) % 7);
    *mday = (u32)t.day;
}
static icon_slot_t icon_cache[ICON_CACHE];
static u32 icon_victim;

static const u32 *icon_pixels(u32 icon, u32 size) {
    u32 wday = 7, mday = 0;
    if (icon == UI_ICON_CALENDAR) icon_today(&wday, &mday);
    for (u32 i = 0; i < ICON_CACHE; i++)
        if (icon_cache[i].px && icon_cache[i].icon == icon && icon_cache[i].size == size && icon_cache[i].mday == mday)
            return icon_cache[i].px;
    u32 slot = ICON_CACHE;
    for (u32 i = 0; i < ICON_CACHE; i++) if (!icon_cache[i].px) { slot = i; break; }
    if (slot == ICON_CACHE) {
        slot = icon_victim++ % ICON_CACHE;
        kfree(icon_cache[slot].px);
        icon_cache[slot].px = NULL;
    }
    u32 *px = (u32 *)kmalloc((size_t)size * size * 4u);
    if (!px) return NULL;
    if (!nx_icon_raster(icon, size, px, wday, mday) && !ui_icon_raster(icon, size, px)) { kfree(px); return NULL; }
    icon_cache[slot].icon = (u8)icon;
    icon_cache[slot].mday = (u8)mday;
    icon_cache[slot].size = (u8)size;
    icon_cache[slot].px = px;
    return px;
}

void ui_app_icon(ui_icon_t icon, i32 x, i32 y, i32 size) {
    if ((u32)icon >= UI_ICON_COUNT) icon = UI_ICON_CARE;
    if (size > UI_ICON_MAX_SIZE) size = UI_ICON_MAX_SIZE;
    if (size < 12) return;
    i32 real = size, h = size, rx = x, ry = y;
    gfx_zoom_box(&rx, &ry, &real, &h);                       /* enlarged: drawn at the size it will have */
    if (real > UI_ICON_MAX_SIZE) real = UI_ICON_MAX_SIZE;
    if (real < 12) real = 12;
    const u32 *px = icon_pixels((u32)icon, (u32)real);
    if (px) gfx_blend_argb_box(x, y, size, size, px, real, real);
}
ui_icon_t ui_icon_for_app(app_id_t app) { return (ui_icon_t)ui_icon_key_for_app((u32)app); }
