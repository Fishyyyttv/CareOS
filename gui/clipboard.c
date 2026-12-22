/* =============================================================================
 * CareOS gui/clipboard.c -- system-wide clipboard + history popup
 * See clipboard.h for the API. Not built with SSE (gui/ rules).
 * ============================================================================= */
#include "clipboard.h"
#include "image.h"
#include "careshell.h"
#include "keychord.h"

/* -- State ----------------------------------------------------------------- */
static clip_item_t s_items[CLIP_HISTORY_MAX];
static u32         s_count = 0;
static app_id_t    s_src = APP_NONE;

/* paste override (drag-and-drop) */
static bool        s_ovr = false;
static clip_item_t s_ovr_item;

void clip_set_source(app_id_t app) { s_src = app; }

static void item_free(clip_item_t *it) {
    if (it->data) kfree(it->data);
    if (it->px) kfree(it->px);
    kmemset(it, 0, sizeof *it);
}

static u32 s_serial;
u32 clip_serial(void) { return s_serial; }
static void mirror_legacy(void) {
    s_serial++;                             /* every change of the current entry comes through here */
    const clip_item_t *c = s_count ? &s_items[0] : NULL;
    if (c && (c->kind == CLIP_TEXT || c->kind == CLIP_FILE) && c->data) {
        u32 n = c->len < CLIPBOARD_SIZE - 1 ? c->len : CLIPBOARD_SIZE - 1;
        kmemcpy(g_clipboard, c->data, n);
        g_clipboard[n] = '\0';
        g_clipboard_len = n;
        g_clipboard_is_cut = c->cut;
    } else {
        g_clipboard[0] = '\0';
        g_clipboard_len = 0;
        g_clipboard_is_cut = false;
    }
}

static void remove_at(u32 i) {
    if (i >= s_count) return;
    item_free(&s_items[i]);
    for (u32 k = i; k + 1 < s_count; k++) s_items[k] = s_items[k + 1];
    kmemset(&s_items[s_count - 1], 0, sizeof(clip_item_t));
    s_count--;
}

/* Insert `it` (ownership moves) as the newest entry. */
static bool push(clip_item_t *it) {
    if (s_count == CLIP_HISTORY_MAX) {
        int victim = -1;
        for (int k = (int)s_count - 1; k >= 0; k--) if (!s_items[k].pinned) { victim = k; break; }
        if (victim < 0) { item_free(it); return false; }
        remove_at((u32)victim);
    }
    for (u32 k = s_count; k > 0; k--) s_items[k] = s_items[k - 1];
    s_items[0] = *it;
    s_count++;
    mirror_legacy();
    return true;
}

static bool same_payload(const clip_item_t *a, clip_kind_t kind, const char *s, u32 len) {
    return a->kind == kind && a->len == len && a->data && kmemcmp(a->data, s, len) == 0;
}

static bool set_str(clip_kind_t kind, const char *s, u32 len, bool cut) {
    if (!s) return false;
    if (len > CLIP_TEXT_MAX) len = CLIP_TEXT_MAX;
    /* A repeated copy of the same thing just moves it to the front. */
    for (u32 i = 0; i < s_count; i++) {
        if (same_payload(&s_items[i], kind, s, len)) {
            s_items[i].cut = cut;
            s_items[i].stamp = timer_ms();
            return clip_promote(i);
        }
    }
    char *d = (char *)kmalloc(len + 1);
    if (!d) return false;
    kmemcpy(d, s, len);
    d[len] = '\0';
    clip_item_t it;
    kmemset(&it, 0, sizeof it);
    it.kind = kind; it.cut = cut; it.len = len; it.data = d;
    it.src = s_src; it.stamp = timer_ms();
    return push(&it);
}

bool clip_set_text(const char *s, u32 len, bool cut) {
    if (!s || len == 0) return false;
    return set_str(CLIP_TEXT, s, len, cut);
}

bool clip_set_file(const char *path, bool cut) {
    if (!path || !path[0]) return false;
    return set_str(CLIP_FILE, path, (u32)kstrlen(path), cut);
}

