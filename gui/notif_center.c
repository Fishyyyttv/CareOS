/* CareOS -- gui/notif_center.c
 *
 * The Notification Center: a Shelf popover opened from the bell (gui/taskbar.c
 * owns the bell and the popover slot; this file draws and handles the inside).
 *
 *   header   "Notifications", Clear all
 *   switch   Do Not Disturb (banners and sounds off; everything still lands here)
 *   list     grouped by app, the app with the newest notification first, newest
 *            first inside each app (apps/notif_prefs.c: np_group); each card can
 *            be dismissed, each group cleared; unread ones carry an accent dot
 *   footer   Notification settings (per-app mute list)
 *
 * Opening marks nothing read; closing does (so the dots show what was new
 * while the Center was open). Wheel scrolls the list. */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "tokens.h"
#include "../apps/notif_prefs.h"
#include "../apps/settings_index.h"
#include "careshell.h"

void shell_launch(app_id_t app, const char *name);       /* gui/taskbar.c */
const char *shell_app_name(app_id_t app);

#define NC_W        384
#define NC_PAD      14
#define NC_HEAD_H   32
#define NC_DND_H    52
#define NC_GHD_H    26       /* group header */
#define NC_LH_T     17
#define NC_LH_B     16
#define NC_LH_F     15
#define NC_GAP      10
#define NC_FOOT_H   (1 + 10 + TK_BTN_SM_H)
#define NC_ITEMS    40
#define NC_HITS     128

enum { NH_NONE = 0, NH_CLEAR_ALL, NH_DND, NH_DISMISS, NH_GROUP_CLEAR, NH_SETTINGS, NH_CARD };
typedef struct { rect_t r; u8 kind; u32 arg; } nc_hit_t;

static nc_hit_t s_hits[NC_HITS];
static u32      s_nh;
static i32      s_scroll;
static bool     s_was_open;

static notify_item_t s_items[NC_ITEMS];
static u32           s_n;
static u32           s_order[NC_ITEMS], s_gstart[NC_ITEMS], s_ngroups, s_shown;

static void add_hit(rect_t r, u8 kind, u32 arg) {
    if (s_nh < NC_HITS) { s_hits[s_nh].r = r; s_hits[s_nh].kind = kind; s_hits[s_nh].arg = arg; s_nh++; }
}
static i32 tw(const char *s, u32 slot, font_weight_t w) { return gfx_str_role_width(s, FONT_ROLE_UI, slot, w); }
static void box_str(i32 x, i32 y, i32 h, i32 maxw, const char *s, u32 fg, u32 slot, font_weight_t w) {
    gfx_str_role_fit(x, gfx_role_label_y(y, h, FONT_ROLE_UI, slot, FONT_W_REGULAR), maxw, s, fg, FONT_ROLE_UI, slot, w);
}

/* At most two lines that fit w; the second is cut with "..." when drawn. */
static u32 wrap2(const char *s, i32 w, char out[2][96]) {
    out[0][0] = out[1][0] = 0;
    if (!s || !s[0]) return 0;
    u32 len = (u32)kstrlen(s), cut = 0, sp = 0;
    while (cut < len && cut < 95) {
        if (gfx_str_role_width_n(s, cut + 1, FONT_ROLE_UI, 1, FONT_W_REGULAR) > w) break;
        if (s[cut] == ' ') sp = cut;
        cut++;
    }
    if (cut >= len) { kstrncpy(out[0], s, 95); out[0][95] = 0; return 1; }
    if (sp > 0) cut = sp;
    kmemcpy(out[0], s, cut); out[0][cut] = 0;
    const char *rest = s + cut;
    while (*rest == ' ') rest++;
    kstrncpy(out[1], rest, 95); out[1][95] = 0;
    return out[1][0] ? 2 : 1;
}

