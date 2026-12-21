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

static u32 s_dialog_ms = 0;
u32 dialog_wait_ms_total(void) { return s_dialog_ms; }

typedef struct {
    u32  *bg;
    i32   w, h;
    u32   t0;
} backdrop_t;

static void backdrop_begin(backdrop_t *b) {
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
static void backdrop_draw(const backdrop_t *b) {
    if (b->bg) gfx_blit_argb(0, 0, b->bg, b->w, b->h, 0, 0, b->w, b->h);
    else gfx_rect_blend(0, 0, b->w, b->h, theme_neutral(CD_VEIL), 120);
}
static void backdrop_end(backdrop_t *b) {
    if (b->bg) kfree(b->bg);
    b->bg = NULL;
    s_dialog_ms += (u32)(timer_ms() - b->t0);
    hang_pause(false);
    keyboard_flush();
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

static void card_frame(rect_t c) {
    gfx_shadow_soft_ex(c.x, c.y, c.w, c.h, 28, 60, 110, 30);
    ui_panel(c, TK_R(28), g_theme->is_dark ? theme_neutral(CD_PANEL) : g_theme->surface, UI_GLASS_HAIRLINE);
}

#define PAD 28
#define BTN_H 44

static rect_t button_rect(rect_t card, u32 from_right, const char *label) {
    i32 w = gfx_str_role_width(label, FONT_ROLE_UI, 2, FONT_W_BOLD) + 44;
    if (w < 96) w = 96;
    i32 x = card.x + card.w - PAD;
    /* callers lay out right-to-left: pass labels in order via button_row() */
    (void)from_right;
    return rect_make(x - w, card.y + card.h - PAD - BTN_H, w, BTN_H);
}

/* Right-aligned row of up to 3 buttons; labels[0] is leftmost. */
static void button_row(rect_t card, const char *const *labels, u32 n, rect_t *out) {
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
    button_row(card, labels, nbtn, br);

    backdrop_t bd;
    backdrop_begin(&bd);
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

        backdrop_draw(&bd);
        card_frame(card);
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
    backdrop_end(&bd);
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
bool dialog_prompt(const char *title, const char *msg, const char *initial, char *out, u32 cap) {
    if (!out || !cap) return false;
    if (!title) title = "CareOS";
    if (!msg) msg = "";
    char lines[MAX_LINES][96];
    i32 cw = 520;
    u32 nl = wrap(msg, cw - PAD * 2, lines);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, 2), lh = gfx_role_line_h(FONT_ROLE_UI, 2) + 4;
    i32 ch = PAD + th + 12 + (i32)nl * lh + 12 + 48 + 24 + BTN_H + PAD;
    rect_t card = rect_make(((i32)SCREEN_W - cw) / 2, ((i32)SCREEN_H - ch) / 2, cw, ch);
    static const char *const L[2] = { "Cancel", "OK" };
    rect_t br[2];
    button_row(card, L, 2, br);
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
    backdrop_begin(&bd);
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
        backdrop_draw(&bd);
        card_frame(card);
        i32 y = card.y + PAD;
        gfx_str_role(card.x + PAD, y, title, g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        y += th + 12;
        for (u32 i = 0; i < nl; i++, y += lh)
            gfx_str_role(card.x + PAD, y, lines[i], g_theme->ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        ui_input(ti.rect, &ti, "", UI_GLYPH_NONE, true);
        ui_button(br[0], L[0], UI_BTN_SECONDARY, ui_state_for(br[0], &m, false, false));
        ui_button(br[1], L[1], UI_BTN_PRIMARY, ui_state_for(br[1], &m, false, false));
        session_frame_end(&m);
    }
    backdrop_end(&bd);
    if (ok) {
        u32 n = 0;
        while (ti.buf[n] && n + 1 < cap) { out[n] = ti.buf[n]; n++; }
        out[n] = '\0';
    }
    return ok;
}

/* ---- File picker --------------------------------------------------------------------- */
#define FP_MAX 40
#define ROW_H  32

typedef struct { fs_node_t *node; } fp_entry_t;

static fs_node_t *home_dir(void) {
    char p[96];
    kstrcpy(p, "/home");
    if (user_session_active()) {
        const char *nm = user_current_name();
        if (nm && nm[0] && kstrlen(nm) < 40) { kstrcat(p, "/"); kstrcat(p, nm); }
    }
    fs_node_t *h = vfs_resolve_path(p);
    return h ? h : vfs_root();
}

static u32 list_dir(fs_node_t *dir, fp_entry_t *out) {
    u32 n = 0;
    if (!dir) return 0;
    (void)vfs_find(dir, ".");                        /* pulls in ext2 children lazily */
    if (dir->parent) out[n++].node = NULL;           /* NULL = ".." */
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < dir->child_count && n < FP_MAX; i++) {
            fs_node_t *c = dir->children[i];
            if (!c) continue;
            bool isdir = c->type == FS_DIR;
            if ((pass == 0) == isdir) out[n++].node = c;
        }
    return n;
}

static bool picker(const char *title, const char *start_dir, const char *default_name, bool save,
                   char *out, u32 cap) {
    if (!out || !cap) return false;
    out[0] = '\0';
    fs_node_t *dir = start_dir && start_dir[0] ? vfs_resolve_path(start_dir) : NULL;
    if (!dir || dir->type != FS_DIR) dir = home_dir();
    fp_entry_t ents[FP_MAX];
    u32 n = list_dir(dir, ents);
    i32 sel = -1;
    u32 scroll = 0;

    i32 cw = 640, ch = 480;
    if (ch > (i32)SCREEN_H - 40) ch = (i32)SCREEN_H - 40;
    rect_t card = rect_make(((i32)SCREEN_W - cw) / 2, ((i32)SCREEN_H - ch) / 2, cw, ch);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, 2);
    rect_t pathr = rect_make(card.x + PAD, card.y + PAD + th + 6, cw - PAD * 2, 24);
    i32 name_h = save ? 48 : 0;
    rect_t list = rect_make(card.x + PAD, pathr.y + pathr.h + 8, cw - PAD * 2,
                            card.y + ch - PAD - BTN_H - 14 - (save ? name_h + 12 : 0) - (pathr.y + pathr.h + 8));
    u32 rows = (u32)(list.h / ROW_H);
    static const char *L[2];
    L[0] = "Cancel"; L[1] = save ? "Save" : "Open";
    rect_t br[2];
    button_row(card, L, 2, br);
    textinput_t ti;
    kmemset(&ti, 0, sizeof ti);
    ti.focused = true;
    if (save) {
        const char *d = default_name ? default_name : "";
        u32 k = 0;
        while (d[k] && k < TEXTINPUT_MAX - 1) { ti.buf[k] = d[k]; k++; }
        ti.buf[k] = '\0'; ti.len = k; ti.cursor = k;
        ti.rect = rect_make(list.x, list.y + list.h + 12, list.w, name_h);
    }

    backdrop_t bd;
    backdrop_begin(&bd);
    mouse_t m;
    kmemset(&m, 0, sizeof m);
    m.x = (i32)SCREEN_W / 2; m.y = (i32)SCREEN_H / 2;
    bool ok = false;
    u32 last_click_ms = 0; i32 last_click_row = -2;

    for (;;) {
        bool done = false, accept = false, navigate = false;
        fs_node_t *go = NULL;
        while (keyboard_haschar()) {
            char c = gui_read_key();
            if (c == 27) done = true;
            else if (is_enter(c)) accept = true;
            else if ((u8)c == KEY_NAV_UP) { if (sel > 0) sel--; else if (sel < 0 && n) sel = (i32)n - 1; }
            else if ((u8)c == KEY_NAV_DOWN) { if (sel + 1 < (i32)n) sel++; }
            else if (save) textinput_key(&ti, c);
            if (sel >= 0 && (u32)sel < scroll) scroll = (u32)sel;
            if (sel >= 0 && (u32)sel >= scroll + rows) scroll = (u32)sel - rows + 1;
        }
        mouse_update(&m);
        if (m.scroll_delta) {
            if (m.scroll_delta < 0 && scroll + rows < n) scroll++;
            if (m.scroll_delta > 0 && scroll > 0) scroll--;
        }
        if (m.left_clicked) {
            if (rect_contains(br[0], m.x, m.y)) done = true;
            else if (rect_contains(br[1], m.x, m.y)) accept = true;
            else if (rect_contains(list, m.x, m.y)) {
                i32 row = (m.y - list.y) / ROW_H + (i32)scroll;
                if (row >= 0 && (u32)row < n) {
                    bool dbl = (row == last_click_row && (u32)(timer_ms() - last_click_ms) < 450);
                    last_click_row = row; last_click_ms = timer_ms();
                    sel = row;
                    fs_node_t *nd = ents[row].node;
                    if (!nd) { go = dir->parent; navigate = go != NULL; }      /* ".." */
                    else if (nd->type == FS_DIR) { go = nd; navigate = true; } /* folders open on one click */
                    else {
                        if (save) {                                            /* file: fill the name field */
                            u32 k = 0;
                            while (nd->name[k] && k < TEXTINPUT_MAX - 1) { ti.buf[k] = nd->name[k]; k++; }
                            ti.buf[k] = '\0'; ti.len = k; ti.cursor = k; ti.anchor = 0;
                        }
                        if (dbl) accept = true;
                    }
                }
            }
        }
        if (accept) {
            if (save) {
                if (ti.len == 0) accept = false;
                else {
                    char full[FS_PATH_MAX];
                    vfs_get_path(dir, full, sizeof full);
                    u32 L2 = (u32)kstrlen(full);
                    if (L2 > 1 && L2 + 1 < sizeof full) { full[L2++] = '/'; full[L2] = '\0'; }
                    else if (L2 == 0) { full[0] = '/'; full[1] = '\0'; L2 = 1; }
                    if (L2 + ti.len + 1 < sizeof full && !kstrchr(ti.buf, '/')) {
                        kstrcat(full, ti.buf);
                        bool exists = vfs_resolve_path(full) != NULL;
                        if (exists && dialog_confirm("Replace file?", "A file with that name already exists. Replace it?", "Replace", "Cancel") != DLG_YES)
                            accept = false;
                        else {
                            u32 k = 0; while (full[k] && k + 1 < cap) { out[k] = full[k]; k++; } out[k] = '\0';
                            ok = true; done = true;
                        }
                    } else accept = false;
                }
            } else if (sel >= 0 && ents[sel].node && ents[sel].node->type == FS_FILE) {
                char full[FS_PATH_MAX];
                vfs_get_path(ents[sel].node, full, sizeof full);
                u32 k = 0; while (full[k] && k + 1 < cap) { out[k] = full[k]; k++; } out[k] = '\0';
                ok = true; done = true;
            } else if (sel >= 0) {                          /* Enter on a folder opens it */
                go = ents[sel].node ? ents[sel].node : dir->parent;
                navigate = go != NULL;
            }
        }
        if (navigate && go && go->type == FS_DIR) {
            dir = go; n = list_dir(dir, ents); sel = -1; scroll = 0;
        }
        if (done) break;

        backdrop_draw(&bd);
        card_frame(card);
        gfx_str_role(card.x + PAD, card.y + PAD, title && title[0] ? title : (save ? "Save file" : "Open file"),
                     g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
        char pbuf[FS_PATH_MAX];
        vfs_get_path(dir, pbuf, sizeof pbuf);
        if (!pbuf[0]) { pbuf[0] = '/'; pbuf[1] = '\0'; }
        gfx_rect_rounded(pathr.x, pathr.y, pathr.w, pathr.h, TK_R(12), g_theme->is_dark ? theme_neutral(CD_PANEL_FIELD) : g_theme->raised);
        gfx_str_role_fit(pathr.x + 12, gfx_role_label_y(pathr.y, pathr.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), pathr.w - 24,
                         pbuf, g_theme->ink2, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_rect_rounded(list.x, list.y, list.w, list.h, TK_R(14), g_theme->is_dark ? theme_neutral(CD_PANEL_LIST) : g_theme->raised);
        gfx_set_clip(list.x, list.y, list.w, list.h);
        for (u32 r = 0; r < rows && scroll + r < n; r++) {
            u32 idx = scroll + r;
            rect_t rr = rect_make(list.x + 4, list.y + (i32)r * ROW_H + 2, list.w - 8, ROW_H - 2);
            fs_node_t *nd = ents[idx].node;
            bool hover = rect_contains(rr, m.x, m.y);
            if ((i32)idx == sel) gfx_rect_rounded(rr.x, rr.y, rr.w, rr.h, TK_R(10), g_theme->care);
            else if (hover) gfx_rect_rounded_blend(rr.x, rr.y, rr.w, rr.h, TK_R(10), g_theme->ink, 24);
            u32 fg = (i32)idx == sel ? g_theme->on_care : g_theme->ink;
            ui_glyph(!nd || nd->type == FS_DIR ? UI_GLYPH_FOLDER : UI_GLYPH_EYE, rr.x + 10, rr.y + (rr.h - 18) / 2, 18, fg);
            gfx_str_role_fit(rr.x + 38, gfx_role_label_y(rr.y, rr.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), rr.w - 48,
                             nd ? nd->name : "..", fg, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        }
        gfx_clear_clip();
        if (!n) gfx_str_role(list.x + 14, list.y + 12, "This folder is empty", g_theme->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (save) ui_input(ti.rect, &ti, "File name", UI_GLYPH_NONE, true);
        ui_button(br[0], L[0], UI_BTN_SECONDARY, ui_state_for(br[0], &m, false, false));
        ui_button(br[1], L[1], UI_BTN_PRIMARY, ui_state_for(br[1], &m, false, false));
        session_frame_end(&m);
    }
    backdrop_end(&bd);
    return ok;
}

bool dialog_file_open(const char *title, const char *start_dir, char *out, u32 cap) {
    return picker(title, start_dir, NULL, false, out, cap);
}
bool dialog_file_save(const char *title, const char *start_dir, const char *default_name,
                      char *out, u32 cap) {
    return picker(title, start_dir, default_name, true, out, cap);
}