bool clip_set_image(const u32 *px, u32 w, u32 h) {
    if (!px || !w || !h || (u64)w * h > CLIP_IMAGE_MAX_PIXELS) return false;
    u32 *d = (u32 *)kmalloc((size_t)w * h * 4u);
    if (!d) return false;
    for (u32 i = 0; i < w * h; i++) d[i] = px[i] & 0x00FFFFFFu;
    clip_item_t it;
    kmemset(&it, 0, sizeof it);
    it.kind = CLIP_IMAGE; it.px = d; it.w = w; it.h = h;
    it.src = s_src; it.stamp = timer_ms();
    return push(&it);
}

/* -- Paste ------------------------------------------------------------------ */
static const clip_item_t *cur(void) {
    if (s_ovr) return &s_ovr_item;
    return s_count ? &s_items[0] : NULL;
}
clip_kind_t clip_kind(void) { const clip_item_t *c = cur(); return c ? c->kind : CLIP_NONE; }
const char *clip_text(u32 *len) {
    const clip_item_t *c = cur();
    if (!c || (c->kind != CLIP_TEXT && c->kind != CLIP_FILE)) { if (len) *len = 0; return NULL; }
    if (len) *len = c->len;
    return c->data;
}
const u32 *clip_image(u32 *w, u32 *h) {
    const clip_item_t *c = cur();
    if (!c || c->kind != CLIP_IMAGE) return NULL;
    if (w) *w = c->w;
    if (h) *h = c->h;
    return c->px;
}
bool clip_is_cut(void) { const clip_item_t *c = cur(); return c && c->cut; }
void clip_clear_cut(void) {
    if (s_ovr) { s_ovr_item.cut = false; return; }
    if (s_count) { s_items[0].cut = false; mirror_legacy(); }
}

void clip_override_text(clip_kind_t kind, const char *data, u32 len) {
    kmemset(&s_ovr_item, 0, sizeof s_ovr_item);
    s_ovr_item.kind = kind;
    s_ovr_item.data = (char *)data;      /* borrowed; never freed */
    s_ovr_item.len = len;
    s_ovr = true;
}
void clip_override_image(const u32 *px, u32 w, u32 h) {
    kmemset(&s_ovr_item, 0, sizeof s_ovr_item);
    s_ovr_item.kind = CLIP_IMAGE;
    s_ovr_item.px = (u32 *)px; s_ovr_item.w = w; s_ovr_item.h = h;
    s_ovr = true;
}
void clip_override_end(void) { s_ovr = false; kmemset(&s_ovr_item, 0, sizeof s_ovr_item); }

/* -- History ---------------------------------------------------------------- */
u32 clip_count(void) { return s_count; }
const clip_item_t *clip_at(u32 i) { return i < s_count ? &s_items[i] : NULL; }

bool clip_promote(u32 i) {
    if (i >= s_count) return false;
    if (i > 0) {
        clip_item_t t = s_items[i];
        for (u32 k = i; k > 0; k--) s_items[k] = s_items[k - 1];
        s_items[0] = t;
    }
    mirror_legacy();
    return true;
}

void clip_pin_toggle(u32 i) {
    if (i >= s_count) return;
    if (!s_items[i].pinned) {
        u32 pins = 0;
        for (u32 k = 0; k < s_count; k++) pins += s_items[k].pinned;
        if (pins >= CLIP_HISTORY_MAX - 4) return;      /* always leave room for new copies */
    }
    s_items[i].pinned = !s_items[i].pinned;
}

void clip_delete(u32 i) { remove_at(i); mirror_legacy(); }

void clip_clear_unpinned(void) {
    for (u32 i = s_count; i-- > 0;) if (!s_items[i].pinned) remove_at(i);
    mirror_legacy();
}

void clip_describe(u32 i, char *out, u32 cap) {
    out[0] = '\0';
    const clip_item_t *it = clip_at(i);
    if (!it || cap < 16) return;
    char tmp[16];
    kstrcpy(out, it->pinned ? "[pin] " : "      ");
    if (it->kind == CLIP_IMAGE) {
        kstrcat(out, "image ");
        kutoa(it->w, tmp, 10); kstrcat(out, tmp); kstrcat(out, "x");
        kutoa(it->h, tmp, 10); kstrcat(out, tmp);
        return;
    }
    kstrcat(out, it->kind == CLIP_FILE ? (it->cut ? "file(cut) " : "file ") : "text ");
    u32 o = (u32)kstrlen(out);
    for (u32 k = 0; k < it->len && o + 2 < cap && k < 40; k++) {
        char ch = it->data[k];
        out[o++] = (ch >= 32 && ch < 127) ? ch : ' ';
    }
    out[o] = '\0';
}

