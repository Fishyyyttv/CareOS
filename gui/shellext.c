/* CareOS gui/shellext.c -- glue for the notify/screenshot/mixer work.
 *
 *  - hotkeys:  Ctrl+Alt+X full screenshot, +R region, +E window, +V record on/off
 *  - Sound popover (mixer UI): master volume + mute, per-app volume + mute
 *  - one small set of hooks that gui_run calls (see shellext.h)
 *
 * The popover is built on include/mixer.h; it works with the stub core today and
 * with a real audio backend once one registers. */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "mixer.h"
#include "shellext.h"
#include "audio_mixer.h"
#include "keychord.h"

/* ---- Sound popover ------------------------------------------------------------------ */
#define POP_W      360
#define POP_PAD    18
#define ROW_H      52
#define SLIDER_X   (POP_PAD + 46)

static bool s_mix_open = false;
static i32  s_mix_anchor = 0;
static int  s_drag = -1;                 /* -1 none, -2 master, >=0 stream id */

typedef struct {
    rect_t panel;
    rect_t master_mute, master_slider;
    u32    nstreams;
    rect_t mute[MIXER_MAX_STREAMS], slider[MIXER_MAX_STREAMS];
    int    id[MIXER_MAX_STREAMS];
    rect_t test;
} mix_layout_t;

static void mix_layout(mix_layout_t *L) {
    u32 n = mixer_stream_count();
    if (n > MIXER_MAX_STREAMS) n = MIXER_MAX_STREAMS;
    L->nstreams = n;
    i32 hdr = 44, master = 64, apps_hdr = 30, foot = 54;
    i32 h = POP_PAD + hdr + master + apps_hdr + (i32)n * ROW_H + foot + POP_PAD;
    i32 sw = (i32)SCREEN_W;
    i32 x = s_mix_anchor + 40 - POP_W;
    if (x > sw - 24 - POP_W) x = sw - 24 - POP_W;
    if (x < 12) x = 12;
    L->panel = rect_make(x, TOPBAR_H + 8, POP_W, h);
    i32 y = L->panel.y + POP_PAD + hdr;
    L->master_mute = rect_make(L->panel.x + POP_PAD, y + 8, 40, 40);
    L->master_slider = rect_make(L->panel.x + SLIDER_X, y + 20, POP_W - SLIDER_X - POP_PAD - 44, 18);
    y += master + apps_hdr;
    for (u32 i = 0; i < n; i++) {
        mixer_stream_info_t si;
        mixer_stream_at(i, &si);
        L->id[i] = si.id;
        L->mute[i] = rect_make(L->panel.x + POP_PAD + 4, y + 18, 32, 32);
        L->slider[i] = rect_make(L->panel.x + SLIDER_X, y + 28, POP_W - SLIDER_X - POP_PAD - 44, 18);
        y += ROW_H;
    }
    L->test = rect_make(L->panel.x + POP_PAD, L->panel.y + h - POP_PAD - 36, 110, 36);
}

void mixer_ui_toggle(i32 anchor_x) { s_mix_open = !s_mix_open; s_mix_anchor = anchor_x; s_drag = -1; }
bool mixer_ui_open(void) { return s_mix_open; }

static int pct_at(rect_t s, i32 mx) {
    i32 v = ((mx - s.x) * 100) / (s.w > 0 ? s.w : 1);
    return v < 0 ? 0 : (v > 100 ? 100 : v);
}

static void round_btn(rect_t r, ui_glyph_t g, bool active, const mouse_t *m) {
    bool hover = m && rect_contains(r, m->x, m->y);
    u32 bg = active ? g_theme->care : (g_theme->is_dark ? theme_neutral(CD_PANEL_FIELD) : g_theme->raised2);
    u32 fg = active ? g_theme->on_care : g_theme->ink;
    gfx_circle_fill(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, bg);
    if (hover) gfx_circle_fill(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, ui_mix(bg, CD_WHITE, 30));
    i32 gs = r.w >= 40 ? 22 : 18;
    ui_glyph(g, r.x + (r.w - gs) / 2, r.y + (r.h - gs) / 2, gs, fg);
}

static void pct_label(rect_t slider, int pct, bool muted) {
    char b[8];
    ksprintf(b, "%d%%", pct);
    gfx_str_role(slider.x + slider.w + 12, gfx_role_label_y(slider.y, slider.h, FONT_ROLE_UI, 0, FONT_W_REGULAR),
                 b, muted ? g_theme->muted : g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_BOLD);
}

