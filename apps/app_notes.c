/* CareOS v9 -- apps/app_notes.c -- Notes (v10, Phase 3 spec §5)
 *
 * Three panes over ~/Notes: folders (subdirectories, All notes, Pinned),
 * the note list (search, title + first line), and the editor. Notes are
 * plain .md files (apps/notes_md.c), so the Editor opens them too.
 *
 * The editor is a live preview: every line is drawn styled (title,
 * headings, checkboxes, quotes, bullets, **bold**, *italic*) except the
 * line with the caret, which shows its Markdown source for editing.
 * Changes save on their own after a short pause, when switching notes and
 * when the window closes. */
#include "apps_common.h"
#include "../gui/textglue.h"
#include "ui.h"
#include "notes_md.h"
#include "drafts.h"

#define NOTES_MAX    64
#define NFOLD_MAX    12
#define NPATH        96
#define NHITS        96

enum {
    NA_NONE = 0, NA_FOLDER, NA_NOTE, NA_SEARCH, NA_NEW_NOTE, NA_NEW_FOLDER, NA_BOLD,
    NA_ITALIC, NA_HEAD, NA_CHECKLIST, NA_PIN, NA_DELETE, NA_CHECKBOX, NA_LINE, NA_EDITOR
};
typedef struct { rect_t r; u8 act; i32 arg; } nhit_t;

typedef struct {
    char path[NPATH];
    char title[48];
    char snippet[72];
    i8   folder;          /* -1 = top level of ~/Notes */
    bool pinned;
} note_t;

typedef struct {
    note_t notes[NOTES_MAX]; u32 nnotes;
    char   folders[NFOLD_MAX][32]; u32 fcount[NFOLD_MAX]; u32 nfolders;
    u32    npinned;
    i32    sel_folder;     /* -1 all, -2 pinned, else folder index */
    char   open[NPATH];    /* path of the note in the editor ("" none) */
    bool   dirty; u32 dirty_ms;
    char   search[40]; u32 search_len;
    u8     focus;          /* 0 editor, 1 search, 2 new-folder name */
    char   fname[32]; u32 fname_len;
    bool   del_armed; u32 del_ms;
    i32    scroll_px, content_h, view_h;
    i32    caret_y, caret_h;  /* last drawn caret (view coordinates) */
    bool   follow_caret;
    nhit_t hits[NHITS]; u32 nhits;
    i32    line_y[256]; u32 line_off[256]; u32 nlines;   /* logical lines as drawn */
    u32    restored_ms;    /* when a draft was put back ("Restored unsaved changes") */
    bool   from_draft;     /* the open text came from a draft not yet saved */
    i32    ex, ew;         /* text column as last drawn */
    bool   sel_drag;       /* left button held after a press in the text */
} nstate_t;