/* -- Per-app Ctrl+C/X/V dispatch ------------------------------------------- */
typedef struct { clip_copy_fn copy; clip_paste_fn paste; } clip_app_t;
static clip_app_t s_apps[32];
static bool s_wired = false;

void clip_register_app(app_id_t app, clip_copy_fn copy, clip_paste_fn paste) {
    if ((u32)app >= 32) return;
    s_apps[app].copy = copy;
    s_apps[app].paste = paste;
}

bool clip_app_key(window_t *w, char c) {
    if (c != 0x03 && c != 0x18 && c != 0x16) return false;
    if (!w || (u32)w->app >= 32) return false;
    if (!s_wired) { s_wired = true; clip_wire_builtin_apps(); }
    clip_app_t *a = &s_apps[w->app];
    if (c == 0x16) return a->paste ? a->paste(w) : false;
    if (!a->copy) return false;
    clip_set_source(w->app);
    bool ok = a->copy(w, c == 0x18);
    clip_set_source(APP_NONE);
    if (ok) notify_push("Clipboard", c == 0x18 ? "Cut" : "Copied", COL_ACCENT);
    return ok;
}

/* -- History popup ---------------------------------------------------------- */
#define POP_ROW_H   54
#define POP_ROWS    6
#define POP_HEAD_H  54
#define POP_FOOT_H  34

static bool s_open = false;
static u32  s_sel = 0;        /* display index */
static u32  s_scroll = 0;     /* first visible display index */

static u32 display_order(u32 *order) {
    u32 n = 0;
    for (u32 i = 0; i < s_count; i++) if (s_items[i].pinned) order[n++] = i;
    for (u32 i = 0; i < s_count; i++) if (!s_items[i].pinned) order[n++] = i;
    return n;
}

static rect_t pop_rect(void) {
    i32 w = 520; if (w > (i32)SCREEN_W - 32) w = (i32)SCREEN_W - 32;
    i32 rows = s_count < POP_ROWS ? (s_count ? (i32)s_count : 1) : POP_ROWS;
    i32 h = POP_HEAD_H + rows * POP_ROW_H + POP_FOOT_H;
    i32 x = ((i32)SCREEN_W - w) / 2;
    rect_t f = shell_free();
    i32 y = f.y + (f.h - h) / 2;
    if (y < TOPBAR_H + 8) y = TOPBAR_H + 8;
    return rect_make(x, y, w, h);
}
static rect_t row_rect(rect_t p, u32 vis) {
    return rect_make(p.x + 10, p.y + POP_HEAD_H + (i32)vis * POP_ROW_H, p.w - 20, POP_ROW_H - 4);
}
static rect_t pin_rect(rect_t r)  { return rect_make(r.x + r.w - 62, r.y + (r.h - 26) / 2, 26, 26); }
static rect_t del_rect(rect_t r)  { return rect_make(r.x + r.w - 32, r.y + (r.h - 26) / 2, 26, 26); }
static rect_t clr_rect(rect_t p)  { return rect_make(p.x + p.w - 110, p.y + 12, 98, 30); }

bool clip_popup_visible(void) { return s_open; }
void clip_popup_toggle(void) {
    s_open = !s_open;
    s_sel = 0; s_scroll = 0;
}

static void pop_keep_visible(void) {
    if (s_sel < s_scroll) s_scroll = s_sel;
    if (s_sel >= s_scroll + POP_ROWS) s_scroll = s_sel - POP_ROWS + 1;
}

/* Paste entry (store index) into the focused window as if Ctrl+V were typed. */
static void pop_paste(u32 store_idx) {
    if (!clip_promote(store_idx)) return;
    s_open = false;
    window_t *fw = wm_focused();
    if (fw) wm_handle_key(0x16, fw);
}

