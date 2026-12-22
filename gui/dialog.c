/* CareOS gui/dialog.c -- standard modal dialogs: message box, confirm, input
 * prompt and a file open/save picker.
 *
 * Every dialog is a small blocking event loop drawn over a dimmed snapshot of
 * whatever was on screen (the same approach as the power menu), so it works from
 * the GUI task and from the syscall layer alike. Esc cancels, Enter accepts. */
#include "kernel.h"
#include "gui.h"
#include "ui.h"
#include "shellext.h"
#include "session/session.h"
void hang_pause(bool on);             /* gui/hang.c */
#include "a11y.h"
#include "dialog_int.h"
#include "pickfile.h"
#include "wl/wl_careos.h"

static u32 s_dialog_ms = 0;
u32 dialog_wait_ms_total(void) { return s_dialog_ms; }

void dlg_backdrop_begin(backdrop_t *b) {
    b->w = (i32)SCREEN_W; b->h = (i32)SCREEN_H;
    b->t0 = timer_ms();
    hang_pause(true);                     /* a dialog's own loop is not an app hanging */
    b->bg = (u32 *)kmalloc((size_t)b->w * (size_t)b->h * 4u);
    if (b->bg) {
        gfx_snapshot_rect(0, 0, b->w, b->h, b->bg);
        for (u32 i = 0, veil = theme_neutral(CD_VEIL); i < (u32)b->w * (u32)b->h; i++) b->bg[i] = ui_mix(b->bg[i], veil, 120);
    }
    keyboard_flush();
}
void dlg_backdrop_draw(const backdrop_t *b) {
    wl_win_keys(false);                    /* what is typed here is not for the program behind */
#ifdef CAREOS_QA_WL
    wl_win_qa();
#endif
    if (b->bg) gfx_blit_argb(0, 0, b->bg, b->w, b->h, 0, 0, b->w, b->h);
    else gfx_rect_blend(0, 0, b->w, b->h, theme_neutral(CD_VEIL), 120);
}
void dlg_backdrop_end(backdrop_t *b) {
    if (b->bg) kfree(b->bg);
    b->bg = NULL;
    s_dialog_ms += (u32)(timer_ms() - b->t0);
    hang_pause(false);
    keyboard_flush();
    wl_win_keys(false);
}

/* ---- Text helpers ---------------------------------------------------------------- */
#define MAX_LINES 8
/* Word-wrap `s` into lines no wider than w. Returns the line count. */
static u32 wrap(const char *s, i32 w, char lines[MAX_LINES][96]) {
    u32 nl = 0, len = (u32)kstrlen(s), pos = 0;
    while (pos < len && nl < MAX_LINES) {
        while (s[pos] == ' ') pos++;
        if (pos >= len) break;
        u32 cut = 0, last_sp = 0;
        bool nlfound = false;
        while (pos + cut < len && cut < 95) {
            if (s[pos + cut] == '\n') { nlfound = true; break; }
            if (gfx_str_role_width_n(s + pos, cut + 1, FONT_ROLE_UI, 2, FONT_W_REGULAR) > w) break;
            if (s[pos + cut] == ' ') last_sp = cut;
            cut++;
        }
        u32 take = cut;
        if (!nlfound && pos + cut < len && last_sp > 0) take = last_sp;
        kmemcpy(lines[nl], s + pos, take);
        lines[nl][take] = '\0';
        nl++;
        pos += take + (nlfound ? 1 : 0);
    }
    return nl;
}

void dlg_card(rect_t c) {
    gfx_shadow_soft_ex(c.x, c.y, c.w, c.h, 28, 60, 110, 30);
    ui_panel(c, TK_R(28), g_theme->is_dark ? theme_neutral(CD_PANEL) : g_theme->surface, UI_GLASS_HAIRLINE);
}


static rect_t button_rect(rect_t card, u32 from_right, const char *label) {
    i32 w = gfx_str_role_width(label, FONT_ROLE_UI, 2, FONT_W_BOLD) + 44;
    if (w < 96) w = 96;
    i32 x = card.x + card.w - PAD;
    /* callers lay out right-to-left: pass labels in order via dlg_buttons() */
    (void)from_right;
    return rect_make(x - w, card.y + card.h - PAD - BTN_H, w, BTN_H);
}

/* Right-aligned row of up to 3 buttons; labels[0] is leftmost. */
void dlg_buttons(rect_t card, const char *const *labels, u32 n, rect_t *out) {
    i32 x = card.x + card.w - PAD;
    for (u32 i = n; i-- > 0;) {
        rect_t r = button_rect(card, 0, labels[i]);
        r.x = x - r.w;
        out[i] = r;
        x = r.x - 10;
    }
}