static void mixer_ui_draw(const mouse_t *m) {
    mix_layout_t L;
    mix_layout(&L);
    ui_glass(5, L.panel, UI_R_CC, g_theme->panel_tint, (u8)(g_theme->is_dark ? 219 : 224), 36,
             UI_GLASS_HAIRLINE | UI_GLASS_SHADOW_L);
    i32 x = L.panel.x + POP_PAD, y = L.panel.y + POP_PAD;
    gfx_str_role(x, y, "Sound", g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    gfx_str_role(x, y + gfx_role_line_h(FONT_ROLE_DISPLAY, 2) - 2, mixer_backend_name(),
                 g_theme->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);

    bool mm = mixer_master_muted();
    round_btn(L.master_mute, mm ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, mm, m);
    ui_slider(L.master_slider, (u32)(mm ? 0 : mixer_master_volume()),
              ui_state_for(L.master_slider, m, false, mm));
    pct_label(L.master_slider, mixer_master_volume(), mm);
    gfx_str_role(L.master_mute.x + 2, L.master_mute.y - 14, "Master", g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_BOLD);

    i32 ay = L.panel.y + POP_PAD + 44 + 64;
    gfx_str_role(x, ay + 4, "Apps", g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
    for (u32 i = 0; i < L.nstreams; i++) {
        mixer_stream_info_t si;
        if (!mixer_stream_get(L.id[i], &si)) continue;
        gfx_str_role_fit(L.slider[i].x, L.mute[i].y - 16, L.slider[i].w, si.name, g_theme->ink,
                         FONT_ROLE_UI, 0, FONT_W_BOLD);
        round_btn(L.mute[i], si.muted ? UI_GLYPH_MUTE : UI_GLYPH_SOUND, si.muted, m);
        ui_slider(L.slider[i], (u32)(si.muted ? 0 : si.volume), ui_state_for(L.slider[i], m, false, si.muted));
        pct_label(L.slider[i], si.volume, si.muted);
        if (si.level > 0) {                                   /* live meter, when a backend reports one */
            rect_t lv = rect_make(L.slider[i].x, L.slider[i].y + L.slider[i].h + 4, L.slider[i].w, 3);
            ui_progress(lv, (u32)si.level, g_theme->care);
        }
    }
    ui_button(L.test, "Test sound", UI_BTN_SECONDARY, ui_state_for(L.test, m, false, false));
    if (!mixer_has_backend()) {
        const char *s = "No audio driver yet: mute works, volumes apply once one loads";
        gfx_str_role_fit(L.test.x + L.test.w + 12, gfx_role_label_y(L.test.y, L.test.h, FONT_ROLE_UI, 0, FONT_W_REGULAR),
                         L.panel.x + L.panel.w - POP_PAD - (L.test.x + L.test.w + 12), s,
                         g_theme->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
}

static bool mixer_ui_mouse(mouse_t *m) {
    mix_layout_t L;
    mix_layout(&L);
    /* Slider drags continue while the button is held. */
    if (s_drag != -1) {
        if (!m->left) { s_drag = -1; return true; }
        if (s_drag == -2) { mixer_set_master_volume(pct_at(L.master_slider, m->x)); if (mixer_master_muted() && mixer_master_volume() > 0) mixer_set_master_muted(false); }
        else {
            for (u32 i = 0; i < L.nstreams; i++)
                if (L.id[i] == s_drag) mixer_stream_set_volume(s_drag, pct_at(L.slider[i], m->x));
        }
        return true;
    }
    if (!m->left_clicked) return rect_contains(L.panel, m->x, m->y) && m->left;
    if (!rect_contains(L.panel, m->x, m->y)) {
        if (m->y >= TOPBAR_H) s_mix_open = false;      /* click outside closes; the click still goes on */
        return false;
    }
    if (rect_contains(L.master_mute, m->x, m->y)) { mixer_set_master_muted(!mixer_master_muted()); return true; }
    rect_t ms = L.master_slider;
    ms.x -= 8; ms.w += 16; ms.y -= 10; ms.h += 20;
    if (rect_contains(ms, m->x, m->y)) {
        s_drag = -2;
        mixer_set_master_volume(pct_at(L.master_slider, m->x));
        if (mixer_master_muted() && mixer_master_volume() > 0) mixer_set_master_muted(false);
        return true;
    }
    for (u32 i = 0; i < L.nstreams; i++) {
        if (rect_contains(L.mute[i], m->x, m->y)) {
            mixer_stream_info_t si;
            if (mixer_stream_get(L.id[i], &si)) mixer_stream_set_muted(L.id[i], !si.muted);
            return true;
        }
        rect_t ss = L.slider[i];
        ss.x -= 8; ss.w += 16; ss.y -= 10; ss.h += 20;
        if (rect_contains(ss, m->x, m->y)) {
            s_drag = L.id[i];
            mixer_stream_set_volume(L.id[i], pct_at(L.slider[i], m->x));
            if (mixer_stream_gain_nomaster(L.id[i]) == 0) mixer_stream_set_muted(L.id[i], false);
            return true;
        }
    }
    if (rect_contains(L.test, m->x, m->y)) {
        int g = mixer_stream_gain(MIXER_SYSTEM_STREAM);
        if (g > 0) audio_sound(SND_NOTIFY);
        else notify_push_ex(APP_NONE, "Sound", "System sounds are muted.", NULL, NULL, NULL);
        return true;
    }
    return true;
}

/* ---- Hotkeys ------------------------------------------------------------------------- */
bool shell_ext_handle_key(char c) {
    if (c == 27) {
        if (screenshot_busy()) { screenshot_cancel(); return true; }
        if (s_mix_open) { s_mix_open = false; return true; }
        return false;
    }
    if (!(keyboard_ctrl_held() && keyboard_alt_held())) return false;
    switch (key_chord_letter(c)) {
    case 'x': screenshot_request(SHOT_FULL);   return true;
    case 'r': screenshot_request(SHOT_REGION); return true;
    case 'e': screenshot_request(SHOT_WINDOW); return true;
    case 'v': screenshot_record_toggle();      return true;
    default:  return false;
    }
}

bool shell_ext_handle_mouse(mouse_t *m) {
    if (!m) return false;
    if (screenshot_handle_mouse(m)) return true;
    if (s_mix_open) return mixer_ui_mouse(m);
    return false;
}

void shell_ext_draw(const mouse_t *m) {
    if (s_mix_open) mixer_ui_draw(m);
    screenshot_draw(m);
}

void shell_ext_post_frame(void) { screenshot_post_frame(); }

bool shell_ext_active(void) { return screenshot_active() || s_mix_open; }