void clip_popup_handle_key(char c) {
    u32 order[CLIP_HISTORY_MAX];
    u32 n = display_order(order);
    u8 k = (u8)c;
    if (c == 0x1B || (c == 0x16 && keyboard_shift_held())) { s_open = false; return; }
    if (!n) return;
    if (s_sel >= n) s_sel = n - 1;
    if (k == KEY_NAV_UP)        { if (s_sel) s_sel--; pop_keep_visible(); }
    else if (k == KEY_NAV_DOWN) { if (s_sel + 1 < n) s_sel++; pop_keep_visible(); }
    else if (c == '\n' || c == '\r') pop_paste(order[s_sel]);
    else if (c == 'p' || c == 'P') clip_pin_toggle(order[s_sel]);
    else if (k == KEY_NAV_DELETE || c == 'd' || c == 'D') {
        clip_delete(order[s_sel]);
        if (s_sel > 0 && s_sel >= s_count) s_sel = s_count ? s_count - 1 : 0;
    }
    else if (c == 'c' || c == 'C') { clip_clear_unpinned(); s_sel = 0; s_scroll = 0; }
    else if (c >= '1' && c <= '9' && (u32)(c - '1') < n) pop_paste(order[c - '1']);
}

bool clip_popup_handle_mouse(mouse_t *m) {
    if (!s_open) return false;
    rect_t p = pop_rect();
    u32 order[CLIP_HISTORY_MAX];
    u32 n = display_order(order);
    if (m->scroll_delta) {
        if (m->scroll_delta < 0 && s_scroll + POP_ROWS < n) s_scroll++;
        else if (m->scroll_delta > 0 && s_scroll > 0) s_scroll--;
    }
    for (u32 v = 0; v < POP_ROWS && s_scroll + v < n; v++) {
        rect_t r = row_rect(p, v);
        if (rect_contains(r, m->x, m->y)) s_sel = s_scroll + v;
    }
    if (m->left_clicked) {
        if (!rect_contains(p, m->x, m->y)) { s_open = false; return true; }
        if (rect_contains(clr_rect(p), m->x, m->y)) { clip_clear_unpinned(); s_sel = 0; s_scroll = 0; return true; }
        for (u32 v = 0; v < POP_ROWS && s_scroll + v < n; v++) {
            rect_t r = row_rect(p, v);
            u32 si = order[s_scroll + v];
            if (rect_contains(pin_rect(r), m->x, m->y)) { clip_pin_toggle(si); return true; }
            if (rect_contains(del_rect(r), m->x, m->y)) { clip_delete(si); return true; }
            if (rect_contains(r, m->x, m->y)) { pop_paste(si); return true; }
        }
    }
    return true;   /* modal: nothing underneath sees the pointer */
}

static void preview_line(const clip_item_t *it, char *out, u32 cap) {
    u32 o = 0;
    const char *s = it->data;
    if (it->kind == CLIP_FILE) {
        const char *b = kstrrchr(s, '/');
        s = b ? b + 1 : s;
    }
    for (u32 k = 0; s[k] && o + 1 < cap && o < 90; k++) {
        char ch = s[k];
        if (it->kind == CLIP_TEXT && (ch == '\n' || ch == '\r' || ch == '\t')) ch = ' ';
        if (ch >= 32 && ch < 127) out[o++] = ch;
    }
    out[o] = '\0';
}

