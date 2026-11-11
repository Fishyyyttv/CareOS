/* apps/app_timeline.c -- Activity Timeline.
 *
 * What you opened and edited, newest first, searchable, and entirely under the
 * user's control: recording is off until they turn it on, it can be paused,
 * kinds of activity and individual apps or folders can be excluded, history is
 * pruned to 1/7/30/90 days, and "Clear all" wipes it. Nothing leaves this
 * computer. The model is kernel/timeline_core.c (host-tested). */
#include "apps_common.h"
#include "ui.h"
#include "tokens.h"
#include "../gui/timeline.h"

#define THITS 80
enum { TV_ACTIVITY = 0, TV_PRIVACY };
enum {
    TA_NONE = 0, TA_TAB, TA_KIND, TA_SEARCH, TA_REC, TA_PAUSE, TA_PATHS, TA_MASK, TA_RETAIN,
    TA_EXCL_DEL, TA_EXCL_ADD, TA_EXCL_FIELD, TA_CLEAR, TA_CLEAR_YES, TA_CLEAR_NO, TA_EXCL_EVENT
};
typedef struct { rect_t r; u8 act; i32 arg; } thit_t;

typedef struct {
    u32  view, kind_filter;       /* kind_filter: 0 all, else 1 + tl_kind */
    char search[32]; u32 search_len;
    char excl[TL_EXCL_LEN]; u32 excl_len;
    u8   focus;                   /* 0 none, 1 search, 2 exclusion field */
    bool confirm_clear;
    thit_t hits[THITS]; u32 nhits;
} tstate_t;

static u32 g_idx[TL_MAX];

