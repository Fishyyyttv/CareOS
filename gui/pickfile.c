/* CareOS gui/pickfile.c -- see pickfile.h. */
#include "pickfile.h"
#include "dialog_int.h"
#include "ui.h"
#include "image.h"
#include "fassoc.h"
#include "shellext.h"
#include "session/session.h"
#include "../kernel/linux/portal.h"

#define FILES   32                      /* what a CareOS folder holds */
#define SIDE_W  176
#define TILE_W  154
#define TILE_H  140
#define THUMB_W 134
#define THUMB_H 92
#define PLACES  6

typedef struct { fs_node_t *node; u32 *px; i32 w, h; bool tried; } item_t;
typedef struct { char path[FS_PATH_MAX]; const char *name; ui_glyph_t icon; rect_t r; } place_t;
static struct {
    const pick_t *p; fs_node_t *dir; char path[FS_PATH_MAX];
    item_t it[FILES]; u32 n, hidden, sel; i32 at; u32 row, rows, cols; bool all;
    place_t place[PLACES]; u32 nplace; rect_t card, list, up, toggle, btn[2], name; textinput_t ti;
} P;
static bool s_open;

/* ── what is there ────────────────────────────────────────────────────────── */
static void forget(void) { for (u32 i = 0; i < P.n; i++) if (P.it[i].px) kfree(P.it[i].px); P.n = P.sel = P.hidden = 0; P.at = -1; P.row = 0; }
static bool wanted(const fs_node_t *f) { return P.all || !P.p->pats || !P.p->pats[0] || po_fits(P.p->pats, f->name, fassoc_mime_for(f->name)); }
static void enter(fs_node_t *d) {
    if (!d || d->type != FS_DIR) return;
    forget();
    P.dir = d; vfs_find(d, "");                              /* reads it in */
    vfs_get_path(d, P.path, sizeof P.path); if (!P.path[0]) kstrcpy(P.path, "/");
    for (int files = 0; files < 2; files++)
        for (u32 k = 0; k < d->child_count && P.n < FILES; k++) {
            fs_node_t *c = d->children[files ? d->child_count - 1 - k : k];     /* the newest file first */
            if (!c || (c->type == FS_DIR) != !files || c->name[0] == '.') continue;
            if (files && (P.p->folder || !wanted(c))) { P.hidden += !P.p->folder; continue; }
            P.it[P.n++] = (item_t){ .node = c };
        }
}
static void places(void) {
    static const struct { const char *name; ui_glyph_t icon; } SUB[] = { { "Desktop", UI_GLYPH_DISPLAY }, { "Documents", UI_GLYPH_DOC }, { "Downloads", UI_GLYPH_DOWNLOAD }, { "Pictures", UI_GLYPH_IMAGE } };
    char home[96] = "/home"; const char *u = user_session_active() ? user_current_name() : 0;
    if (u && u[0] && kstrlen(u) < 40) ksprintf(home, "/home/%s", u);
    fs_node_t *h = vfs_resolve_path(home);
    P.nplace = 0;
    if (!h) return;
    vfs_find(h, "");
    kstrcpy(P.place[0].path, home); P.place[0].name = "Home"; P.place[0].icon = UI_GLYPH_HOME; P.nplace = 1;
    for (u32 i = 0; i < 4; i++) if (vfs_find(h, SUB[i].name)) { place_t *q = &P.place[P.nplace++]; ksprintf(q->path, "%s/%s", home, SUB[i].name); q->name = SUB[i].name; q->icon = SUB[i].icon; }
    kstrcpy(P.place[P.nplace].path, "/"); P.place[P.nplace].name = "This computer"; P.place[P.nplace++].icon = UI_GLYPH_DISK;
}
/* One small picture a turn, so that a folder of large ones opens at once. */
static void thumb(void) {
    for (u32 i = P.row * P.cols; i < P.n && i < (P.row + P.rows) * P.cols; i++) {
        item_t *t = &P.it[i];
        if (t->tried || t->node->type != FS_FILE || kstrncmp(fassoc_mime_for(t->node->name), "image/", 6)) continue;
        t->tried = true;
        char path[FS_PATH_MAX]; vfs_get_path(t->node, path, sizeof path);
        image_t *im = image_load(path);
        if (!im) return;
        i32 w = THUMB_W, h = (i32)((u64)im->height * THUMB_W / im->width);
        if (h > THUMB_H) { h = THUMB_H; w = (i32)((u64)im->width * THUMB_H / im->height); }
        if (w > (i32)im->width) { w = (i32)im->width; h = (i32)im->height; }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        t->px = (u32 *)kmalloc((size_t)w * (size_t)h * 4u);
        u32 bg = g_theme->raised;
        for (i32 y = 0; t->px && y < h; y++) for (i32 x = 0; x < w; x++) {
            u32 x0 = (u32)x * im->width / (u32)w, x1 = ((u32)x + 1) * im->width / (u32)w, y0 = (u32)y * im->height / (u32)h, y1 = ((u32)y + 1) * im->height / (u32)h, s[3] = { 0, 0, 0 }, n = 0;
            u32 sx = (x1 - x0) / 4 + 1, sy = (y1 - y0) / 4 + 1;            /* a few of the pixels under this one do */
            for (u32 b = y0; b < y1; b += sy) for (u32 a = x0; a < x1; a += sx) {
                u32 v = im->pixels[(size_t)b * im->width + a], al = im->format == IMG_FMT_XRGB32 ? 255 : v >> 24; n++;
                for (u32 c = 0; c < 3; c++) s[c] += ((v >> (16 - 8 * c) & 255) * al + (bg >> (16 - 8 * c) & 255) * (255 - al)) / 255;
            }
            if (!n) n = 1;
            t->px[y * w + x] = 0xFF000000u | s[0] / n << 16 | s[1] / n << 8 | s[2] / n;
        }
        t->w = w; t->h = h;
        image_free(im);
        return;
    }
}