void clip_popup_draw(const mouse_t *m) {
    (void)m;
    if (!s_open) return;
    rect_t p = pop_rect();
    u32 order[CLIP_HISTORY_MAX];
    u32 n = display_order(order);
    if (s_sel >= n && n) s_sel = n - 1;

    gfx_rect_blend(0, TOPBAR_H, (i32)SCREEN_W, (i32)SCREEN_H - TOPBAR_H, COL_BLACK, 70);
    gfx_shadow_soft(p.x, p.y, p.w, p.h, 18);
    gfx_rect_rounded(p.x, p.y, p.w, p.h, TK_R(18), COL_SURFACE);
    gfx_rect_rounded_outline(p.x, p.y, p.w, p.h, TK_R(18), COL_BORDER);

    gfx_str_role(p.x + 20, p.y + 14, "Clipboard", COL_TEXT, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
    rect_t cr = clr_rect(p);
    gfx_rect_rounded(cr.x, cr.y, cr.w, cr.h, TK_R(10), COL_SURFACE3);
    gfx_str_role(cr.x + (cr.w - gfx_str_role_width("Clear all", FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2,
                 gfx_role_label_y(cr.y, cr.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), "Clear all", COL_DIM,
                 FONT_ROLE_UI, 0, FONT_W_BOLD);

    if (!n) {
        const char *e = "Nothing copied yet. Press Ctrl+C in any app.";
        gfx_str_role(p.x + 24, p.y + POP_HEAD_H + 14, e, COL_MUTED, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    for (u32 v = 0; v < POP_ROWS && s_scroll + v < n; v++) {
        u32 di = s_scroll + v;
        const clip_item_t *it = &s_items[order[di]];
        rect_t r = row_rect(p, v);
        bool sel = di == s_sel;
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(12), sel ? COL_SELECTION : COL_SURFACE2);
        if (sel) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R(12), COL_ACCENT);

        /* kind chip / thumbnail */
        rect_t th = rect_make(r.x + 8, r.y + 6, r.h - 12, r.h - 12);
        if (it->kind == CLIP_IMAGE && it->px) {
            image_t im; kmemset(&im, 0, sizeof im);
            im.width = it->w; im.height = it->h; im.pixels = it->px; im.format = IMG_FMT_XRGB32;
            gfx_rect(th.x, th.y, th.w, th.h, COL_BG);
            i32 dw = th.w, dh = th.h;
            if (it->w * (u32)th.h > it->h * (u32)th.w) dh = (i32)((u64)it->h * (u32)th.w / it->w);
            else dw = (i32)((u64)it->w * (u32)th.h / it->h);
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            gfx_draw_image_scaled(&im, th.x + (th.w - dw) / 2, th.y + (th.h - dh) / 2, dw, dh);
        } else {
            u32 tint = it->kind == CLIP_FILE ? COL_ORANGE : COL_PRIMARY;
            gfx_rect_rounded(th.x, th.y, th.w, th.h, TK_R(8), tint);
            const char *tag = it->kind == CLIP_FILE ? "FILE" : "TXT";
            gfx_str_role(th.x + (th.w - gfx_str_role_width(tag, FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2,
                         gfx_role_label_y(th.y, th.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), tag, COL_WHITE,
                         FONT_ROLE_UI, 0, FONT_W_BOLD);
        }

        i32 tx = th.x + th.w + 12;
        i32 maxw = pin_rect(r).x - tx - 8;
        char line[96], sub[48];
        if (it->kind == CLIP_IMAGE) {
            char a[12], b[12];
            kutoa(it->w, a, 10); kutoa(it->h, b, 10);
            kstrcpy(line, "Image "); kstrcat(line, a); kstrcat(line, " x "); kstrcat(line, b);
            kstrcpy(sub, "Picture");
        } else {
            preview_line(it, line, sizeof line);
            if (!line[0]) kstrcpy(line, "(blank)");
            if (it->kind == CLIP_FILE) kstrcpy(sub, it->cut ? "File - cut (paste moves it)" : "File - paste copies it");
            else { char a[12]; kutoa(it->len, a, 10); kstrcpy(sub, "Text - "); kstrcat(sub, a); kstrcat(sub, " chars"); }
        }
        gfx_str_role_fit(tx, r.y + 7, maxw, line, COL_TEXT, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        gfx_str_role_fit(tx, r.y + 7 + gfx_role_line_h(FONT_ROLE_UI, 1) + 2, maxw, sub, COL_MUTED,
                         FONT_ROLE_UI, 0, FONT_W_REGULAR);

        rect_t pr = pin_rect(r), dr = del_rect(r);
        gfx_rect_rounded(pr.x, pr.y, pr.w, pr.h, TK_R(8), it->pinned ? COL_ACCENT : COL_SURFACE3);
        gfx_str_role(pr.x + (pr.w - gfx_str_role_width("P", FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2,
                     gfx_role_label_y(pr.y, pr.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), "P",
                     it->pinned ? COL_WHITE : COL_DIM, FONT_ROLE_UI, 0, FONT_W_BOLD);
        gfx_rect_rounded(dr.x, dr.y, dr.w, dr.h, TK_R(8), COL_SURFACE3);
        gfx_str_role(dr.x + (dr.w - gfx_str_role_width("x", FONT_ROLE_UI, 0, FONT_W_BOLD)) / 2,
                     gfx_role_label_y(dr.y, dr.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), "x", COL_RED,
                     FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
    gfx_str_role(p.x + 20, p.y + p.h - POP_FOOT_H + 8,
                 "Enter/click paste   P pin   D delete   C clear   Esc close", COL_MUTED,
                 FONT_ROLE_UI, 0, FONT_W_REGULAR);
}