static nstate_t *nst(window_t *w) {
    if (!w->app_state) {
        nstate_t *s = (nstate_t *)kmalloc(sizeof(nstate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        s->sel_folder = -1;
        w->app_state = s;
    }
    return (nstate_t *)w->app_state;
}
static void hit(nstate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < NHITS) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

#include "tokens.h"
/* -- Palette ------------------------------------------------------------------- */
typedef struct { u32 body, side, line, ink, ink2, muted, sel, field, honey, quote, quote_ink; bool dark; } npal_t;
static npal_t npal(void) {
    npal_t p;                       /* CareOS Next: the Flow accent, not a colour of its own */
    p.dark = g_theme->is_dark;
    p.body = g_theme->window_body; p.side = g_theme->pane;
    p.line = g_theme->line;
    p.ink = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->tx3;
    p.honey = g_theme->ac;
    p.sel = g_theme->ac_soft;
    p.field = g_theme->field;
    p.quote = g_theme->card;
    p.quote_ink = g_theme->ink2;
    return p;
}

/* -- Files on disk ----------------------------------------------------------- */
static void notes_root(char *out) { app_home_path(out); kstrcat(out, "/Notes"); }

/* ~/Notes, created on demand (and the home folder for accounts without
 * one, as the old Notes did). On first creation an old ~/notes.txt is
 * copied in as "Notes.md". */
static fs_node_t *notes_root_dir(bool create) {
    char root[NPATH]; notes_root(root);
    fs_node_t *d = vfs_resolve_path(root);
    if (d || !create) return d;
    char home[NPATH]; app_home_path(home);
    fs_node_t *h = vfs_resolve_path(home);
    if (!h && user_current_uid() != 0) {
        fs_node_t *hr = vfs_resolve_path("/home");
        if (hr) h = vfs_mkdir(hr, user_current_name());
    }
    if (!h) return NULL;
    d = vfs_mkdir(h, "Notes");
    if (d) {
        fs_node_t *old = vfs_find(h, "notes.txt");
        if (old && old->size) {
            fs_node_t *nf = vfs_mkfile(d, "Notes.md");
            if (nf) vfs_write(nf, vfs_file_str(old), old->size);
        }
    }
    return d;
}

static bool is_md(const char *name) {
    u32 n = (u32)kstrlen(name);
    return n > 3 && !kstrcmp(name + n - 3, ".md");
}

/* Pinned notes: relative paths, one per line, in ~/Notes/.pinned. */
static bool pinned_has(const char *pins, const char *rel) {
    u32 rl = (u32)kstrlen(rel);
    for (const char *p = pins; *p;) {
        const char *e = p; while (*e && *e != '\n') e++;
        if ((u32)(e - p) == rl && !kstrncmp(p, rel, rl)) return true;
        p = *e ? e + 1 : e;
    }
    return false;
}

static const char *rel_path(const char *path) {
    char root[NPATH]; notes_root(root);
    u32 rl = (u32)kstrlen(root);
    return (!kstrncmp(path, root, rl) && path[rl] == '/') ? path + rl + 1 : path;
}

static void add_note(nstate_t *s, fs_node_t *f, i8 folder, const char *pins) {
    if (s->nnotes >= NOTES_MAX) return;
    note_t *n = &s->notes[s->nnotes++];
    vfs_get_path(f, n->path, NPATH);
    const char *t = vfs_file_str(f);
    notes_title(t, f->size, n->title, sizeof n->title);
    notes_snippet(t, f->size, n->snippet, sizeof n->snippet);
    n->folder = folder;
    n->pinned = pinned_has(pins, rel_path(n->path));
    if (n->pinned) s->npinned++;
}

static void notes_scan(nstate_t *s) {
    s->nnotes = 0; s->nfolders = 0; s->npinned = 0;
    fs_node_t *root = notes_root_dir(false);
    if (!root) return;
    char rp[NPATH]; vfs_get_path(root, rp, sizeof rp);
    vfs_resolve_path(rp);                                   /* load ext2 children */
    fs_node_t *pf = vfs_find(root, ".pinned");
    const char *pins = pf ? vfs_file_str(pf) : "";
    for (u32 i = 0; i < root->child_count; i++) {
        fs_node_t *c = root->children[i];
        if (c->name[0] == '.') continue;
        if (c->type == FS_DIR && s->nfolders < NFOLD_MAX) {
            u32 fi = s->nfolders++;
            kstrncpy(s->folders[fi], c->name, 31); s->folders[fi][31] = '\0';
            s->fcount[fi] = 0;
            char cp[NPATH]; vfs_get_path(c, cp, sizeof cp); vfs_resolve_path(cp);
            for (u32 j = 0; j < c->child_count; j++) {
                fs_node_t *f = c->children[j];
                if (f->type == FS_FILE && is_md(f->name)) { add_note(s, f, (i8)fi, pins); s->fcount[fi]++; }
            }
        } else if (c->type == FS_FILE && is_md(c->name)) add_note(s, c, -1, pins);
    }
}

static void pinned_toggle(nstate_t *s, const char *path) {
    fs_node_t *root = notes_root_dir(true);
    if (!root) return;
    fs_node_t *pf = vfs_find(root, ".pinned");
    if (!pf) pf = vfs_mkfile(root, ".pinned");
    if (!pf) return;
    const char *rel = rel_path(path);
    const char *old = vfs_file_str(pf);
    char out[1024]; u32 o = 0;
    bool had = pinned_has(old, rel);
    for (const char *p = old; *p;) {                      /* copy all but rel */
        const char *e = p; while (*e && *e != '\n') e++;
        u32 n = (u32)(e - p);
        if (n && !(n == kstrlen(rel) && !kstrncmp(p, rel, n)) && o + n + 2 < sizeof out) {
            kmemcpy(out + o, p, n); o += n; out[o++] = '\n';
        }
        p = *e ? e + 1 : e;
    }
    if (!had) { u32 n = (u32)kstrlen(rel); if (o + n + 2 < sizeof out) { kmemcpy(out + o, rel, n); o += n; out[o++] = '\n'; } }
    vfs_write(pf, out, o);
    notes_scan(s);
}

/* -- Open / save ------------------------------------------------------------- */
static void note_save(window_t *w, nstate_t *s) {
    if (!s->open[0] || !s->dirty) return;
    fs_node_t *f = vfs_resolve_path(s->open);
    if (!f || vfs_write_atomic(f, w->text_buf, w->text_len) < 0) {
        notify_push("Notes", "Couldn't save the note -- is the disk full?", g_theme->error);
        return;
    }
    s->dirty = false;
    if (s->from_draft) { s->from_draft = false; draft_clear("notes"); }   /* the note itself holds it now */
    /* Keep the file named after the title, when that name is free. */
    char title[48], name[48];
    notes_title(w->text_buf, w->text_len, title, sizeof title);
    notes_file_name(title, name, sizeof name);
    if (kstrcmp(f->name, name) && f->parent && !vfs_find(f->parent, name) && vfs_rename(f, name) == 0)
        vfs_get_path(f, s->open, NPATH);
    notes_scan(s);
}

static void notes_undo_reset(window_t *w);
static void note_open(window_t *w, nstate_t *s, const char *path) {
    note_save(w, s);
    fs_node_t *f = vfs_resolve_path(path);
    if (!f) return;
    kstrncpy(s->open, path, NPATH - 1); s->open[NPATH - 1] = '\0';
    win_clear(w);
    if (f->size) win_append(w, vfs_file_str(f));
    w->cursor_pos = w->text_len;
    notes_undo_reset(w);
    s->scroll_px = 0; s->dirty = false; s->del_armed = false;
    s->focus = 0;
    s->follow_caret = true;
}

static void note_new(window_t *w, nstate_t *s) {
    note_save(w, s);
    fs_node_t *root = notes_root_dir(true);
    if (!root) { notify_push("Notes", "Notes needs a home folder to save into", g_theme->error); return; }
    fs_node_t *dir = root;
    if (s->sel_folder >= 0 && (u32)s->sel_folder < s->nfolders) {
        fs_node_t *d = vfs_find(root, s->folders[s->sel_folder]);
        if (d) dir = d;
    }
    char name[32];
    for (u32 i = 1; i < 100; i++) {
        kstrcpy(name, "Untitled");
        if (i > 1) { char b[6]; kstrcat(name, " "); kutoa(i, b, 10); kstrcat(name, b); }
        kstrcat(name, ".md");
        if (!vfs_find(dir, name)) break;
    }
    fs_node_t *f = vfs_mkfile(dir, name);
    if (!f) { notify_push("Notes", "Couldn't create a note here", g_theme->error); return; }
    const char *tmpl = "# New note\n\n";
    vfs_write(f, tmpl, (u32)kstrlen(tmpl));
    char path[NPATH]; vfs_get_path(f, path, sizeof path);
    notes_scan(s);
    note_open(w, s, path);
    w->cursor_pos = 2;                                    /* on the title */
}

/* -- Text editing --------------------------------------------------------------- */
static u32 line_start(window_t *w, u32 i) { while (i > 0 && w->text_buf[i - 1] != '\n') i--; return i; }
static u32 line_end_at(window_t *w, u32 i) { while (i < w->text_len && w->text_buf[i] != '\n') i++; return i; }

static void notes_touched(nstate_t *s) { s->dirty = true; s->dirty_ms = timer_ms(); s->follow_caret = true; }
/* Text changed without the engine: its undo steps no longer fit. */
static void notes_undo_reset(window_t *w) {
    if (w->undo) tedit_undo_clear(w->undo);
    w->sel_anchor = w->cursor_pos > w->text_len ? w->text_len : w->cursor_pos;
}
static void ed_insert(window_t *w, nstate_t *s, const char *t, u32 n) {
    tedit_t te = win_tedit(w, true);
    if (tedit_insert(&te, t, n)) notes_touched(s);
    win_tedit_store(w, &te);
}
static void ed_erase(window_t *w, nstate_t *s, u32 at, u32 n) {
    tedit_t te = win_tedit(w, true);
    tedit_set_caret(&te, at, false); tedit_set_caret(&te, at + n, true);
    if (tedit_delete_sel(&te)) notes_touched(s);
    win_tedit_store(w, &te);
}
static void ed_toggle_prefix(window_t *w, nstate_t *s, const char *prefix) {
    u32 ls = line_start(w, w->cursor_pos);
    u32 pl = (u32)kstrlen(prefix);
    if (!win_reserve(w, w->text_len + pl + 1)) return;
    u32 before = w->text_len;
    w->text_len = notes_toggle_prefix(w->text_buf, w->text_len, w->text_cap, ls, prefix);
    if (w->text_len > before) w->cursor_pos += pl;
    else if (w->text_len < before) w->cursor_pos = w->cursor_pos >= ls + pl ? w->cursor_pos - pl : ls;
    s->dirty = true; s->dirty_ms = timer_ms();
    notes_undo_reset(w);
}

/* -- Styled line layout ----------------------------------------------------------
 * Lays out text[0..n) word by word inside maxw. style_spans == false draws
 * it as plain source (the caret line). When caret >= 0 its position is
 * reported through cx/cy. Returns the height used. */
typedef struct {
    u32 slot; font_role_t role; u32 col, bold_col, italic_col; bool strike, draw; i32 gap;
    i32 sel_a, sel_b;      /* selection inside this text (sel_a < sel_b), drawn behind it */
    i32 qx, qy; i32 *qpos; /* when qpos: the offset nearest (qx, qy) */
} lstyle_t;

/* The boundary in t[i..j) nearest to px, for a word drawn at x. */
static u32 near_in_word(const char *t, u32 i, u32 j, i32 x, i32 px, const lstyle_t *st, font_weight_t wt) {
    u32 best = i; i32 bd = px > x ? px - x : x - px;
    for (u32 c = i + 1; c <= j; c++) {
        i32 cx = x + gfx_str_role_width_n(t + i, c - i, st->role, st->slot, wt);
        i32 d = px > cx ? px - cx : cx - px;
        if (d < bd) { bd = d; best = c; }
    }
    return best;
}

static i32 layout_text(const char *t, u32 n, bool spans, const lstyle_t *st, i32 x0, i32 y0, i32 maxw,
                       i32 caret, i32 *cx, i32 *cy) {
    nspan_t sp[24]; u32 ns;
    if (spans) { ns = notes_spans(t, n, sp, 24); if (ns > 24) ns = 24; }
    else { sp[0].start = 0; sp[0].len = (u16)n; sp[0].style = 0; ns = n ? 1 : 0; }
    i32 lhp = gfx_role_line_h(st->role, st->slot) + st->gap;
    i32 x = x0, y = y0;
    if (caret == 0 && cx) { *cx = x; *cy = y; }
    bool q = st->qpos != NULL, qdone = false;
    if (q && st->qy < y0) { *st->qpos = 0; qdone = true; }
    for (u32 k = 0; k < ns; k++) {
        font_weight_t wt = (sp[k].style & NS_BOLD) ? FONT_W_BOLD : FONT_W_REGULAR;
        u32 col = (sp[k].style & NS_BOLD) ? st->bold_col : (sp[k].style & NS_ITALIC) ? st->italic_col : st->col;
        u32 i = sp[k].start, end = sp[k].start + sp[k].len;
        while (i < end) {
            u32 j = i;
            while (j < end && t[j] != ' ') j++;
            while (j < end && t[j] == ' ') j++;               /* word + its spaces */
            i32 ww = gfx_str_role_width_n(t + i, j - i, st->role, st->slot, wt);
            i32 wword = gfx_str_role_width_n(t + i, j - i - (t[j - 1] == ' ' ? 1 : 0), st->role, st->slot, wt);
            if (x > x0 && x + wword > x0 + maxw) {
                if (q && !qdone && st->qy < y + lhp) { *st->qpos = (i32)i; qdone = true; }   /* right of a wrapped row */
                x = x0; y += lhp;
            }
            if (st->draw && st->sel_b > st->sel_a && st->sel_a < (i32)j && st->sel_b > (i32)i) {
                u32 a = st->sel_a > (i32)i ? (u32)st->sel_a : i, b = st->sel_b < (i32)j ? (u32)st->sel_b : j;
                i32 bx0 = x + gfx_str_role_width_n(t + i, a - i, st->role, st->slot, wt);
                i32 bx1 = x + gfx_str_role_width_n(t + i, b - i, st->role, st->slot, wt);
                text_sel_band(bx0, bx1, y - 1, lhp - st->gap + 2);
            }
            if (q && !qdone && st->qy >= y && st->qy < y + lhp && (st->qx < x + ww || (j >= end && k + 1 == ns))) {
                *st->qpos = (i32)near_in_word(t, i, j, x, st->qx, st, wt); qdone = true;
            }
            if (st->draw) {
                char buf[128]; u32 m = j - i < 127 ? j - i : 127;
                kmemcpy(buf, t + i, m); buf[m] = '\0';
                gfx_str_role(x, y, buf, col, st->role, st->slot, wt);
                if (st->strike) gfx_hline(x, y + gfx_role_line_h(st->role, st->slot) / 2 + 1, wword, col);
            }
            if (cx && caret > (i32)i && caret <= (i32)j) {
                *cx = x + gfx_str_role_width_n(t + i, (u32)caret - i, st->role, st->slot, wt);
                *cy = y;
            }
            x += ww; i = j;
        }
    }
    if (st->draw && st->sel_b > (i32)n && st->sel_a <= (i32)n) text_sel_band(x, x + 8, y - 1, lhp - st->gap + 2);   /* the newline */
    if (q && !qdone) *st->qpos = (i32)n;
    return y - y0 + lhp;
}

/* -- Panes ----------------------------------------------------------------------------- */
static bool note_visible(const nstate_t *s, const note_t *n) {
    if (s->sel_folder == -2 && !n->pinned) return false;
    if (s->sel_folder >= 0 && n->folder != s->sel_folder) return false;
    if (!s->search_len) return true;
    const char *q = s->search;
    for (u32 k = 0; k < 2; k++) {
        const char *hay = k == 0 ? n->title : n->snippet;
        for (; *hay; hay++) {
            u32 i = 0;
            while (q[i] && hay[i]) {
                char a = hay[i], b = q[i];
                if (a >= 'A' && a <= 'Z') a += 32;
                if (b >= 'A' && b <= 'Z') b += 32;
                if (a != b) break;
                i++;
            }
            if (!q[i]) return true;
        }
    }
    return false;
}

/* The canvas Notes sidebar (".side" 190 px): a "Notes" label with a + button,
 * then the notes (".nitem": 9 / 10 padding, 9 radius, 13 semibold title over
 * a 12 px line in --tx3). The search field appears with Ctrl+F; folders and
 * Pinned are listed under the notes once there are any. */
static void notes_side(nstate_t *s, const npal_t *p, i32 x, i32 y, i32 w, i32 h) {
    gfx_rect(x, y, w, h, p->side);
    gfx_vline(x + w, y, h, p->line);
    i32 mx, my; wm_pointer(&mx, &my);
    i32 ix = x + 8, iw = w - 16, iy = y + 10;
    /* header: padding 2 4 6 10 */
    rect_t nb = rect_make(ix + iw - 4 - TK_IB, iy + 2, TK_IB, TK_IB);
    ui_label(ix + 10, gfx_role_label_y(nb.y, TK_IB, FONT_ROLE_UI, 0, FONT_W_BOLD), "Notes");
    ui_icon_button(nb, UI_GLYPH_PLUS, rect_contains(nb, mx, my) ? UI_HOVER : UI_NORMAL, false);
    hit(s, nb, NA_NEW_NOTE, 0);
    iy += 2 + TK_IB + 6;
    if (s->focus == 1 || s->search_len) {
        rect_t sr = rect_make(ix, iy, iw, TK_BTN_SM_H);
        ui_field_frame(sr, TK_R_CONTROL, s->focus == 1);
        i32 ty = gfx_role_label_y(sr.y, sr.h, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (s->search_len) gfx_str_role_fit(sr.x + 12, ty, sr.w - 24, s->search, p->ink, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        else gfx_str_role_fit(sr.x + 12, ty, sr.w - 24, "Search notes", p->muted, FONT_ROLE_UI, 1, FONT_W_REGULAR);
        if (s->focus == 1 && ((timer_ms() / 500) & 1) == 0) {
            i32 cxp = sr.x + 12 + (s->search_len ? gfx_str_role_width(s->search, FONT_ROLE_UI, 1, FONT_W_REGULAR) : 0);
            if (cxp < sr.x + sr.w - 8) gfx_rect(cxp, ty + 1, 2, lh(1) - 2, g_theme->ac);
        }
        hit(s, sr, NA_SEARCH, 0);
        iy += TK_BTN_SM_H + 8;
    }

    /* folders section at the bottom (only when there is something to pick) */
    bool fold = s->nfolders || s->npinned || s->sel_folder != -1 || s->focus == 2;
    u32 nrows = fold ? 2 + s->nfolders : 0;
    i32 fh = fold ? 6 + lh(0) + 4 + (i32)nrows * (TK_ROW_H + 2) + 4 : 0;
    i32 list_bottom = y + h - 10 - fh;

    u32 shown = 0;
    i32 ch = 9 + lh(1) + 2 + lh(0) + 9;
    gfx_set_clip(x, iy, w, list_bottom - iy);
    for (u32 i = 0; i < s->nnotes && iy < list_bottom; i++) {
        const note_t *n = &s->notes[i];
        if (!note_visible(s, n)) continue;
        shown++;
        bool on = !kstrcmp(n->path, s->open);
        rect_t r = rect_make(ix, iy, iw, ch);
        if (on) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_BUTTON, p->sel);
        else if (rect_contains(r, mx, my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_BUTTON, g_theme->hover);
        i32 tx = ix + 10, tw = iw - 20;
        if (n->pinned) { ui_glyph(UI_GLYPH_STAR, ix + iw - 22, iy + 10, 12, g_theme->ac_tx); tw -= 16; }
        gfx_str_role_fit(tx, iy + 9, tw, n->title, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(tx, iy + 9 + lh(1) + 2, iw - 20, n->snippet[0] ? n->snippet : "No more text", p->muted,
                         FONT_ROLE_UI, 0, FONT_W_REGULAR);
        hit(s, r, NA_NOTE, (i32)i);
        iy += ch + 2;
    }
    gfx_clear_clip();
    if (!shown) {
        const char *a = s->search_len ? "No notes match." : s->sel_folder == -2 ? "Nothing pinned yet." : "No notes yet.";
        const char *b = s->search_len ? "Try another word." : s->sel_folder == -2 ? "Pin a note from the bar below it." : "Press + to write one.";
        gfx_str_role_fit(ix + 10, iy + 8, iw - 20, a, p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        gfx_str_role_fit(ix + 10, iy + 8 + lh(1) + 2, iw - 20, b, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    if (fold) {
        i32 fy = list_bottom;
        gfx_hline(ix + 6, fy, iw - 12, p->line);
        ui_label(ix + 10, fy + 6, "Folders");
        fy += 6 + lh(0) + 4;
        char num[12];
        for (u32 i = 0; i < nrows; i++) {
            const char *label; u32 count; i32 id; ui_glyph_t g;
            if (i == 0) { label = "All notes"; count = s->nnotes; id = -1; g = UI_GLYPH_DOC; }
            else if (i == nrows - 1) { label = "Pinned"; count = s->npinned; id = -2; g = UI_GLYPH_STAR; }
            else { label = s->folders[i - 1]; count = s->fcount[i - 1]; id = (i32)(i - 1); g = UI_GLYPH_FOLDER; }
            rect_t r = rect_make(ix, fy, iw, TK_ROW_H);
            ui_row(r, g, label, rect_contains(r, mx, my), id == s->sel_folder, p->side);
            kutoa(count, num, 10);
            gfx_str_role(ix + iw - 10 - gfx_str_role_width(num, FONT_ROLE_UI, 0, FONT_W_REGULAR), gfx_role_label_y(fy, TK_ROW_H, FONT_ROLE_UI, 0, FONT_W_REGULAR), num,
                         p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
            hit(s, r, NA_FOLDER, id);
            fy += TK_ROW_H + 2;
        }
    }
}

/* Canvas Notes status bar (".sbar"): word count, then a dot and "Saved".
 * Pin and Delete sit here as quiet icon buttons (the canvas has no
 * formatting bar; Markdown is typed, Ctrl+B for bold). */
static void notes_sbar(window_t *w, nstate_t *s, const npal_t *p, i32 x, i32 y, i32 wd) {
    i32 h = TK_SBAR_H;
    gfx_hline(x, y, wd, p->line);
    i32 mx, my; wm_pointer(&mx, &my);
    u32 words = 0; bool in = false;
    for (u32 i = 0; i < w->text_len; i++) {
        char c = w->text_buf[i];
        bool sp = c == ' ' || c == '\n' || c == '\t';
        if (!sp && !in) words++;
        in = !sp;
    }
    char wc[32]; ksprintf(wc, "%u %s", words, words == 1 ? "word" : "words");
    i32 ty = gfx_role_label_y(y, h, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role(x + 12, ty, wc, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    bool restored = s->restored_ms && timer_ms() - s->restored_ms < 12000;
    const char *st = restored ? "Restored unsaved changes" : s->dirty ? "Editing" : "Saved";
    i32 sw = gfx_str_role_width(st, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    i32 rx = x + wd - 12 - sw;
    gfx_str_role(rx, ty, st, p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_circle_fill(rx - 6 - 3, y + h / 2, 3, s->dirty ? g_theme->warning : g_theme->success);
    rx -= 6 + 7 + 14;
    /* delete (armed: "Delete?") and pin */
    bool armed = s->del_armed && timer_ms() - s->del_ms < 3000;
    if (!armed) s->del_armed = false;
    if (armed) {
        i32 dw = gfx_str_role_width("Delete?", FONT_ROLE_UI, 0, FONT_W_BOLD) + 16;
        rx -= dw;
        gfx_rect_rounded(rx, y + 3, dw, h - 6, TK_R(6), g_theme->error);
        gfx_str_role(rx + 8, ty, "Delete?", CD_WHITE, FONT_ROLE_UI, 0, FONT_W_BOLD);
        hit(s, rect_make(rx, y, dw, h), NA_DELETE, 0);
    } else {
        rx -= 24;
        rect_t r = rect_make(rx, y + 2, 24, h - 4);
        if (rect_contains(r, mx, my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(6), g_theme->hover);
        ui_glyph(UI_GLYPH_TRASH, rx + 5, y + (h - 14) / 2, 14, p->ink2);
        hit(s, r, NA_DELETE, 0);
    }
    bool pinned = false;
    for (u32 i = 0; i < s->nnotes; i++) if (!kstrcmp(s->notes[i].path, s->open)) pinned = s->notes[i].pinned;
    rx -= 4 + 24;
    rect_t r = rect_make(rx, y + 2, 24, h - 4);
    if (rect_contains(r, mx, my)) gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R(6), g_theme->hover);
    ui_glyph(UI_GLYPH_STAR, rx + 5, y + (h - 14) / 2, 14, pinned ? g_theme->ac_tx : p->ink2);
    hit(s, r, NA_PIN, 0);
}

static void editor_pane(window_t *w, nstate_t *s, const npal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    /* canvas ".ntext": padding 22 / 28, 15 px, line height 1.65 */
    i32 padx = 28;
    i32 ex = x + padx, ew = wd - 2 * padx;
    if (ew > 720) ew = 720;
    if (!s->open[0]) {
        const char *a = s->nnotes ? "Pick a note, or start a new one." : "Your notes live here.";
        i32 tw = gfx_str_role_width(a, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        gfx_str_role(x + (wd - tw) / 2, y + h / 2 - 50, a, p->ink, FONT_ROLE_DISPLAY, 1, FONT_W_BOLD);
        const char *b = "They're saved as .md files in ~/Notes.";
        tw = gfx_str_role_width(b, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        gfx_str_role(x + (wd - tw) / 2, y + h / 2 - 10, b, p->muted, FONT_ROLE_UI, 2, FONT_W_REGULAR);
        i32 bw = gfx_str_role_width("New note", FONT_ROLE_UI, 2, FONT_W_BOLD) + 36;
        rect_t r = rect_make(x + (wd - bw) / 2, y + h / 2 + 24, bw, 42);
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_BUTTON, p->honey);
        gfx_str_role(r.x + 18, gfx_role_label_y(r.y, 42, FONT_ROLE_UI, 2, FONT_W_BOLD), "New note", g_theme->ac_ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        hit(s, r, NA_NEW_NOTE, 0);
        return;
    }
    i32 ty = y;
    /* Body */
    i32 top = ty + 22, bottom = y + h - 8;
    s->view_h = bottom - top;
    if (s->scroll_px > s->content_h - s->view_h + 40) s->scroll_px = s->content_h - s->view_h + 40;
    if (s->scroll_px < 0) s->scroll_px = 0;
    gfx_set_clip(x, top, wd, bottom - top);
    hit(s, rect_make(x, top, wd, bottom - top), NA_EDITOR, 0);
    u32 caret = w->cursor_pos > w->text_len ? w->text_len : w->cursor_pos;
    u32 cl = line_start(w, caret);
    u32 anc = w->sel_anchor > w->text_len ? w->text_len : w->sel_anchor;
    u32 sa = anc < caret ? anc : caret, sb = anc < caret ? caret : anc;
    s->ex = ex; s->ew = ew;
    i32 cy = top - s->scroll_px;
    i32 caret_x = -1, caret_y = 0, caret_h = lh(2);
    s->nlines = 0;
    u32 i = 0;
    bool first_line = true;
    for (;;) {
        u32 e = line_end_at(w, i);
        const char *t = w->text_buf + i;
        u32 n = e - i, off = 0;
        nl_kind_t k = notes_line_kind(t, n, &off);
        bool raw = i == cl || (sb > sa && sa <= e && sb > i); /* caret line and selected lines: source */
        if (s->nlines < 256) { s->line_y[s->nlines] = cy; s->line_off[s->nlines] = i; s->nlines++; }
        i32 gap = 25 - lh(2); if (gap < 2) gap = 2;
        lstyle_t st = { 2, FONT_ROLE_UI, p->ink, p->ink, p->ink2, false, true, gap };
        i32 lx = ex, lw = ew, hgt;
        i32 ccx = -1, ccy = 0;
        i32 rel_caret = raw ? (i32)(caret - i) : -1;
        if (k == NL_H1) { st.role = FONT_ROLE_DISPLAY; st.slot = 1; st.col = p->ink; st.bold_col = p->ink; st.gap = 6; }
        else if (k == NL_H2) { st.slot = 3; st.col = p->ink; st.gap = 6; }
        if (raw) {
            if (k != NL_H1 && k != NL_H2) st.col = p->ink;
            if (sb > sa) { st.sel_a = (i32)sa - (i32)i; st.sel_b = (i32)sb - (i32)i; }
            hgt = layout_text(t, n, false, &st, lx, cy, lw, rel_caret, &ccx, &ccy);
            caret_h = gfx_role_line_h(st.role, st.slot);
        } else if (k == NL_BLANK) {
            hgt = lh(2) / 2 + 4;
        } else if (k == NL_CHECK || k == NL_CHECKED) {
            bool on = k == NL_CHECKED;
            i32 by = cy + (lh(2) - 18) / 2 + 1;
            if (on) { gfx_rect_rounded(lx, by, 18, 18, TK_R(5), p->honey); ui_glyph(UI_GLYPH_CHECK, lx + 2, by + 2, 14, g_theme->ac_ink); }
            else { gfx_rect_rounded_outline(lx, by, 18, 18, TK_R(5), p->muted); gfx_rect_rounded_outline(lx + 1, by + 1, 16, 16, 4, p->muted); }
            hit(s, rect_make(lx - 4, by - 4, 28, 28), NA_CHECKBOX, (i32)i);
            if (on) { st.col = st.bold_col = st.italic_col = p->muted; st.strike = true; }
            hgt = layout_text(t + off, n - off, true, &st, lx + 28, cy, lw - 28, -1, NULL, NULL);
        } else if (k == NL_QUOTE) {
            st.col = st.bold_col = st.italic_col = p->quote_ink; st.slot = 2;
            lstyle_t ms = st; ms.draw = false;
            i32 qh = layout_text(t + off, n - off, true, &ms, lx + 18, cy + 14, lw - 36, -1, NULL, NULL) + 28 - 8;
            gfx_rect_rounded(lx, cy + 4, lw, qh, TK_R_TILE, p->quote);
            layout_text(t + off, n - off, true, &st, lx + 18, cy + 4 + 14, lw - 36, -1, NULL, NULL);
            hgt = qh + 12;
        } else if (k == NL_BULLET) {
            gfx_circle_fill(lx + 6, cy + lh(2) / 2 + 1, 3, p->ink2);
            hgt = layout_text(t + off, n - off, true, &st, lx + 22, cy, lw - 22, -1, NULL, NULL);
        } else {
            hgt = layout_text(t + off, n - off, true, &st, lx, cy, lw, -1, NULL, NULL);
        }
        if (k == NL_H1 && first_line) hgt += 4;
        if (k != NL_BLANK) first_line = false;
        if (raw && ccx >= 0) { caret_x = ccx; caret_y = ccy; }
        hit(s, rect_make(x, cy, wd, hgt), NA_LINE, (i32)i);
        cy += hgt + 4;
        if (e >= w->text_len) break;
        i = e + 1;
    }
    s->content_h = cy + s->scroll_px - top;
    if (caret_x >= 0 && w->focused && s->focus == 0 && ((timer_ms() / 500) & 1) == 0)
        gfx_rect(caret_x, caret_y, 2, caret_h, p->honey);
    gfx_clear_clip();
    /* keep the caret in view after typing or moving */
    if (s->follow_caret && caret_x >= 0) {
        if (caret_y < top) s->scroll_px -= top - caret_y + 8;
        else if (caret_y + caret_h > bottom) s->scroll_px += caret_y + caret_h - bottom + 8;
        s->follow_caret = false;
    }
    /* autosave after a pause */
    if (s->dirty && timer_ms() - s->dirty_ms > 2000) note_save(w, s);
}

/* -- Entry points ------------------------------------------------------------------- */
void app_notes_init(window_t *w){
    win_clear(w);
    w->cursor_pos = 0;
    nstate_t *s = nst(w);
    if (!s) return;
    notes_scan(s);
    if (s->nnotes) note_open(w, s, s->notes[0].path);
    /* Unsaved text kept when Notes last quit unexpectedly: put it back in its
     * note, marked unsaved, so the next autosave writes it. */
    draft_doc_t d[1]; char paths[1][DRAFT_PATH_MAX]; char *hold = NULL;
    if (draft_read("notes", d, 1, paths, &hold) == 1) {
        fs_node_t *f = d[0].path[0] ? vfs_resolve_path(d[0].path) : NULL;
        if (f && f->type == FS_FILE && d[0].len + 1 <= WIN_TEXT_MAX && win_reserve(w, d[0].len + 1)) {
            if (kstrcmp(s->open, d[0].path)) note_open(w, s, d[0].path);
            kmemcpy(w->text_buf, d[0].text, d[0].len);
            w->text_len = d[0].len; w->text_buf[w->text_len] = '\0';
            w->cursor_pos = w->text_len;
            s->dirty = true; s->dirty_ms = timer_ms();
            s->from_draft = true; s->restored_ms = timer_ms();
            s->follow_caret = true;
        } else draft_clear("notes");          /* its note is gone: nothing to put it in */
    }
    if (hold) kfree(hold);
}

/* After a crash (gui/appguard.c): keep the open note's unsaved text. */
bool app_notes_salvage(window_t *w) {
    nstate_t *s = (nstate_t *)w->app_state;
    if (!s || !s->dirty || !w->text_buf) return false;
    char path[NPATH];
    kmemcpy(path, s->open, NPATH); path[NPATH - 1] = '\0';
    u32 len = w->text_len < w->text_cap ? w->text_len : 0;
    if (!path[0] || !len) return false;
    draft_doc_t d = { path, w->text_buf, len };
    return draft_write("notes", &d, 1);
}

void app_notes_close(window_t *w) {
    nstate_t *s = (nstate_t *)w->app_state;
    if (s) note_save(w, s);
}

void app_notes_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    nstate_t *s = nst(w);
    npal_t p = npal();
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.body);
    if (!s) return;
    s->nhits = 0;
    i32 fw = cr.w >= 520 ? 190 : 0;
    if (fw) notes_side(s, &p, cr.x, cr.y, fw, cr.h);
    i32 ex = cr.x + fw + (fw ? 1 : 0), ew = cr.x + cr.w - ex;
    i32 sb = s->open[0] ? TK_SBAR_H : 0;
    editor_pane(w, s, &p, ex, cr.y, ew, cr.h - sb);
    if (sb) notes_sbar(w, s, &p, ex, cr.y + cr.h - sb, ew);
}

/* The text offset under (x, y): the line as drawn, laid out as source. */
static u32 notes_pos_at(window_t *w, nstate_t *s, i32 x, i32 y) {
    if (!s->nlines) return w->text_len;
    u32 k = 0;
    while (k + 1 < s->nlines && y >= s->line_y[k + 1]) k++;
    u32 i = s->line_off[k], e = line_end_at(w, i);
    u32 off = 0;
    nl_kind_t kd = notes_line_kind(w->text_buf + i, e - i, &off);
    npal_t p = npal();
    i32 gap = 25 - lh(2); if (gap < 2) gap = 2;
    lstyle_t st = { 2, FONT_ROLE_UI, p.ink, p.ink, p.ink2, false, false, gap, 0, 0, x, y, NULL };
    if (kd == NL_H1) { st.role = FONT_ROLE_DISPLAY; st.slot = 1; st.gap = 6; }
    else if (kd == NL_H2) { st.slot = 3; st.gap = 6; }
    i32 pos = 0; st.qpos = &pos;
    layout_text(w->text_buf + i, e - i, false, &st, s->ex, s->line_y[k], s->ew, -1, NULL, NULL);
    return i + (u32)pos;
}

void app_notes_drag(window_t *w, i32 x, i32 y) {
    nstate_t *s = nst(w);
    if (!s || !s->sel_drag || !s->open[0]) return;
    tedit_t te = win_tedit(w, true);
    tedit_drag(&te, notes_pos_at(w, s, x, y), (const tdrag_t *)&w->tdrag);
    win_tedit_store(w, &te);
    s->follow_caret = true;
}
void app_notes_release(window_t *w) { nstate_t *s = nst(w); if (s) s->sel_drag = false; }

bool app_notes_rclick(window_t *w, i32 x, i32 y) {
    nstate_t *s = nst(w);
    if (!s || !s->open[0] || x < s->ex - 40) return false;
    tedit_t te = win_tedit(w, true);
    u32 pos = notes_pos_at(w, s, x, y), a, b;
    if (!tedit_sel(&te, &a, &b) || pos < a || pos > b) tedit_set_caret(&te, pos, false);
    win_tedit_store(w, &te);
    s->focus = 0;
    textmenu_open(w, x, y, TM_EDITABLE | (tedit_has_sel(&te) ? TM_HAS_SEL : 0) |
                           (tedit_can_undo(&te) ? TM_UNDO : 0) | (tedit_can_redo(&te) ? TM_REDO : 0));
    return true;
}

void app_notes_click(window_t *w, i32 x, i32 y){
    nstate_t *s = nst(w);
    if (!s) return;
    /* Controls (checkboxes, buttons) win over the line / editor areas that
     * are registered around them. */
    const nhit_t *h = NULL;
    for (u32 pass = 0; pass < 2 && !h; pass++)
        for (u32 k = s->nhits; k-- > 0;) {
            const nhit_t *c = &s->hits[k];
            bool area = c->act == NA_LINE || c->act == NA_EDITOR;
            if (area != (pass == 1) || !rect_contains(c->r, x, y)) continue;
            h = c; break;
        }
    if (h) {
        if (h->act != NA_SEARCH && s->focus == 1) s->focus = 0;
        if (h->act != NA_DELETE) s->del_armed = false;
        switch (h->act) {
        case NA_FOLDER: s->sel_folder = h->arg; break;
        case NA_NOTE:   if ((u32)h->arg < s->nnotes) note_open(w, s, s->notes[h->arg].path); break;
        case NA_SEARCH: s->focus = 1; break;
        case NA_NEW_NOTE: note_new(w, s); break;
        case NA_NEW_FOLDER: s->focus = 2; s->fname_len = 0; s->fname[0] = '\0'; break;
        case NA_BOLD:   ed_insert(w, s, "****", 4); w->cursor_pos -= 2; s->focus = 0; break;
        case NA_ITALIC: ed_insert(w, s, "**", 2); w->cursor_pos -= 1; s->focus = 0; break;
        case NA_HEAD:   ed_toggle_prefix(w, s, "## "); s->focus = 0; break;
        case NA_CHECKLIST: ed_toggle_prefix(w, s, "- [ ] "); s->focus = 0; break;
        case NA_PIN:    note_save(w, s); pinned_toggle(s, s->open); break;
        case NA_DELETE:
            if (s->del_armed) {
                fs_node_t *f = vfs_resolve_path(s->open);
                s->dirty = false;
                if (f && vfs_delete(f) == 0) { s->open[0] = '\0'; win_clear(w); notes_scan(s); }
                else notify_push("Notes", "Couldn't delete the note", g_theme->error);
                s->del_armed = false;
            } else { s->del_armed = true; s->del_ms = timer_ms(); }
            break;
        case NA_CHECKBOX:
            if (notes_toggle_check(w->text_buf, w->text_len, (u32)h->arg)) { s->dirty = true; s->dirty_ms = timer_ms(); notes_undo_reset(w); }
            break;
        case NA_LINE: case NA_EDITOR: {
            tedit_t te = win_tedit(w, true);
            tedit_click(&te, notes_pos_at(w, s, x, y), gui_click_count(x, y), keyboard_shift_held(), (tdrag_t *)&w->tdrag);
            win_tedit_store(w, &te);
            s->focus = 0; s->sel_drag = true; w->text_drag = true;
            break;
        }
        default: break;
        }
        return;
    }
}

static void notes_make_folder(nstate_t *s) {
    fs_node_t *root = notes_root_dir(true);
    char name[32]; u32 o = 0;
    for (u32 i = 0; i < s->fname_len && o < 31; i++) {
        char c = s->fname[i];
        if (c == '/' || c == '.' || (c == ' ' && o == 0)) continue;
        name[o++] = c;
    }
    name[o] = '\0';
    if (root && o && !vfs_find(root, name) && vfs_mkdir(root, name)) notes_scan(s);
    else if (o) notify_push("Notes", "Couldn't make that folder", g_theme->error);
    s->focus = 0;
}

void app_notes_key(window_t *w,char c){
    nstate_t *s = nst(w);
    if (!s) return;
    u8 k = (u8)c;
    if (c == 0x13) { note_save(w, s); return; }                       /* Ctrl+S */
    if (c == 0x0E) { note_new(w, s); return; }                        /* Ctrl+N */
    if (c == 0x06) { s->focus = 1; return; }                          /* Ctrl+F */
    if (s->focus == 1 || s->focus == 2) {
        char *buf = s->focus == 1 ? s->search : s->fname;
        u32 *len = s->focus == 1 ? &s->search_len : &s->fname_len;
        u32 cap = s->focus == 1 ? sizeof s->search : sizeof s->fname;
        if (c == 0x1B) { if (s->focus == 1) { *len = 0; buf[0] = '\0'; } s->focus = 0; return; }
        if (c == '\n') { if (s->focus == 2) notes_make_folder(s); else s->focus = 0; return; }
        if (c == '\b') { if (*len) buf[--*len] = '\0'; return; }
        if (c >= 32 && c < 127 && *len + 1 < cap) { buf[(*len)++] = c; buf[*len] = '\0'; }
        return;
    }
    if (!s->open[0]) { if (c == '\n') note_new(w, s); return; }
    u32 mods = te_mods();
    bool shift = (mods & TE_SHIFT) != 0;
    tedit_t te = win_tedit(w, true);
    u32 cp = te.caret;
    s->follow_caret = true;
    if (k == KEY_NAV_UP || k == KEY_NAV_DOWN) {
        u32 ls = tedit_line_start(&te, cp), col = cp - ls, ns, to;
        if (k == KEY_NAV_UP) {
            if (!ls) to = 0;
            else { ns = tedit_line_start(&te, ls - 1); u32 ne = tedit_line_end(&te, ns); to = ns + (col < ne - ns ? col : ne - ns); }
        } else {
            u32 le = tedit_line_end(&te, cp);
            if (le >= te.len) to = te.len;
            else { ns = le + 1; u32 ne = tedit_line_end(&te, ns); to = ns + (col < ne - ns ? col : ne - ns); }
        }
        tedit_set_caret(&te, to, shift);
        win_tedit_store(w, &te);
        return;
    }
    if (k == KEY_NAV_PGUP)  { s->scroll_px -= s->view_h * 3 / 4; s->follow_caret = false; return; }
    if (k == KEY_NAV_PGDN)  { s->scroll_px += s->view_h * 3 / 4; s->follow_caret = false; return; }
    if (c == 0x02) { ed_insert(w, s, "****", 4); w->cursor_pos -= 2; w->sel_anchor = w->cursor_pos; return; }   /* Ctrl+B */
    if (c == '\n' && !tedit_has_sel(&te)) {
        /* Enter continues a list: "- [ ] ", "- " or "> " carry on; on an
         * empty item it ends the list instead. */
        u32 ls = tedit_line_start(&te, cp), le = tedit_line_end(&te, cp), off = 0;
        nl_kind_t kd = notes_line_kind(te.buf + ls, le - ls, &off);
        const char *cont = kd == NL_CHECK || kd == NL_CHECKED ? "- [ ] " : kd == NL_BULLET ? "- " : kd == NL_QUOTE ? "> " : NULL;
        if (cont && le - ls <= off) { tedit_set_caret(&te, ls, false); tedit_set_caret(&te, le, true); tedit_delete_sel(&te); }
        else {
            char ins[16]; u32 n = 0; ins[n++] = '\n';
            if (cont) for (const char *q = cont; *q; q++) ins[n++] = *q;
            tedit_undo_break(&te); tedit_insert(&te, ins, n); tedit_undo_break(&te);
        }
        win_tedit_store(w, &te);
        notes_touched(s);
        return;
    }
    if (c == 0x03 || c == 0x18) clip_set_source(APP_NOTES);
    int res = tedit_key(&te, c, mods);
    clip_set_source(APP_NONE);
    win_tedit_store(w, &te);
    if (res == TE_EDITED) notes_touched(s);
}