static tstate_t *tst(window_t *w) {
    if (!w->app_state) {
        tstate_t *s = (tstate_t *)kmalloc(sizeof(tstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        w->app_state = s;
    }
    return (tstate_t *)w->app_state;
}
static void thit(tstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < THITS) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 tlh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

static const char *kind_name(u32 k) { return k == TL_APP ? "Apps" : k == TL_FILE ? "Files" : "System"; }

static i32 s_mx, s_my;                            /* the pointer, read once per draw */

/* A button; tabs and filters are chips that show which one is chosen. */
static void pill_btn(tstate_t *s, rect_t r, const char *label, bool primary, u8 act, i32 arg) {
    ui_state_t st = rect_contains(r, s_mx, s_my) ? UI_HOVER : UI_NORMAL;
    if (act == TA_KIND || act == TA_TAB) ui_chip(r, label, UI_ICON_COUNT, primary, st);
    else ui_button(r, label, primary ? UI_BTN_PRIMARY : UI_BTN_SECONDARY, st);
    thit(s, r, act, arg);
}

static i32 btn_w(const char *label) { return gfx_str_role_width(label, FONT_ROLE_UI, 1, FONT_W_BOLD) + 28; }

/* One setting: a card with a title, a line under it and the switch. The
 * retention row cycles a value, so it shows "Change" in place of a switch. */
static void toggle(tstate_t *s, i32 x, i32 y, i32 w, const char *title, const char *sub, bool on, u8 act, i32 arg) {
    i32 h = 58;
    ui_card(rect_make(x, y, w, h));
    i32 th = tlh(1) + tlh(0) + 2;
    gfx_str_role_fit(x + 14, y + (h - th) / 2, w - 100, title, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role_fit(x + 14, y + (h - th) / 2 + tlh(1) + 2, w - 100, sub, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    if (act == TA_RETAIN) {
        i32 cw = gfx_str_role_width("Change", FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role(x + w - 14 - cw, y + (h - tlh(1)) / 2, "Change", g_theme->ac_tx, FONT_ROLE_UI, 1, FONT_W_BOLD);
    } else ui_toggle(x + w - 14 - UI_TOGGLE_W, y + (h - UI_TOGGLE_H) / 2, on, UI_NORMAL);
    thit(s, rect_make(x, y, w, h), act, arg);
}

void app_timeline_init(window_t *w) { tstate_t *s = tst(w); (void)s; w->scroll = 0; }

static void field(tstate_t *s, rect_t r, const char *text, u32 len, const char *hint, bool focus, u8 act) {
    ui_field_frame(r, TK_R_BUTTON, focus);
    i32 ty = r.y + (r.h - tlh(1)) / 2;
    if (len) gfx_str_role_fit(r.x + 12, ty, r.w - 24, text, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    else gfx_str_role_fit(r.x + 12, ty, r.w - 24, hint, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    if (focus && ((timer_ms() / 500) & 1) == 0) {
        i32 cx = r.x + 12 + (len ? gfx_str_role_width(text, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0) + 1;
        if (cx < r.x + r.w - 8) gfx_rect(cx, ty + 1, 2, tlh(1) - 2, g_theme->ac);
    }
    thit(s, r, act, 0);
}

static void draw_activity(window_t *w, tstate_t *s, rect_t cr, i32 x, i32 y, i32 cw) {
    tl_t *t = timeline_get();
    const tl_cfg_t *c = &t->cfg;
    if (!c->recording) {
        i32 h = 204;
        ui_card(rect_make(x, y, cw, h));
        ui_glyph(UI_GLYPH_CLOCK, x + 20, y + 20, 26, g_theme->ac);
        gfx_str_role(x + 20, y + 58, "Activity is off", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role_wrap(x + 20, y + 58 + gfx_role_line_h(FONT_ROLE_DISPLAY, 1) + 6, cw - 40,
                          "When on, CareOS remembers which apps you open and which files you edit so you can find them again. "
                          "It stays on this computer, keeps only file names by default, and you choose what to exclude and how long it is kept.",
                          g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR, 3);
        pill_btn(s, rect_make(x + 20, y + h - 20 - TK_BTN_H, btn_w("Turn on Activity"), TK_BTN_H), "Turn on Activity", true, TA_REC, 1);
        pill_btn(s, rect_make(x + 20 + btn_w("Turn on Activity") + 8, y + h - 20 - TK_BTN_H, btn_w("Privacy settings"), TK_BTN_H), "Privacy settings", false, TA_CLEAR_NO, 0);
        thit(s, rect_make(x + 20 + btn_w("Turn on Activity") + 8, y + h - 20 - TK_BTN_H, btn_w("Privacy settings"), TK_BTN_H), TA_TAB, TV_PRIVACY);
        return;
    }
    /* search + kind chips */
    rect_t f = rect_make(x, y, cw > 520 ? 260 : cw, TK_FIELD_H);
    field(s, f, s->search, s->search_len, "Search activity", s->focus == 1, TA_SEARCH);
    i32 cx = f.x + f.w + 10;
    static const char *const CH[4] = { "All", "Apps", "Files", "System" };
    for (u32 i = 0; i < 4; i++) {
        i32 bw = btn_w(CH[i]);
        if (cx + bw > x + cw) break;
        pill_btn(s, rect_make(cx, y + (TK_FIELD_H - 28) / 2, bw, 28), CH[i], s->kind_filter == i, TA_KIND, (i32)i);
        cx += bw + 6;
    }
    y += TK_FIELD_H + 12;
    if (c->paused) {
        gfx_rect_rounded(x, y, cw, 34, TK_R_BUTTON, g_theme->card);
        ui_dot(x + 16, y + 17, 4, g_theme->warning);
        gfx_str_role_fit(x + 28, y + (34 - tlh(1)) / 2, cw - 42, "Recording is paused. Nothing new is being saved.", g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        y += 44;
    }
    u32 mask = s->kind_filter ? (1u << (s->kind_filter - 1)) : TL_MASK_ALL;
    u32 n = tl_search(t, s->search, mask, g_idx, TL_MAX);
    u32 now = timeline_now();
    i32 rowh = 48, avail = cr.y + cr.h - y - 8;
    u32 rows = avail > rowh ? (u32)(avail / rowh) : 1;
    if (w->scroll + rows > n) w->scroll = n > rows ? n - rows : 0;
    if (!n) {
        gfx_str_role_wrap(x + 2, y + 8, cw - 4, s->search_len || s->kind_filter ? "No activity matches." :
                          "Nothing recorded yet. Open an app or a file and it will show up here.",
                          g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR, 2);
        return;
    }
    gfx_set_clip(x, y, cw, cr.y + cr.h - y);
    for (u32 r = 0; r < rows && w->scroll + r < n; r++) {
        const tl_event_t *e = &t->ev[g_idx[w->scroll + r]];
        i32 ry = y + (i32)r * rowh, rh = rowh - 6;
        bool hot = s_mx >= x && s_mx < x + cw && s_my >= ry && s_my < ry + rh;
        gfx_rect_rounded(x, ry, cw, rh, TK_R_CONTROL, hot ? g_theme->hover2 : g_theme->card);
        char age[24]; tl_format_age(now, e->ts, age, sizeof age);
        i32 aw = gfx_str_role_width(age, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        ui_dot(x + 16, ry + rh / 2, 4, e->kind == TL_APP ? g_theme->ac : e->kind == TL_FILE ? g_theme->info : g_theme->tx3);
        gfx_str_role(x + 28, ry + (rh - tlh(0)) / 2, kind_name(e->kind), g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_BOLD);
        i32 tx = x + 86, tmax = cw - 86 - aw - 54;
        i32 th = tlh(1) + tlh(0);
        gfx_str_role_fit(tx, ry + (rh - th) / 2, tmax, e->text[0] ? e->text : e->app, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(tx, ry + (rh - th) / 2 + tlh(1), tmax, e->app, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(x + cw - 44 - aw, ry + (rh - tlh(0)) / 2, age, g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        rect_t xb = rect_make(x + cw - 36, ry + (rh - 24) / 2, 24, 24);
        ui_glyph(UI_GLYPH_CLOSE, xb.x + 4, xb.y + 4, 16, rect_contains(xb, s_mx, s_my) ? g_theme->ink : g_theme->tx3);
        thit(s, xb, TA_EXCL_EVENT, (i32)g_idx[w->scroll + r]);   /* x: exclude this app from now on */
    }
    gfx_clear_clip();
}

static void draw_privacy(tstate_t *s, i32 x, i32 y, i32 cw) {
    tl_t *t = timeline_get();
    tl_cfg_t *c = &t->cfg;
    bool two = cw >= 700;
    i32 colw = two ? (cw - 14) / 2 : cw;
    i32 yl = y;
    toggle(s, x, yl, colw, "Record activity", "Off by default. Stays on this computer.", c->recording, TA_REC, c->recording ? 0 : 1); yl += 64;
    toggle(s, x, yl, colw, "Pause for now", "Keep settings, stop saving new activity.", c->paused, TA_PAUSE, 0); yl += 64;
    toggle(s, x, yl, colw, "Keep full file paths", "Off: only the file name is saved, not the folder.", c->log_paths, TA_PATHS, 0); yl += 64;
    char rl[48]; ksprintf(rl, "Keep history for %u day%s", (unsigned)c->retention_days, c->retention_days == 1 ? "" : "s");
    toggle(s, x, yl, colw, rl, "Steps through 1, 7, 30 and 90 days.", true, TA_RETAIN, 0); yl += 64 + 10;
    ui_label(x + 2, yl, "What to record"); yl += tlh(0) + 8;
    for (u32 k = 0; k < TL_KIND_COUNT; k++) {
        const char *sub = k == TL_APP ? "Apps you open" : k == TL_FILE ? "Files you open or save" : "System events";
        toggle(s, x, yl, colw, kind_name(k), sub, (c->kind_mask >> k) & 1u, TA_MASK, (i32)k); yl += 64;
    }
    i32 rx = two ? x + colw + 14 : x, ry = two ? y : yl + 8;
    ui_label(rx + 2, ry, "Never record these"); ry += tlh(0) + 8;
    gfx_str_role_wrap(rx + 2, ry, colw - 4, "An app name (Terminal) or a folder starting with / (/home/me/Private) is skipped, along with everything inside the folder.",
                      g_theme->tx3, FONT_ROLE_UI, 0, FONT_W_REGULAR, 2);
    ry += tlh(0) * 3 + 10;
    for (u32 i = 0; i < c->nexcl; i++) {
        gfx_rect_rounded(rx, ry, colw, 36, TK_R_CONTROL, g_theme->card);
        gfx_str_role_fit(rx + 12, ry + (36 - tlh(1)) / 2, colw - 60, c->excl[i], g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        rect_t xb = rect_make(rx + colw - 34, ry + 6, 24, 24);
        ui_glyph(UI_GLYPH_CLOSE, xb.x + 4, xb.y + 4, 16, rect_contains(xb, s_mx, s_my) ? g_theme->ink : g_theme->tx3);
        thit(s, xb, TA_EXCL_DEL, (i32)i);
        ry += 42;
    }
    i32 aw = btn_w("Add");
    field(s, rect_make(rx, ry, colw - aw - 8, TK_FIELD_H), s->excl, s->excl_len, c->nexcl >= TL_EXCL_MAX ? "List is full" : "App or /folder", s->focus == 2, TA_EXCL_FIELD);
    pill_btn(s, rect_make(rx + colw - aw, ry, aw, TK_BTN_H), "Add", true, TA_EXCL_ADD, 0);
    ry += TK_FIELD_H + 16;
    char st[64]; ksprintf(st, "%u event%s stored", (unsigned)t->count, t->count == 1 ? "" : "s");
    gfx_str_role(rx + 2, ry, st, g_theme->tx3, FONT_ROLE_UI, 1, FONT_W_REGULAR); ry += tlh(1) + 8;
    if (!s->confirm_clear) pill_btn(s, rect_make(rx, ry, btn_w("Clear all activity"), TK_BTN_H), "Clear all activity", false, TA_CLEAR, 0);
    else {
        gfx_str_role(rx + 2, ry, "Delete everything recorded?", g_theme->error, FONT_ROLE_UI, 1, FONT_W_BOLD); ry += tlh(1) + 6;
        pill_btn(s, rect_make(rx, ry, btn_w("Yes, delete"), TK_BTN_H), "Yes, delete", true, TA_CLEAR_YES, 0);
        pill_btn(s, rect_make(rx + btn_w("Yes, delete") + 8, ry, btn_w("Keep it"), TK_BTN_H), "Keep it", false, TA_CLEAR_NO, 0);
    }
}

void app_timeline_draw(window_t *w) {
    rect_t cr = wm_client_rect(w);
    tstate_t *s = tst(w);
    gfx_rect(cr.x, cr.y, cr.w, cr.h, g_theme->window_body);
    if (!s) return;
    s->nhits = 0;
    wm_pointer(&s_mx, &s_my);
    i32 x = cr.x + 22, cw = cr.w - 44, y = cr.y + 18;
    i32 dlh = gfx_role_line_h(FONT_ROLE_DISPLAY, 1);
    gfx_str_role(x, y, "Activity", g_theme->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    const tl_cfg_t *c = &timeline_get()->cfg;
    const char *st = !c->recording ? "Off" : c->paused ? "Paused" : "Recording";
    i32 sw = gfx_str_role_width(st, FONT_ROLE_UI, 0, FONT_W_BOLD) + 32;
    i32 tabw = btn_w("Timeline") + btn_w("Privacy") + 6;
    i32 tx = x + cw - tabw, ty = y + (dlh - 28) / 2;
    pill_btn(s, rect_make(tx, ty, btn_w("Timeline"), 28), "Timeline", s->view == TV_ACTIVITY, TA_TAB, TV_ACTIVITY);
    pill_btn(s, rect_make(tx + btn_w("Timeline") + 6, ty, btn_w("Privacy"), 28), "Privacy", s->view == TV_PRIVACY, TA_TAB, TV_PRIVACY);
    i32 dx = x + gfx_str_role_width("Activity", FONT_ROLE_DISPLAY, 1, FONT_W_BOLD) + 14;
    if (dx + sw < tx - 8) {                            /* state: a quiet pill with a status dot */
        i32 py = y + (dlh - 24) / 2;
        gfx_rect_rounded(dx, py, sw, 24, 12, g_theme->card);
        ui_dot(dx + 12, py + 12, 3, !c->recording ? g_theme->tx3 : c->paused ? g_theme->warning : g_theme->success);
        gfx_str_role(dx + 21, py + (24 - tlh(0)) / 2, st, g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    y += dlh + 16;
    gfx_set_clip(cr.x, cr.y, cr.w, cr.h);
    if (s->view == TV_PRIVACY) draw_privacy(s, x, y, cw);
    else draw_activity(w, s, cr, x, y, cw);
    gfx_clear_clip();
}

static void push_char(tstate_t *s, char c) {
    char *buf = s->focus == 1 ? s->search : s->excl;
    u32 *len = s->focus == 1 ? &s->search_len : &s->excl_len;
    u32 cap = s->focus == 1 ? (u32)sizeof s->search : (u32)sizeof s->excl;
    if (c == '\b') { if (*len) buf[--*len] = '\0'; return; }
    if (c >= 32 && c < 127 && *len + 1 < cap) { buf[(*len)++] = c; buf[*len] = '\0'; }
}

static void add_excl(tstate_t *s) {
    tl_t *t = timeline_get();
    if (tl_add_exclusion(t, s->excl)) {
        s->excl_len = 0; s->excl[0] = '\0';
        /* what was already recorded for an excluded app goes too */
        for (u32 i = t->count; i-- > 0;) {
            if (tl_excluded(t, t->ev[i].app, t->ev[i].text[0] == '/' ? t->ev[i].text : "")) {
                for (u32 k = i + 1; k < t->count; k++) t->ev[k - 1] = t->ev[k];
                t->count--;
            }
        }
        timeline_mark_dirty(); timeline_save();
    } else notify_push("Activity", "Can't add that (empty, repeated or the list is full)", g_theme->warning);
}

void app_timeline_key(window_t *w, char c) {
    tstate_t *s = tst(w);
    if (!s) return;
    if (c == 0x1B) { s->focus = 0; return; }
    if (s->focus == 2 && (c == '\n' || c == 13)) { add_excl(s); return; }
    if (s->focus) { push_char(s, c); w->scroll = 0; return; }
    if (c == 0x06) { s->view = TV_ACTIVITY; s->focus = 1; }
}

void app_timeline_click(window_t *w, i32 x, i32 y) {
    tstate_t *s = tst(w);
    if (!s) return;
    tl_t *t = timeline_get();
    for (u32 i = s->nhits; i-- > 0;) {
        const thit_t *h = &s->hits[i];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act != TA_SEARCH && h->act != TA_EXCL_FIELD) s->focus = 0;
        if (h->act != TA_CLEAR && h->act != TA_CLEAR_YES) s->confirm_clear = false;
        switch (h->act) {
        case TA_TAB: s->view = (u32)h->arg; w->scroll = 0; break;
        case TA_KIND: s->kind_filter = (u32)h->arg; w->scroll = 0; break;
        case TA_SEARCH: s->focus = 1; break;
        case TA_EXCL_FIELD: s->focus = 2; break;
        case TA_REC:
            t->cfg.recording = h->arg ? true : false;
            if (h->arg) t->cfg.paused = false;
            carehub_setup_set(carehub_setup_flags() | 1u);
            timeline_mark_dirty(); timeline_save(); break;
        case TA_PAUSE: t->cfg.paused = !t->cfg.paused; timeline_mark_dirty(); timeline_save(); break;
        case TA_PATHS: t->cfg.log_paths = !t->cfg.log_paths; timeline_mark_dirty(); timeline_save(); break;
        case TA_MASK: t->cfg.kind_mask ^= 1u << h->arg; timeline_mark_dirty(); timeline_save(); break;
        case TA_RETAIN: tl_cycle_retention(t); tl_prune(t, timeline_now()); timeline_mark_dirty(); timeline_save(); break;
        case TA_EXCL_DEL: tl_remove_exclusion(t, (u32)h->arg); timeline_mark_dirty(); timeline_save(); break;
        case TA_EXCL_ADD: add_excl(s); break;
        case TA_EXCL_EVENT:
            if ((u32)h->arg < t->count) {
                kstrncpy(s->excl, t->ev[h->arg].app, TL_EXCL_LEN - 1); s->excl[TL_EXCL_LEN - 1] = '\0';
                s->excl_len = (u32)kstrlen(s->excl);
                add_excl(s);
                notify_push("Activity", "That app is now excluded and its history removed", g_theme->success);
            }
            break;
        case TA_CLEAR: s->confirm_clear = true; break;
        case TA_CLEAR_YES: tl_clear(t); s->confirm_clear = false; timeline_mark_dirty(); timeline_save(); w->scroll = 0; break;
        case TA_CLEAR_NO: s->confirm_clear = false; break;
        default: break;
        }
        return;
    }
    s->focus = 0;
}