/* ── where things are ─────────────────────────────────────────────────────── */
static rect_t tile(u32 i) { i32 r = (i32)(i / P.cols) - (i32)P.row; return rect_make(P.list.x + 8 + (i32)(i % P.cols) * TILE_W, P.list.y + 8 + r * TILE_H, TILE_W - 8, TILE_H - 8); }
static bool seen(u32 i) { return i >= P.row * P.cols && i < (P.row + P.rows) * P.cols; }
static rect_t tick(rect_t t) { return rect_make(t.x + t.w - 32, t.y + 8, 24, 24); }
static void show(void) {                                    /* the one the keys are on */
    if (P.at < 0) return;
    u32 r = (u32)P.at / P.cols;
    if (r < P.row) P.row = r;
    if (r >= P.row + P.rows) P.row = r - P.rows + 1;
}
static void lay_out(void) {
    i32 w = 920, h = 640;
    if (w > (i32)SCREEN_W - 40) w = (i32)SCREEN_W - 40;
    if (h > (i32)SCREEN_H - 60) h = (i32)SCREEN_H - 60;
    P.card = rect_make(((i32)SCREEN_W - w) / 2, ((i32)SCREEN_H - h) / 2, w, h);
    static const char *L[2]; static char ok[64];
    const char *a = P.p->accept && P.p->accept[0] ? P.p->accept : P.p->save ? "Save" : P.p->folder ? "Choose this folder" : "Open";
    u32 n = 0; for (; *a && n < 24; a++) if (*a != '_') ok[n++] = *a;                /* GTK marks the key with a line */
    ok[n] = 0;
    L[0] = "Cancel"; L[1] = ok;
    dlg_buttons(P.card, L, 2, P.btn);
    i32 th = gfx_role_line_h(FONT_ROLE_DISPLAY, 2), top = P.card.y + PAD + th + 14;
    for (u32 i = 0; i < P.nplace; i++) P.place[i].r = rect_make(P.card.x + PAD - 8, top + (i32)i * 42, SIDE_W - 8, 38);
    i32 x = P.card.x + PAD + SIDE_W;
    P.up = rect_make(x, top, 34, 34);
    P.list = rect_make(x, top + 44, P.card.x + w - PAD - x, P.btn[0].y - 18 - (top + 44));
    P.cols = (u32)((P.list.w - 8) / TILE_W); if (!P.cols) P.cols = 1;
    P.rows = (u32)((P.list.h - 8) / TILE_H); if (!P.rows) P.rows = 1;
    P.name = rect_make(P.card.x + PAD, P.btn[0].y - 2, P.btn[0].x - P.card.x - PAD - 16, 48);
    P.toggle = rect_make(P.card.x + PAD, P.btn[0].y, 160, BTN_H);
}
static ui_glyph_t icon_of(const fs_node_t *f) {
    if (f->type == FS_DIR) return UI_GLYPH_FOLDER;
    const char *m = fassoc_mime_for(f->name);
    return !kstrncmp(m, "image/", 6) ? UI_GLYPH_IMAGE : !kstrncmp(m, "text/", 5) ? UI_GLYPH_DOC : !kstrncmp(m, "audio/", 6) || !kstrncmp(m, "video/", 6) ? UI_GLYPH_PLAY : UI_GLYPH_FILE;
}
static void draw(const mouse_t *m) {
    dlg_card(P.card);
    const char *t = P.p->title && P.p->title[0] ? P.p->title : P.p->save ? "Save as" : P.p->folder ? "Choose a folder" : P.p->many ? "Choose files" : "Choose a file";
    gfx_str_role_fit(P.card.x + PAD, P.card.y + PAD, P.card.w - 2 * PAD, t, g_theme->ink, FONT_ROLE_DISPLAY, 2, FONT_W_BOLD);
    for (u32 i = 0; i < P.nplace; i++) {
        const place_t *q = &P.place[i]; bool on = !kstrcmp(q->path, P.path), hover = rect_contains(q->r, m->x, m->y);
        if (on) gfx_rect_rounded(q->r.x, q->r.y, q->r.w, q->r.h, TK_R(12), g_theme->care);
        else if (hover) gfx_rect_rounded_blend(q->r.x, q->r.y, q->r.w, q->r.h, TK_R(12), g_theme->ink, 20);
        u32 fg = on ? g_theme->on_care : g_theme->ink;
        ui_glyph(q->icon, q->r.x + 11, q->r.y + 10, 18, fg);
        gfx_str_role(q->r.x + 40, gfx_role_label_y(q->r.y, q->r.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), q->name, fg, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    }
    ui_icon_button(P.up, UI_GLYPH_CHEVRON_U, ui_state_for(P.up, m, false, !P.dir->parent), false);
    gfx_str_role_fit(P.up.x + 44, gfx_role_label_y(P.up.y, P.up.h, FONT_ROLE_UI, 1, FONT_W_REGULAR), P.list.w - 48, P.path, g_theme->ink2, FONT_ROLE_UI, 1, FONT_W_REGULAR);
    gfx_rect_rounded(P.list.x, P.list.y, P.list.w, P.list.h, TK_R(16), g_theme->is_dark ? theme_neutral(CD_PANEL_LIST) : g_theme->raised);
    gfx_set_clip(P.list.x, P.list.y, P.list.w, P.list.h);
    for (u32 i = 0; i < P.n; i++) {
        if (!seen(i)) continue;
        const item_t *it = &P.it[i]; rect_t r = tile(i); bool on = P.sel >> i & 1, hover = rect_contains(r, m->x, m->y);
        if (on) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R(12), g_theme->care, 56);
        else if (hover) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R(12), g_theme->ink, 18);
        if (on || (i32)i == P.at) gfx_rect_rounded_outline(r.x, r.y, r.w, r.h, TK_R(12), g_theme->care);
        if (it->px) gfx_blit_argb_rounded(r.x + (r.w - it->w) / 2, r.y + 8 + (THUMB_H - it->h) / 2, it->px, it->w, it->h, it->w > 20 && it->h > 20 ? TK_R(6) : 0);
        else ui_glyph(icon_of(it->node), r.x + (r.w - 40) / 2, r.y + 8 + (THUMB_H - 40) / 2, 40, it->node->type == FS_DIR ? g_theme->care : g_theme->ink2);
        i32 room = r.w - 12, w; char nm[FS_NAME_MAX + 4]; u32 len = (u32)kstrlen(it->node->name), cut = 0;       /* too long: without its middle, as the end tells more */
        kstrcpy(nm, it->node->name);
        while ((w = gfx_str_role_width(nm, FONT_ROLE_UI, 1, FONT_W_REGULAR)) > room && len > 16 && cut < len - 14) {
            cut++;
            u32 head = (len - cut) * 2 / 5; while (head && ((u8)it->node->name[head] & 0xC0) == 0x80) head--;
            u32 tail = head + cut; while (((u8)it->node->name[tail] & 0xC0) == 0x80) tail++;
            kmemcpy(nm, it->node->name, head); kstrcpy(nm + head, "..."); kstrcpy(nm + head + 3, it->node->name + tail);
        }
        gfx_str_role_fit(r.x + (w < room ? (r.w - w) / 2 : 6), gfx_role_label_y(r.y + THUMB_H + 8, r.h - THUMB_H - 8, FONT_ROLE_UI, 1, FONT_W_REGULAR), room, nm, g_theme->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (P.p->many && it->node->type == FS_FILE && (on || hover)) {
            rect_t c = tick(r);
            gfx_circle_fill(c.x + 12, c.y + 12, 11, on ? g_theme->care : g_theme->surface);
            if (on) ui_glyph(UI_GLYPH_CHECK, c.x + 5, c.y + 5, 14, g_theme->on_care); else gfx_rect_rounded_outline(c.x + 1, c.y + 1, 22, 22, 11, g_theme->ink2);
        }
    }
    gfx_clear_clip();
    if (!P.n) gfx_str_role(P.list.x + 20, P.list.y + 20, P.hidden ? "Nothing of this kind is here" : P.p->folder ? "No folders in here" : "This folder is empty", g_theme->ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
    u32 total = (P.n + P.cols - 1) / P.cols;
    if (total > P.rows) {
        i32 room = P.list.h - 16, h = room * (i32)P.rows / (i32)total;
        gfx_rect_rounded_blend(P.list.x + P.list.w - 7, P.list.y + 8 + room * (i32)P.row / (i32)total, 4, h, 2, g_theme->ink, 90);
    }
    if (P.p->save) ui_input(P.name, &P.ti, "File name", UI_GLYPH_NONE, true);
    else if (P.p->pats && P.p->pats[0]) ui_button(P.toggle, P.all ? "Only what fits" : "Show all files", UI_BTN_SECONDARY, ui_state_for(P.toggle, m, false, false));
    bool ready = P.p->save ? P.ti.len != 0 : P.p->folder || P.sel;
    static const char *a; a = P.p->accept && P.p->accept[0] ? P.p->accept : 0;
    char ok[32]; u32 n = 0; for (const char *s = a ? a : P.p->save ? "Save" : P.p->folder ? "Choose this folder" : "Open"; *s && n < 24; s++) if (*s != '_') ok[n++] = *s;
    ok[n] = 0;
    ui_button(P.btn[0], "Cancel", UI_BTN_SECONDARY, ui_state_for(P.btn[0], m, false, false));
    ui_button(P.btn[1], ok, UI_BTN_PRIMARY, ui_state_for(P.btn[1], m, false, !ready));
}

/* ── choosing ─────────────────────────────────────────────────────────────── */
static bool add(char *out, u32 cap, const char *path) {
    u32 n = (u32)kstrlen(out), k = (u32)kstrlen(path);
    if (!k || n + k + 2 > cap) return false;
    if (n) out[n++] = '\n';
    kmemcpy(out + n, path, k + 1);
    return true;
}
static bool take(char *out, u32 cap) {                      /* true: that is the answer */
    char full[FS_PATH_MAX]; out[0] = 0;
    if (P.p->folder) return add(out, cap, P.path);
    if (P.p->save) {
        if (!P.ti.len || kstrchr(P.ti.buf, '/') || !kstrcmp(P.ti.buf, ".") || !kstrcmp(P.ti.buf, "..") || kstrlen(P.path) + P.ti.len + 2 > sizeof full) return false;
        ksprintf(full, "%s%s%s", P.path, P.path[1] ? "/" : "", P.ti.buf);
        fs_node_t *old = vfs_find(P.dir, P.ti.buf);
        if (old && old->type == FS_DIR) { enter(old); return false; }
        if (old && dialog_confirm("Replace file?", "A file with that name already exists. Replace it?", "Replace", "Cancel") != DLG_YES) return false;
        if (!old && P.dir->child_count >= FILES) { dialog_message("This folder is full", "A CareOS folder holds 32 things. Choose another one."); return false; }
        return add(out, cap, full);
    }
    bool any = false;
    for (u32 i = 0; i < P.n; i++) if (P.sel >> i & 1) { vfs_get_path(P.it[i].node, full, sizeof full); any |= add(out, cap, full); }
    return any;
}
/* The name without its ending is marked: typing replaces it. */
static void name_marked(void) { u32 c = P.ti.len; for (u32 i = 1; i < P.ti.len; i++) if (P.ti.buf[i] == '.') c = i; P.ti.cursor = c; P.ti.anchor = 0; }
static void choose(u32 i, bool more) {
    P.at = (i32)i;
    if (P.it[i].node->type != FS_FILE) return;
    if (P.p->save) { u32 n = 0; for (const char *s = P.it[i].node->name; *s && n < TEXTINPUT_MAX - 1; s++) P.ti.buf[n++] = *s; P.ti.buf[n] = 0; P.ti.len = n; name_marked(); }
    if (more && P.p->many) P.sel ^= 1u << i; else P.sel = 1u << i;
}
bool pickfile(const pick_t *p, char *out, u32 cap) {
    if (!out || !cap) return false;
    out[0] = 0;
    if (s_open) return false;
    s_open = true;
    kmemset(&P, 0, sizeof P); P.p = p; P.at = -1; P.ti.focused = true;
    if (p->save && p->name) { u32 n = 0; for (const char *s = p->name; *s && n < TEXTINPUT_MAX - 1 && n < FS_NAME_MAX - 1; s++) P.ti.buf[n++] = *s; P.ti.len = n; name_marked(); }
    places(); lay_out();
    fs_node_t *d = p->dir && p->dir[0] ? vfs_resolve_path(p->dir) : 0;
    if (!d || d->type != FS_DIR) d = P.nplace ? vfs_resolve_path(P.place[0].path) : 0;
    enter(d ? d : vfs_root());
    if (P.card.w < 40) { s_open = false; return false; }
    backdrop_t bd; dlg_backdrop_begin(&bd);
    mouse_t m; kmemset(&m, 0, sizeof m); mouse_peek(&m.x, &m.y);
    mouse_update(&m);
    bool ok = false, done = false; u32 click_ms = 0; i32 click_at = -1, wheel = 0; u32 seen_changes = vfs_changes();
    while (!done) {
        bool accept = false;
        while (keyboard_haschar() && !done) {
            char c = gui_read_key(); u8 k = (u8)c;
            if (c == 27) done = true;
            else if (c == '\n' || c == 13) {
                if (!P.p->save && P.at >= 0 && P.it[P.at].node->type == FS_DIR && !P.sel) enter(P.it[P.at].node); else accept = true;
            }
            else if (P.n && (k == KEY_NAV_UP || k == KEY_NAV_DOWN || (!P.p->save && (k == KEY_NAV_LEFT || k == KEY_NAV_RIGHT)))) {
                i32 to = P.at < 0 ? 0 : P.at + (k == KEY_NAV_UP ? -(i32)P.cols : k == KEY_NAV_DOWN ? (i32)P.cols : k == KEY_NAV_LEFT ? -1 : 1);
                if (to < 0) to = 0;
                if (to >= (i32)P.n) to = (i32)P.n - 1;
                P.sel = 0; choose((u32)to, false); show();
            }
            else if (P.p->save) textinput_key(&P.ti, c);
            else if (c == ' ' && P.at >= 0) choose((u32)P.at, true);
            else if (c == 8 && P.dir->parent) enter(P.dir->parent);
        }
        mouse_update(&m);
        u32 total = (P.n + P.cols - 1) / P.cols;
        wheel = m.scroll_delta;
        if (wheel < 0 && P.row + P.rows < total) P.row++;
        if (wheel > 0 && P.row) P.row--;
        if (m.left_clicked) {
            if (rect_contains(P.btn[0], m.x, m.y)) done = true;
            else if (rect_contains(P.btn[1], m.x, m.y)) accept = true;
            else if (rect_contains(P.up, m.x, m.y)) enter(P.dir->parent);
            else if (!P.p->save && P.p->pats && P.p->pats[0] && rect_contains(P.toggle, m.x, m.y)) { P.all = !P.all; enter(P.dir); }
            else {
                for (u32 i = 0; i < P.nplace; i++) if (rect_contains(P.place[i].r, m.x, m.y)) { enter(vfs_resolve_path(P.place[i].path)); break; }
                for (u32 i = 0; i < P.n; i++) {
                    rect_t r = tile(i);
                    if (!seen(i) || !rect_contains(P.list, m.x, m.y) || !rect_contains(r, m.x, m.y)) continue;
                    if (P.it[i].node->type == FS_DIR) { enter(P.it[i].node); break; }
                    bool twice = click_at == (i32)i && timer_ms() - click_ms < 450;
                    click_at = (i32)i; click_ms = timer_ms();
                    if (twice) { P.sel |= 1u << i; accept = true; } else choose(i, keyboard_ctrl_held() || keyboard_shift_held() || rect_contains(tick(r), m.x, m.y));
                    break;
                }
            }
        }
        if (accept && vfs_changes() == seen_changes && take(out, cap)) ok = done = true;      /* what was clicked may be gone: see below first */
        if (!done && p->over && p->over()) done = true;
        if (done) break;
        if (vfs_changes() != seen_changes) {                /* something came or went: a node may be gone */
            seen_changes = vfs_changes();
            char was[FS_PATH_MAX]; kstrcpy(was, P.path); fs_node_t *f = vfs_resolve_path(was);
            if (f != P.dir || !f || f->type != FS_DIR) enter(f && f->type == FS_DIR ? f : vfs_resolve_path(P.place[0].path));
            else { char names[FS_NAME_MAX] = ""; u32 row = P.row; if (P.at >= 0 && P.sel == 1u << P.at) kstrcpy(names, P.it[P.at].node->name); enter(f); P.row = row; for (u32 i = 0; names[0] && i < P.n; i++) if (!kstrcmp(P.it[i].node->name, names)) choose(i, false); }
        }
        thumb();
        dlg_backdrop_draw(&bd);
        draw(&m);
        session_frame_end(&m);
    }
    forget();
    dlg_backdrop_end(&bd);
    s_open = false;
    return ok;
}
#ifdef CAREOS_QA_WL
bool pickfile_qa(const char *what, rect_t *r) {
    if (!s_open || !*what) return s_open;
    if (!kstrcmp(what, "ok")) { *r = P.btn[1]; return true; }
    if (!kstrcmp(what, "cancel")) { *r = P.btn[0]; return true; }
    if (what[0] == '#') { u32 i = (u32)(what[1] - '0'), k = 0; while (k < P.n && P.it[k].node->type == FS_DIR) k++; if (k + i < P.n && seen(k + i)) { *r = tile(k + i); return true; } return false; }     /* the nth file */
    for (u32 i = 0; i < P.nplace; i++) if (!kstrcmp(P.place[i].name, what)) { *r = P.place[i].r; return true; }
    for (u32 i = 0; i < P.n; i++) if (seen(i) && !kstrcmp(P.it[i].node->name, what)) { *r = tile(i); return true; }
    return false;
}
#endif