static i32 text_w(void) { return NC_W - 2 * NC_PAD - 12 - 14 - 24 - 8; }   /* card text column */
static i32 card_h(const notify_item_t *it) {
    char b[2][96];
    u32 nb = wrap2(it->body, text_w(), b);
    return 10 + NC_LH_T + (nb ? 1 + (i32)nb * NC_LH_B : 0) + 3 + NC_LH_F + 10;
}

/* Snapshot of the store, grouped. */
static void collect(void) {
    s_n = notify_items(s_items, NC_ITEMS);
    np_key_t keys[NC_ITEMS];
    for (u32 i = 0; i < s_n; i++) { keys[i].app = s_items[i].app_name; keys[i].seq = s_items[i].seq; }
    s_ngroups = np_group(keys, s_n, s_order, s_gstart, NC_ITEMS, &s_shown);
}

static i32 list_content_h(void) {
    if (!s_shown) return 120;
    i32 h = 0;
    for (u32 g = 0; g < s_ngroups; g++) {
        u32 a = s_gstart[g], b = g + 1 < s_ngroups ? s_gstart[g + 1] : s_shown;
        if (g) h += NC_GAP;
        h += NC_GHD_H;
        for (u32 k = a; k < b; k++) h += card_h(&s_items[s_order[k]]) + 6;
    }
    return h;
}

typedef struct { rect_t panel, list; i32 content_h; } nc_layout_t;

static void layout(rect_t bell, i32 rise, nc_layout_t *L) {
    collect();
    L->content_h = list_content_h();
    i32 fixed = NC_PAD + NC_HEAD_H + 8 + NC_DND_H + 12 + 1 + 12 + 12 + NC_FOOT_H + NC_PAD;
    i32 maxh = shelf_pop_room() - 16;
    i32 lh = L->content_h;
    if (fixed + lh > maxh) lh = maxh - fixed;
    if (lh < 80) lh = 80;
    i32 h = fixed + lh;
    i32 x = bell.x + bell.w - NC_W;
    if (x + NC_W > (i32)SCREEN_W - 8) x = (i32)SCREEN_W - 8 - NC_W;
    if (x < 8) x = 8;
    i32 y = shelf_pop_y(h, rise);
    L->panel = rect_make(x, y, NC_W, h);
    L->list = rect_make(x + NC_PAD, y + NC_PAD + NC_HEAD_H + 8 + NC_DND_H + 12 + 1 + 12, NC_W - 2 * NC_PAD, lh);
    i32 maxs = L->content_h - lh;
    if (maxs < 0) maxs = 0;
    if (s_scroll > maxs) s_scroll = maxs;
    if (s_scroll < 0) s_scroll = 0;
}

rect_t notif_center_rect(rect_t bell, i32 rise) {
    nc_layout_t L; layout(bell, rise, &L);
    return L.panel;
}

static void close_x(rect_t r, u32 under, i32 mx, i32 my) {
    bool h = rect_contains(r, mx, my);
    if (h) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, tk_hover(under));
    ui_glyph(UI_GLYPH_CLOSE, r.x + (r.w - 12) / 2, r.y + (r.h - 12) / 2, 12, h ? g_theme->ink : g_theme->dim);
}