static bool is_enter(char c) { return c == '\n' || c == 13; }

/* ---- Message / confirm ------------------------------------------------------------ */
static int simple_dialog(const char *title, const char *msg, const char *const *labels, u32 nbtn,
                         u32 primary, ui_glyph_t glyph) {
    if (!title) title = "CareOS";
    if (!msg) msg = "";
    char lines[MAX_LINES][96];
    i32 cw = 520;
    u32 nl = wrap(msg, cw - PAD * 2, lines);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, 2), lh = gfx_role_line_h(FONT_ROLE_UI, 2) + 4;
    i32 ch = PAD + th + 14 + (i32)nl * lh + 26 + BTN_H + PAD;
    rect_t card = rect_make(((i32)SCREEN_W - cw) / 2, ((i32)SCREEN_H - ch) / 2, cw, ch);
    rect_t br[3];
    dlg_buttons(card, labels, nbtn, br);

    backdrop_t bd;
    dlg_backdrop_begin(&bd);
    mouse_t m;
    kmemset(&m, 0, sizeof m);
    m.x = (i32)SCREEN_W / 2; m.y = (i32)SCREEN_H / 2;
    int result = 0;                       /* Esc = the first (cancel / No / OK) button */
    /* Keyboard: Tab / Shift+Tab move the focus ring between the buttons, Space
     * or Enter presses the focused one. Focus starts on the primary button,
     * so Enter keeps meaning "the main choice". */
    u32 focus = primary < nbtn ? primary : 0;
    bool ring = false;                    /* drawn once the keyboard is used */
    for (;;) {
        bool done = false;
        while (keyboard_haschar()) {
            char c = gui_read_key();
            if (c == 27) { result = 0; done = true; }
            else if (c == '\t') { focus = (u32)a11y_focus_step((i32)focus, nbtn, keyboard_shift_held()); ring = true; }
            else if ((u8)c == KEY_NAV_RIGHT || (u8)c == KEY_NAV_LEFT) {
                focus = (u32)a11y_focus_step((i32)focus, nbtn, (u8)c == KEY_NAV_LEFT); ring = true;
            }
            else if (is_enter(c) || c == ' ') { result = (int)focus; done = true; }
        }
        mouse_update(&m);
        if (m.left_clicked)
            for (u32 i = 0; i < nbtn; i++)
                if (rect_contains(br[i], m.x, m.y)) { result = (int)i; done = true; }
        if (done) break;

        dlg_backdrop_draw(&bd);
        dlg_card(card);
        i32 y = card.y + PAD;
        if (glyph != UI_GLYPH_NONE) ui_glyph(glyph, card.x + PAD, y + (th - 24) / 2, 24, g_theme->care);
        gfx_str_role(card.x + PAD + (glyph != UI_GLYPH_NONE ? 36 : 0), y, title, g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        y += th + 14;
        for (u32 i = 0; i < nl; i++, y += lh)
            gfx_str_role(card.x + PAD, y, lines[i], g_theme->ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        for (u32 i = 0; i < nbtn; i++)
            ui_button(br[i], labels[i], i == primary ? UI_BTN_PRIMARY : UI_BTN_SECONDARY,
                      ui_state_for(br[i], &m, false, false));
        if (ring && focus < nbtn) ui_focus_ring(br[focus], TK_R_BUTTON);
        session_frame_end(&m);
    }
    dlg_backdrop_end(&bd);
    return result;
}

void dialog_message(const char *title, const char *msg) {
    static const char *const L[1] = { "OK" };
    simple_dialog(title, msg, L, 1, 0, UI_GLYPH_BELL);
}

/* Three buttons, left to right a, b, c (a is what Esc picks). Returns 0, 1 or 2. */
int dialog_choice(const char *title, const char *msg, const char *a, const char *b, const char *c, u32 primary) {
    const char *L[3] = { a, b, c };
    return simple_dialog(title, msg, L, 3, primary > 2 ? 2 : primary, UI_GLYPH_NONE);
}

/* An app quit unexpectedly (gui/appguard.c): calm, with the warning glyph. */
int dialog_choice_warn(const char *title, const char *msg, const char *a, const char *b, u32 primary) {
    const char *L[2] = { a, b };
    return simple_dialog(title, msg, L, 2, primary > 1 ? 1 : primary, UI_GLYPH_WARN);
}

int dialog_confirm(const char *title, const char *msg, const char *yes, const char *no) {
    const char *L[2] = { no && no[0] ? no : "No", yes && yes[0] ? yes : "Yes" };
    /* labels[0] = leftmost = "No"; primary = Yes (index 1). */
    int r = simple_dialog(title, msg, L, 2, 1, UI_GLYPH_CHECK);
    return r == 1 ? DLG_YES : DLG_NO;
}

/* ---- Input prompt ------------------------------------------------------------------ */
static bool prompt(const char *title, const char *msg, const char *initial, const char *yes, bool secret, char *out, u32 cap) {
    if (!out || !cap) return false;
    if (!title) title = "CareOS";
    if (!msg) msg = "";
    char lines[MAX_LINES][96];
    i32 cw = 520;
    u32 nl = wrap(msg, cw - PAD * 2, lines);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, 2), lh = gfx_role_line_h(FONT_ROLE_UI, 2) + 4;
    i32 ch = PAD + th + 12 + (i32)nl * lh + 12 + 48 + 24 + BTN_H + PAD;
    rect_t card = rect_make(((i32)SCREEN_W - cw) / 2, ((i32)SCREEN_H - ch) / 2, cw, ch);
    const char *const L[2] = { "Cancel", yes };
    rect_t br[2];
    dlg_buttons(card, L, 2, br);
    textinput_t ti;
    kmemset(&ti, 0, sizeof ti);
    ti.focused = true;
    if (initial) {
        u32 n = 0;
        while (initial[n] && n < TEXTINPUT_MAX - 1) { ti.buf[n] = initial[n]; n++; }
        ti.buf[n] = '\0'; ti.len = n; ti.cursor = n;
    }
    ti.rect = rect_make(card.x + PAD, card.y + PAD + th + 12 + (i32)nl * lh + 12, cw - PAD * 2, 48);

    backdrop_t bd;
    dlg_backdrop_begin(&bd);
    mouse_t m;
    kmemset(&m, 0, sizeof m);
    m.x = (i32)SCREEN_W / 2; m.y = (i32)SCREEN_H / 2;
    bool ok = false;
    for (;;) {
        bool done = false;
        while (keyboard_haschar()) {
            char c = gui_read_key();
            if (c == 27) done = true;
            else if (is_enter(c)) { ok = true; done = true; }
            else textinput_key(&ti, c);
        }
        mouse_update(&m);
        if (m.left_clicked) {
            if (rect_contains(br[0], m.x, m.y)) done = true;
            if (rect_contains(br[1], m.x, m.y)) { ok = true; done = true; }
        }
        if (done) break;
        dlg_backdrop_draw(&bd);
        dlg_card(card);
        i32 y = card.y + PAD;
        gfx_str_role(card.x + PAD, y, title, g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        y += th + 12;
        for (u32 i = 0; i < nl; i++, y += lh)
            gfx_str_role(card.x + PAD, y, lines[i], g_theme->ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        textinput_t shown = ti;
        for (u32 i = 0; secret && i < shown.len; i++) shown.buf[i] = '*';
        ui_input(ti.rect, &shown, "", UI_GLYPH_NONE, true);
        kmemset(&shown, 0, sizeof shown);
        ui_button(br[0], L[0], UI_BTN_SECONDARY, ui_state_for(br[0], &m, false, false));
        ui_button(br[1], L[1], UI_BTN_PRIMARY, ui_state_for(br[1], &m, false, false));
        session_frame_end(&m);
    }
    dlg_backdrop_end(&bd);
    if (ok) {
        u32 n = 0;
        while (ti.buf[n] && n + 1 < cap) { out[n] = ti.buf[n]; n++; }
        out[n] = '\0';
    }
    return ok;
}
bool dialog_prompt(const char *title, const char *msg, const char *initial, char *out, u32 cap) { return prompt(title, msg, initial, "OK", false, out, cap); }
bool dialog_password(const char *title, const char *msg, const char *yes, char *out, u32 cap) { return prompt(title, msg, 0, yes, true, out, cap); }

/* ---- Files: gui/pickfile.c ---- */
bool dialog_file_open(const char *title, const char *start_dir, char *out, u32 cap) {
    const pick_t p = { .title = title, .dir = start_dir };
    return pickfile(&p, out, cap);
}
bool dialog_file_save(const char *title, const char *start_dir, const char *default_name,
                      char *out, u32 cap) {
    const pick_t p = { .title = title, .dir = start_dir, .name = default_name, .save = true };
    return pickfile(&p, out, cap);
}
