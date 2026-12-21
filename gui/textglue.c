/* CareOS gui/textglue.c -- see textglue.h. */
#include "textglue.h"
#include "textbuf.h"
#include "ctxmenu.h"
#include "clipboard.h"

static bool win_reserve_te(tedit_t *t, u32 need) {
    window_t *w = (window_t *)t->ctx;
    if (!tb_reserve(&w->text_buf, &w->text_cap, need + 1, WIN_TEXT_MAX)) return false;
    t->buf = w->text_buf;
    t->cap = w->text_cap ? w->text_cap - 1 : 0;
    return true;
}

tedit_t win_tedit(window_t *w, bool multiline) {
    tedit_t t;
    kmemset(&t, 0, sizeof t);
    if (!w->undo) w->undo = tedit_undo_new();
    t.buf = w->text_buf; t.len = w->text_len;
    t.cap = w->text_cap ? w->text_cap - 1 : 0;           /* room for the NUL apps expect */
    if (t.len > t.cap) t.len = t.cap;
    t.caret  = w->cursor_pos > t.len ? t.len : w->cursor_pos;
    t.anchor = w->sel_anchor > t.len ? t.len : w->sel_anchor;
    t.multiline = multiline;
    t.undo = w->undo;
    t.reserve = win_reserve_te; t.ctx = w;
    return t;
}
void win_tedit_store(window_t *w, const tedit_t *t) {
    w->text_buf = t->buf;
    w->text_len = t->len;
    if (w->text_buf && w->text_cap > t->len) w->text_buf[t->len] = '\0';
    w->cursor_pos = t->caret;
    w->sel_anchor = t->anchor;
}

tedit_t field_tedit(char *buf, u32 cap, u32 caret, u32 anchor, struct tundo **undo) {
    tedit_t t;
    kmemset(&t, 0, sizeof t);
    t.buf = buf; t.cap = cap ? cap - 1 : 0;
    t.len = (u32)kstrlen(buf); if (t.len > t.cap) t.len = t.cap;
    t.caret = caret > t.len ? t.len : caret;
    t.anchor = anchor > t.len ? t.len : anchor;
    if (undo) { if (!*undo) *undo = tedit_undo_new(); t.undo = *undo; }
    return t;
}
void field_tedit_store(const tedit_t *t, u32 *caret, u32 *anchor) {
    t->buf[t->len] = '\0';
    if (caret) *caret = t->caret;
    if (anchor) *anchor = t->anchor;
}

u32 te_mods(void) {
    return (keyboard_shift_held() ? TE_SHIFT : 0u) | (keyboard_ctrl_held() ? TE_CTRL : 0u);
}

u32 gui_click_count(i32 x, i32 y) {
    static u32 last_ms, count;
    static i32 lx, ly;
    u32 now = timer_ms();
    if (count && now - last_ms < 450 && kabs(x - lx) <= 4 && kabs(y - ly) <= 4) count = count >= 3 ? 1 : count + 1;
    else count = 1;
    last_ms = now; lx = x; ly = y;
    return count;
}

/* ---- the text menu -------------------------------------------------------- */
enum { TMI_UNDO = 1, TMI_REDO, TMI_CUT, TMI_COPY, TMI_PASTE, TMI_ALL };

static void textmenu_pick(void *ctx, u16 id) {
    window_t *w = wm_find_instance((u32)(uintptr_t)ctx);
    if (!w) return;
    static const char key[] = { 0, 0x1A, 0x19, 0x18, 0x03, 0x16, 0x01 };
    if (id >= sizeof key) return;
    wm_handle_key(key[id], w);
    wm_touch(w);
}

void wm_pointer_screen(i32 *x, i32 *y);
void textmenu_open(window_t *w, i32 x, i32 y, u32 f) {
    if (!w) return;
    (void)x; (void)y;
    wm_pointer_screen(&x, &y);                 /* apps get world positions; menus live on the screen */
    bool ed = (f & TM_EDITABLE) != 0, sel = (f & TM_HAS_SEL) != 0;
    u32 clen = 0;
    bool clip = clip_kind() == CLIP_TEXT && clip_text(&clen) && clen;
    cm_item_t it[6] = {
        { "Undo",       "Ctrl+Z", UI_GLYPH_UNDO, TMI_UNDO,  (u8)((ed && (f & TM_UNDO)) ? 0 : CM_DISABLED), 0, 0 },
        { "Redo",       "Ctrl+Y", UI_GLYPH_SYNC, TMI_REDO,  (u8)((ed && (f & TM_REDO)) ? 0 : CM_DISABLED), 0, 0 },
        { "Cut",        "Ctrl+X", UI_GLYPH_NONE, TMI_CUT,   (u8)(CM_SEP | ((ed && sel) ? 0 : CM_DISABLED)), 0, 0 },
        { "Copy",       "Ctrl+C", UI_GLYPH_COPY, TMI_COPY,  (u8)(sel ? 0 : CM_DISABLED), 0, 0 },
        { "Paste",      "Ctrl+V", UI_GLYPH_NONE, TMI_PASTE, (u8)((ed && clip) ? 0 : CM_DISABLED), 0, 0 },
        { "Select all", "Ctrl+A", UI_GLYPH_NONE, TMI_ALL,   CM_SEP, 0, 0 },
    };
    if (ed && (f & TM_NO_CUT)) {
        cm_item_t pr[3] = { it[3], it[4], it[5] };
        ctxmenu_open(x, y, pr, 3, textmenu_pick, (void *)(uintptr_t)w->instance_id);
    } else if (ed) ctxmenu_open(x, y, it, 6, textmenu_pick, (void *)(uintptr_t)w->instance_id);
    else {                                                 /* read-only text: Copy and Select all */
        cm_item_t ro[2] = { it[3], it[5] };
        ro[1].flags = 0;
        ctxmenu_open(x, y, ro, 2, textmenu_pick, (void *)(uintptr_t)w->instance_id);
    }
}

void text_sel_band(i32 x0, i32 x1, i32 y, i32 h) {
    if (x1 <= x0) return;
    gfx_rect_blend(x0, y, x1 - x0, h, g_theme->accent, 70);
}