void notif_center_draw(rect_t bell, i32 rise, i32 mx, i32 my) {
    nc_layout_t L; layout(bell, rise, &L);
    s_nh = 0;
    s_was_open = true;
    rect_t P = L.panel;
    u32 pop = g_theme->pop;
    i32 ix = P.x + NC_PAD, inner = NC_W - 2 * NC_PAD, y = P.y + NC_PAD;
    ui_pop(P);
    add_hit(P, NH_NONE, 0);

    /* Header: title, unread count, Clear all. */
    gfx_str_role(ix + 2, gfx_role_label_y(y, NC_HEAD_H, FONT_ROLE_UI, 3, FONT_W_BOLD), "Notifications", g_theme->ink, FONT_ROLE_UI, 3, FONT_W_BOLD);
    u32 unread = notify_unread_count();
    if (unread) {
        char c[16]; ksprintf(c, "%u new", unread);
        i32 tx = ix + 2 + tw("Notifications", 3, FONT_W_BOLD) + 10;
        i32 cw = tw(c, 0, FONT_W_BOLD) + 16;
        rect_t chip = rect_make(tx, y + (NC_HEAD_H - 20) / 2, cw, 20);
        gfx_rect_rounded(chip.x, chip.y, chip.w, chip.h, TK_R(10), tk_soft(pop));
        box_str(chip.x + 8, chip.y, chip.h, cw - 8, c, g_theme->ac_tx, 0, FONT_W_BOLD);
    }
    if (s_n) {
        i32 bw = tw("Clear all", 1, FONT_W_BOLD) + 20;
        rect_t cb = rect_make(ix + inner - bw, y + (NC_HEAD_H - TK_BTN_SM_H) / 2, bw, TK_BTN_SM_H);
        ui_button(cb, "Clear all", UI_BTN_GHOST, rect_contains(cb, mx, my) ? UI_HOVER : UI_NORMAL);
        add_hit(cb, NH_CLEAR_ALL, 0);
    }
    y += NC_HEAD_H + 8;

    /* Do Not Disturb. */
    {
        rect_t r = rect_make(ix, y, inner, NC_DND_H);
        bool on = notify_dnd();
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, on ? tk_soft(pop) : g_theme->card);
        gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R_WINDOW, on ? tk_line(pop) : tk_hair(pop));
        ui_glyph(UI_GLYPH_MOON, r.x + 12, r.y + (r.h - 18) / 2, 18, on ? g_theme->ac_tx : g_theme->ink);
        i32 tx = r.x + 12 + 18 + 12, twid = r.w - (tx - r.x) - UI_TOGGLE_W - 24;
        box_str(tx, r.y + 8, NC_LH_T, twid, "Do Not Disturb", g_theme->ink, 1, FONT_W_BOLD);
        box_str(tx, r.y + 8 + NC_LH_T + 2, NC_LH_F, twid,
                on ? "On: no banners or sounds, all kept here" : "Off: banners and sounds as they arrive",
                ui_mix(on ? tk_soft(pop) : g_theme->card, g_theme->ink, 190), 0, FONT_W_REGULAR);
        ui_toggle(r.x + r.w - 12 - UI_TOGGLE_W, r.y + (r.h - UI_TOGGLE_H) / 2, on, UI_NORMAL);
        add_hit(r, NH_DND, 0);
    }
    y += NC_DND_H + 12;
    gfx_hline(ix, y, inner, tk_hair(pop));

    /* The list, clipped and scrolled. */
    rect_t lr = L.list;
    if (!s_shown) {
        i32 cy = lr.y + (lr.h - 90) / 2;
        ui_glyph(UI_GLYPH_BELL, ix + (inner - 28) / 2, cy, 28, g_theme->tx3);
        const char *t = "You're all caught up";
        box_str(ix + (inner - tw(t, 2, FONT_W_BOLD)) / 2, cy + 38, 20, inner, t, g_theme->ink, 2, FONT_W_BOLD);
        const char *s = notify_dnd() ? "Do Not Disturb is on. New notifications wait here quietly."
                                     : "New notifications from your apps show up here.";
        i32 sw = tw(s, 1, FONT_W_REGULAR);
        if (sw > inner) sw = inner;
        box_str(ix + (inner - sw) / 2, cy + 38 + 24, 18, inner, s, g_theme->dim, 1, FONT_W_REGULAR);
    } else {
        gfx_set_clip(lr.x - 2, lr.y, lr.w + 4, lr.h);
        i32 cy = lr.y - s_scroll;
        for (u32 g = 0; g < s_ngroups; g++) {
            u32 a = s_gstart[g], b = g + 1 < s_ngroups ? s_gstart[g + 1] : s_shown;
            const notify_item_t *first = &s_items[s_order[a]];
            if (g) cy += NC_GAP;
            /* Group header: 16 px app icon, the app's name, "3 notifications", clear-group x. */
            if (cy + NC_GHD_H > lr.y && cy < lr.y + lr.h) {
                ui_app_icon(ui_icon_for_app(first->app), ix + 4, cy + (NC_GHD_H - 16) / 2, 16);
                char cnt[24]; cnt[0] = 0;
                if (b - a > 1) ksprintf(cnt, "%u", b - a);
                i32 cw = cnt[0] ? tw(cnt, 0, FONT_W_REGULAR) : 0;
                box_str(ix + 4 + 16 + 8, cy, NC_GHD_H, inner - 70 - cw, first->app_name, g_theme->dim, 0, FONT_W_BOLD);
                if (cnt[0]) box_str(ix + 4 + 16 + 8 + tw(first->app_name, 0, FONT_W_BOLD) + 8, cy, NC_GHD_H, cw + 2, cnt, g_theme->tx3, 0, FONT_W_REGULAR);
                rect_t gx = rect_make(ix + inner - 24 - 2, cy + (NC_GHD_H - 24) / 2, 24, 24);
                close_x(gx, pop, mx, my);
                if (gx.y >= lr.y && gx.y + gx.h <= lr.y + lr.h) add_hit(gx, NH_GROUP_CLEAR, a);
            }
            cy += NC_GHD_H;
            for (u32 k = a; k < b; k++) {
                const notify_item_t *it = &s_items[s_order[k]];
                i32 h = card_h(it);
                rect_t r = rect_make(ix, cy, inner, h);
                if (r.y + r.h > lr.y && r.y < lr.y + lr.h) {
                    bool hv = rect_contains(r, mx, my) && rect_contains(lr, mx, my);
                    gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_WINDOW, hv ? g_theme->hover2 : g_theme->card);
                    if (it->unread) ui_dot(r.x + 7, r.y + 10 + NC_LH_T / 2, 3, g_theme->ac);
                    i32 tx = r.x + 14, twid = text_w(), ty = r.y + 10;
                    box_str(tx, ty, NC_LH_T, twid, it->title[0] ? it->title : it->app_name, g_theme->ink, 1, FONT_W_BOLD);
                    ty += NC_LH_T;
                    char bl[2][96];
                    u32 nb = wrap2(it->body, twid, bl);
                    if (nb) { ty += 1; for (u32 j = 0; j < nb; j++) { box_str(tx, ty, NC_LH_B, twid, bl[j], g_theme->dim, 1, FONT_W_REGULAR); ty += NC_LH_B; } }
                    ty += 3;
                    char foot[48];
                    if (it->held && it->flow != g_current_desktop && it->flow < wm_desktop_count())
                        ksprintf(foot, "Held for %s", wm_desktop_name(it->flow));
                    else if (it->held) kstrcpy(foot, "Later");
                    else {
                        char w0[16]; kstrncpy(w0, it->when, 15); w0[15] = 0;
                        if (w0[0] >= 'a' && w0[0] <= 'z') w0[0] = (char)(w0[0] - 32);
                        ksprintf(foot, "%s  -  %s", w0, it->clock);
                    }
                    box_str(tx, ty, NC_LH_F, twid, foot, g_theme->tx3, 0, FONT_W_REGULAR);
                    rect_t xr = rect_make(r.x + r.w - 12 - 24 + 4, r.y + 8, 24, 24);
                    close_x(xr, hv ? g_theme->hover2 : g_theme->card, mx, my);
                    if (xr.y >= lr.y && xr.y + xr.h <= lr.y + lr.h) add_hit(xr, NH_DISMISS, it->id);
                }
                cy += h + 6;
            }
        }
        gfx_clear_clip();
        /* A fade line when more is below or above. */
        if (s_scroll > 0) gfx_hline(lr.x, lr.y, lr.w, tk_hair(pop));
        if (s_scroll < L.content_h - lr.h) gfx_hline(lr.x, lr.y + lr.h - 1, lr.w, tk_hair(pop));
    }

    /* Footer: settings. */
    i32 fy = P.y + P.h - NC_PAD - NC_FOOT_H;
    gfx_hline(ix, fy, inner, tk_hair(pop));
    {
        const char *lbl = "Notification settings";
        i32 bw = tw(lbl, 1, FONT_W_BOLD) + 20 + 22;
        rect_t sb = rect_make(ix, fy + 1 + 10, bw, TK_BTN_SM_H);
        bool hv = rect_contains(sb, mx, my);
        if (hv) gfx_rect_rounded(sb.x, sb.y, sb.w, sb.h, TK_R_CONTROL, tk_hover(pop));
        ui_glyph(UI_GLYPH_SLIDERS, sb.x + 10, sb.y + (sb.h - 14) / 2, 14, g_theme->dim);
        box_str(sb.x + 10 + 14 + 8, sb.y, sb.h, bw, lbl, g_theme->ink2, 1, FONT_W_BOLD);
        add_hit(sb, NH_SETTINGS, 0);
        if (s_n > s_shown) {
            char more[32]; ksprintf(more, "%u more not shown", s_n - s_shown);
            box_str(ix + inner - tw(more, 0, FONT_W_REGULAR), sb.y, sb.h, inner / 2, more, g_theme->tx3, 0, FONT_W_REGULAR);
        }
    }
}

static void open_settings(u32 a, u32 b) {
    (void)a; (void)b;
    shell_launch(APP_SETTINGS, shell_app_name(APP_SETTINGS));
    window_t *w = wm_find_app(APP_SETTINGS);
    if (w) { w->settings_tab = SET_NOTIFY; w->scroll = 0; w->input_buf[0] = 0; w->input_len = 0; }
}
/* 0: not ours, 1: handled, 2: handled, close the popover. */
int notif_center_mouse(rect_t bell, i32 rise, mouse_t *m) {
    nc_layout_t L; layout(bell, rise, &L);
    if (!rect_contains(L.panel, m->x, m->y)) return 0;
    if (m->scroll_delta && rect_contains(L.list, m->x, m->y)) {
        s_scroll -= m->scroll_delta * 40;                /* positive delta = wheel up (as in Settings) */
        layout(bell, rise, &L);                          /* clamps */
        return 1;
    }
    if (!m->left_clicked) return 1;
    for (i32 i = (i32)s_nh - 1; i >= 0; i--) {           /* topmost first */
        if (!rect_contains(s_hits[i].r, m->x, m->y)) continue;
        switch (s_hits[i].kind) {
        case NH_CLEAR_ALL: notify_clear_all(); s_scroll = 0; return 1;
        case NH_DND:       { bool on = !notify_dnd(); notify_set_dnd(on); settings_set_dnd(on); } return 1;
        case NH_DISMISS:   notify_dismiss(s_hits[i].arg); return 1;
        case NH_GROUP_CLEAR: {
            u32 a = s_hits[i].arg, g = 0;
            while (g + 1 < s_ngroups && s_gstart[g + 1] <= a) g++;
            u32 b = g + 1 < s_ngroups ? s_gstart[g + 1] : s_shown;
            u32 ids[NC_ITEMS], n = 0;
            for (u32 k = a; k < b; k++) ids[n++] = s_items[s_order[k]].id;
            for (u32 k = 0; k < n; k++) notify_dismiss(ids[k]);
            return 1;
        }
        case NH_SETTINGS: {
            careshell_post(open_settings, 0, 0);
            return 2;
        }
        default: return 1;
        }
    }
    return 1;
}

/* Every frame from the Shelf: when the Center closes, what it showed is read. */
void notif_center_frame(bool open) {
    notify_center_set_visible(open);                     /* no banners over the list itself */
    if (!open && s_was_open) { notify_mark_all_read(); s_was_open = false; s_scroll = 0; }
}
