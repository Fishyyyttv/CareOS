/* CareOS v9 -- apps/app_editor.c -- Code Editor (v10, Phase 3 spec §4)
 *
 * Explorer (the open file's folder, plus Problems from the last Run), tabs
 * for up to four files, a Mono 14 code view with Care / C syntax colours
 * (apps/care_syntax.c) and a real caret, an Output panel for Run, a Care
 * language docs panel built from care_lang's own built-in table, and a
 * status bar. The title-bar toolbar shows "<folder> · CareStudio" and Run.
 *
 * w->text_buf holds the active tab; the others keep their text in their
 * tab slot. w->tab: 0 normal, 1 find, 2 replace, 3 open/save path. */
#include "apps_common.h"
#include "../gui/textglue.h"
#include "ui.h"
#include "care_syntax.h"
#include "pip/pip.h"
#include "drafts.h"
#include "shellext.h"

#define ETABS  4
#define EHITS  96
#define EOUT   2048
#define ETERMS 4                  /* embedded Terminal sessions */
#define EPANE_MIN 110             /* bottom panel height limits */
#define EPANE_HDR 38

enum {
    EA_NONE = 0, EA_TAB, EA_TAB_CLOSE, EA_DIR_UP, EA_DIR, EA_FILE, EA_CODE, EA_OUT_CLOSE,
    EA_RUN, EA_TERM, EA_DOCS, EA_PTAB, EA_PADD, EA_PTERM_CLOSE, EA_SPLIT, EA_PBODY
};
typedef struct { rect_t r; u8 act; i32 arg; } ehit_t;
typedef struct {
    char  path[FS_PATH_MAX];
    char *buf; u32 len;          /* parked text while the tab is inactive */
    bool  modified;
    u32   cursor, scroll;
} etab_t;

typedef struct {
    etab_t tabs[ETABS]; u32 ntabs, cur;
    char   dir[FS_PATH_MAX];      /* Explorer folder */
    char   out[EOUT];
    bool   out_open, ran, ok;
    u32    run_ms, err_line;
    u32    run_iid;                 /* instance id of the app window Run last opened */
    char   ran_path[FS_PATH_MAX];
    bool   docs;
    bool   close_armed; u32 close_ms;
    ehit_t hits[EHITS]; u32 nhits;
    ehit_t tb[4]; u32 ntb;
    i32    code_x, code_y, code_h, lh, chw;
    /* Bottom panel: the Output tab plus embedded Terminal sessions. Each
     * session is a private window_t driven through the app_terminal_* API,
     * so it behaves exactly like the Terminal app (own cwd, scrollback). */
    window_t *term[ETERMS]; u8 term_num[ETERMS]; u32 nterm, term_seq;
    i32    pane_tab;              /* -1 = Output, else index into term[] */
    i32    pane_h;                /* panel height incl. header (drag the top edge) */
    bool   term_focus;            /* keys go to the active terminal */
    bool   split_drag;
    bool   sel_drag;        /* the left button is held after a press in the code */
    rect_t pane_body;             /* terminal body as last drawn (wheel hit test) */
    u32    draft_due;             /* when to refresh ~/.drafts/editor.draft (0: nothing pending) */
    u32    restored_ms;           /* "Restored unsaved changes" shows for a while after this */
} estate_t;

static void ed_reset_undo(window_t *w);
static estate_t *est(window_t *w) {
    if (!w->app_state) {
        estate_t *s = (estate_t *)kmalloc(sizeof(estate_t));
        if (!s) return NULL;
        kmemset(s, 0, sizeof *s);
        s->ntabs = 1; s->docs = true;
        s->pane_tab = -1; s->pane_h = 230;
        w->app_state = s;
    }
    return (estate_t *)w->app_state;
}
static void hit(estate_t *s, rect_t r, u8 act, i32 arg) {
    if (s->nhits < EHITS) { s->hits[s->nhits].r = r; s->hits[s->nhits].act = act; s->hits[s->nhits].arg = arg; s->nhits++; }
}
static i32 lh(u32 slot) { return gfx_role_line_h(FONT_ROLE_UI, slot); }

/* Bar state: Save-as vs Open for the path bar, and which replace field
 * has the keyboard. */
static bool s_save_mode, s_replace_field;


#include "tokens.h"
/* -- Palette -------------------------------------------------------------------- */
typedef struct {
    u32 code, side, strip, line, ink, ink2, muted, gutter, curline, sel, card;
    u32 syn[CS_KIND_COUNT], builtin;
    bool dark;
} epal_t;
static epal_t epal(void) {
    epal_t p;
    p.dark = g_theme->is_dark;
    p.ink = g_theme->ink; p.ink2 = g_theme->ink2; p.muted = g_theme->muted;
    /* CareOS Next: the window surface, neutral gutter, the accent on the
     * current line and selection, and the design's five code colours. */
    p.code = g_theme->window_body; p.side = g_theme->pane; p.strip = g_theme->pane;
    p.line = g_theme->line; p.gutter = g_theme->tx3; p.curline = g_theme->ac_soft;
    p.sel = g_theme->ac_soft; p.card = g_theme->card;
    p.syn[CS_TEXT] = g_theme->ink; p.syn[CS_PUNCT] = g_theme->ink;
    if (p.dark) {
        p.syn[CS_KEYWORD] = CD_SYN_KEYWORD_D; p.syn[CS_STRING] = CD_SYN_STRING_D; p.syn[CS_NUMBER] = CD_SYN_NUMBER_D;
        p.syn[CS_COMMENT] = CD_SYN_COMMENT_D; p.builtin = CD_SYN_BUILTIN_D;
    } else {
        p.syn[CS_KEYWORD] = CD_SYN_KEYWORD_L; p.syn[CS_STRING] = CD_SYN_STRING_L; p.syn[CS_NUMBER] = CD_SYN_NUMBER_L;
        p.syn[CS_COMMENT] = CD_SYN_COMMENT_L; p.builtin = CD_SYN_BUILTIN_L;
    }
    return p;
}

/* -- Paths and files ------------------------------------------------------------- */
/* split "/a/b/c" -> dir="/a/b" name="c" (handles root and no-slash cases) */
static void editor_split_path(const char *path, char *dir, u32 dmax, char *name, u32 nmax) {
    const char *slash = kstrrchr(path, '/');
    if (!slash) { dir[0]='\0'; kstrncpy(name,path,nmax-1); name[nmax-1]='\0'; return; }
    u32 dlen = (u32)(slash-path);
    if (dlen==0) { dir[0]='/'; dir[1]='\0'; }
    else { u32 c=dlen<dmax-1?dlen:dmax-1; kmemcpy(dir,path,c); dir[c]='\0'; }
    kstrncpy(name,slash+1,nmax-1); name[nmax-1]='\0';
}
static const char *base_name(const char *path) {
    const char *b = kstrrchr(path, '/');
    return b ? b + 1 : path;
}
static const char *tab_name(const etab_t *t) { return t->path[0] ? base_name(t->path) : "untitled.cl"; }
static cs_lang_t tab_lang(const etab_t *t) { return t->path[0] ? care_syntax_lang(t->path) : CS_LANG_CARE; }

static void set_explorer_dir(estate_t *s, const char *file_path) {
    char d[FS_PATH_MAX], n[FS_NAME_MAX];
    editor_split_path(file_path, d, sizeof d, n, sizeof n);
    if (d[0]) kstrcpy(s->dir, d);
}

/* Save w->text_buf to path, creating the file if needed. If path is a
 * directory, appends /untitled.cl. Updates the tab and closes the dialog. */
static void editor_save_to_path(window_t *w, const char *path) {
    estate_t *s = est(w);
    if (!path[0]) { notify_push("CareStudio","No path",g_theme->error); return; }
    char sp[FS_PATH_MAX];
    kstrncpy(sp,path,FS_PATH_MAX-1); sp[FS_PATH_MAX-1]='\0';
    fs_node_t *target = vfs_resolve_path(sp);
    if (target && target->type==FS_DIR) {
        kstrcat(sp,"/untitled.cl");
        target = vfs_resolve_path(sp);
    }
    if (!target) {
        char dir_p[FS_PATH_MAX], name_p[FS_NAME_MAX];
        editor_split_path(sp, dir_p, sizeof(dir_p), name_p, sizeof(name_p));
        if (!name_p[0]) { notify_push("CareStudio","Invalid path",g_theme->error); return; }
        fs_node_t *parent = dir_p[0] ? vfs_resolve_path(dir_p) : vfs_root();
        if (!parent || parent->type!=FS_DIR) { notify_push("CareStudio","That folder doesn't exist",g_theme->error); return; }
        target = vfs_mkfile(parent, name_p);
    }
    if (!target) { notify_push("CareStudio","Can't create a file there",g_theme->error); return; }
    if (vfs_write_atomic(target, w->text_buf, w->text_len) < 0) { notify_push("CareStudio","Saving failed -- is the disk full?",g_theme->error); return; }
    kstrncpy(w->editor_path,sp,FS_PATH_MAX-1); w->editor_path[FS_PATH_MAX-1]='\0';
    w->editor_modified = false;
    w->tab = 0;
    if (s) { kstrcpy(s->tabs[s->cur].path, w->editor_path); s->tabs[s->cur].modified = false; set_explorer_dir(s, w->editor_path); }
    timeline_note(TL_FILE, "CareStudio", w->editor_path);
    notify_push("CareStudio","Saved",g_theme->success);
    if (s) s->draft_due = timer_ms();      /* the draft no longer needs this file */
}

/* Load a whole file into the active text. Files too big to hold entirely
 * are refused and the current document is kept: opening a truncated copy
 * used to let Save write the cut-down text back over the file. */
static bool editor_load(window_t *w, fs_node_t *f) {
    ed_reset_undo(w);
    u32 len = f->size;
    const char *src = vfs_file_str(f);
    if (len + 1 > WIN_TEXT_MAX || !win_reserve(w, len + 1)) {
        notify_push("CareStudio", "File too large to edit (limit 1 MB)", g_theme->warning);
        return false;
    }
    if (len) kmemcpy(w->text_buf, src, len);
    w->text_len = len;
    w->text_buf[len] = '\0';
    w->scroll = 0;
    w->cursor_pos = 0; w->sel_anchor = 0;
    w->editor_modified = false;
    return true;
}

/* -- Tabs ------------------------------------------------------------------------- */
static void tab_park(window_t *w, estate_t *s) {
    etab_t *t = &s->tabs[s->cur];
    if (t->buf) kfree(t->buf);
    t->buf = (char *)kmalloc(w->text_len + 1);
    if (t->buf) { kmemcpy(t->buf, w->text_buf, w->text_len); t->buf[w->text_len] = '\0'; t->len = w->text_len; }
    t->modified = w->editor_modified; t->cursor = w->cursor_pos; t->scroll = w->scroll;
}
static void tab_unpark(window_t *w, estate_t *s, u32 i) {
    etab_t *t = &s->tabs[i];
    s->cur = i;
    win_clear(w);
    if (t->buf && win_reserve(w, t->len + 1)) { kmemcpy(w->text_buf, t->buf, t->len); w->text_len = t->len; w->text_buf[t->len] = '\0'; }
    if (t->buf) { kfree(t->buf); t->buf = NULL; }
    w->cursor_pos = t->cursor; w->scroll = t->scroll; w->editor_modified = t->modified;
    kstrcpy(w->editor_path, t->path);
    if (t->path[0]) set_explorer_dir(s, t->path);
    ed_reset_undo(w);
}
static void tab_switch(window_t *w, estate_t *s, u32 i) {
    if (i == s->cur || i >= s->ntabs) return;
    tab_park(w, s);
    tab_unpark(w, s, i);
    s->close_armed = false;
}
static void tab_open_file(window_t *w, estate_t *s, fs_node_t *f) {
    char path[FS_PATH_MAX]; vfs_get_path(f, path, sizeof path);
    for (u32 i = 0; i < s->ntabs; i++) if (!kstrcmp(s->tabs[i].path, path)) { tab_switch(w, s, i); return; }
    /* Reuse an untouched untitled tab, else add one, else replace the
     * current tab when it has no unsaved changes. */
    etab_t *c = &s->tabs[s->cur];
    bool reuse = !c->path[0] && !w->editor_modified;
    if (!reuse) {
        if (s->ntabs < ETABS) { tab_park(w, s); s->cur = s->ntabs++; kmemset(&s->tabs[s->cur], 0, sizeof(etab_t)); }
        else if (w->editor_modified) { notify_push("CareStudio", "Save or close a tab first (4 tabs max)", g_theme->warning); return; }
    }
    if (!editor_load(w, f)) return;
    kstrcpy(s->tabs[s->cur].path, path);
    s->tabs[s->cur].modified = false;
    kstrcpy(w->editor_path, path);
    set_explorer_dir(s, path);
}
static void tab_close(window_t *w, estate_t *s, u32 i) {
    if (i >= s->ntabs) return;
    if (i != s->cur) tab_switch(w, s, i);
    if (w->editor_modified && !(s->close_armed && timer_ms() - s->close_ms < 3000)) {
        s->close_armed = true; s->close_ms = timer_ms();
        notify_push("CareStudio", "Unsaved changes -- click x again to discard", g_theme->warning);
        return;
    }
    s->close_armed = false;
    s->draft_due = timer_ms();                  /* a discarded tab leaves the draft too */
    if (s->tabs[i].buf) kfree(s->tabs[i].buf);
    for (u32 k = i; k + 1 < s->ntabs; k++) s->tabs[k] = s->tabs[k + 1];
    if (s->ntabs > 1) {
        s->ntabs--;
        kmemset(&s->tabs[s->ntabs], 0, sizeof(etab_t));
        tab_unpark(w, s, i < s->ntabs ? i : s->ntabs - 1);
    } else {                                    /* last tab: an empty untitled one */
        kmemset(&s->tabs[0], 0, sizeof(etab_t));
        win_clear(w); w->cursor_pos = 0; w->editor_path[0] = '\0'; w->editor_modified = false;
    }
}

/* -- Embedded terminals -------------------------------------------------------------- */
static bool pane_term_active(const estate_t *s) {
    return s->out_open && s->pane_tab >= 0 && (u32)s->pane_tab < s->nterm && s->term[s->pane_tab];
}

/* Open a new terminal session in the Explorer folder and show it. */
static void term_add(estate_t *s) {
    if (s->nterm >= ETERMS) { notify_push("Editor", "Up to four terminals", g_theme->warning); return; }
    window_t *tw = (window_t *)kmalloc(sizeof(window_t));
    if (!tw) return;
    kmemset(tw, 0, sizeof *tw);
    tw->text_buf = (char *)kmalloc(WIN_TEXT_BUF);
    if (!tw->text_buf) { kfree(tw); return; }
    tw->text_cap = WIN_TEXT_BUF;
    tw->text_buf[0] = '\0';
    tw->active = true;
    tw->app = APP_TERMINAL;
    app_terminal_init(tw);
    if (s->dir[0]) app_terminal_set_cwd(tw, s->dir);
    s->term[s->nterm] = tw;
    s->term_num[s->nterm] = (u8)++s->term_seq;
    s->pane_tab = (i32)s->nterm++;
    s->out_open = true;
    s->term_focus = true;
}

static void term_free(window_t *tw) {
    if (!tw) return;
    app_terminal_close(tw);
    if (tw->text_buf) kfree(tw->text_buf);
    kfree(tw);
}

static void term_remove(estate_t *s, u32 i) {
    if (i >= s->nterm) return;
    term_free(s->term[i]);
    for (u32 k = i + 1; k < s->nterm; k++) { s->term[k - 1] = s->term[k]; s->term_num[k - 1] = s->term_num[k]; }
    s->nterm--;
    s->term[s->nterm] = NULL;
    if (s->pane_tab == (i32)i) s->pane_tab = s->nterm ? (i32)(i < s->nterm ? i : s->nterm - 1) : -1;
    else if (s->pane_tab > (i32)i) s->pane_tab--;
    if (s->pane_tab < 0) s->term_focus = false;
}

/* Ctrl+K: show / focus the terminal panel, or hide it when already focused. */
static void term_toggle(estate_t *s) {
    if (pane_term_active(s) && s->term_focus) { s->out_open = false; s->term_focus = false; return; }
    if (!s->nterm) { term_add(s); return; }
    if (s->pane_tab < 0) s->pane_tab = (i32)s->nterm - 1;
    s->out_open = true; s->term_focus = true;
}

/* -- Run --------------------------------------------------------------------------- */
/* A script that defines func on_start / on_draw / on_tick / on_key / on_click ... is an app. */
static bool looks_like_app(const char *t, u32 n) {
    for (u32 i = 0; i + 8 <= n; i++)
        if (t[i] == 'f' && !kstrncmp(t + i, "func on_", 8)) return true;
    return false;
}

static void editor_run(window_t *w, estate_t *s) {
    if (tab_lang(&s->tabs[s->cur]) != CS_LANG_CARE) { notify_push("CareStudio", "Only Care scripts (.cl) can run", g_theme->warning); return; }
    u32 t0 = timer_ms(), pip0 = care_lang_pip_calls();
    if (looks_like_app(w->text_buf, w->text_len)) {          /* defines on_draw / on_click / ... : run it as an app window */
        s->ran = true; s->out_open = true;
        kstrcpy(s->ran_path, s->tabs[s->cur].path);
        if (care_lang_check(w->text_buf, w->text_len) != 0) {
            char nb[16]; kutoa(care_lang_last_error_line(), nb, 10);
            kstrcpy(s->out, "error, line "); kstrcat(s->out, nb); kstrcat(s->out, ": "); kstrcat(s->out, care_lang_last_error()); kstrcat(s->out, "\n");
            s->ok = false; s->err_line = care_lang_last_error_line();
            pip_event(PE_RUN_FAIL);
        } else {
            window_t *old = wm_find_instance(s->run_iid);   /* one test window at a time: replace the last one */
            if (old && old->app == APP_SCRIPT) wm_close(old);
            window_t *rw = app_script_open_src(tab_name(&s->tabs[s->cur]), "studio-run", w->text_buf, w->text_len,
                                               app_script_parse_perms("gui,fs.read,fs.write"));
            s->run_iid = rw ? rw->instance_id : 0;
            kstrcpy(s->out, rw ? "Running as an app window. Close it, change the code, Run again.\n(Test runs may save files to ~/.apps/studio-run)\n"
                               : "Couldn't open the app window.\n");
            s->ok = rw != 0; s->err_line = 0;
            pip_event(s->ok ? PE_RUN_OK : PE_RUN_FAIL);
        }
        s->run_ms = timer_ms() - t0;
        return;
    }
    int rc = w->text_len ? care_lang_exec_buf(w->text_buf, w->text_len, s->out, EOUT) : -1;
    if (!w->text_len) kstrcpy(s->out, "(the file is empty)\n");
    s->run_ms = timer_ms() - t0;
    s->ok = rc == 0;
    s->err_line = s->ok ? 0 : care_lang_last_error_line();
    if (!s->ok || care_lang_pip_calls() == pip0)   /* the script may have spoken to Pip itself */
        pip_event(s->ok ? PE_RUN_OK : PE_RUN_FAIL);
    s->ran = true; s->out_open = true;
    s->pane_tab = -1; s->term_focus = false;          /* results show on the Output tab */
    kstrcpy(s->ran_path, s->tabs[s->cur].path);
}

/* -- Find / replace (unchanged behaviour) ------------------------------------------- */
static void editor_find(window_t *w) {
    if (!w->input_buf[0]) return;
    u32 nlen = (u32)kstrlen(w->input_buf);
    u32 start = w->cursor_pos < w->text_len ? w->cursor_pos + 1 : 0;
    for (u32 pass = 0; pass < 2; pass++) {
        for (u32 i = pass ? 0 : start; i + nlen <= w->text_len; i++) {
            if (kmemcmp(w->text_buf + i, w->input_buf, nlen) == 0) { w->cursor_pos = i; return; }
        }
    }
    notify_push("CareStudio", "Not found", g_theme->warning);
}

static void editor_replace_first(window_t *w) {
    ed_reset_undo(w);
    const char *find = w->input_buf;
    const char *repl = w->input_buf + 128;
    u32 flen = (u32)kstrlen(find);
    u32 rlen = (u32)kstrlen(repl);
    if (!flen) return;
    u32 found_at = w->text_len;
    for (u32 i = 0; i + flen <= w->text_len; i++)
        if (kmemcmp(w->text_buf + i, find, flen) == 0) { found_at = i; break; }
    if (found_at == w->text_len) { notify_push("CareStudio", "Not found", g_theme->warning); return; }
    u32 new_len = w->text_len - flen + rlen;
    if (!win_reserve(w, new_len + 1)) return;
    u32 tail_start = found_at + flen;
    u32 tail_len   = w->text_len - tail_start;
    if (rlen > flen) {
        u32 shift = rlen - flen;
        for (u32 i = tail_len; i > 0; i--)
            w->text_buf[tail_start + shift + i - 1] = w->text_buf[tail_start + i - 1];
    } else if (rlen < flen) {
        u32 shift = flen - rlen;
        for (u32 i = 0; i < tail_len; i++)
            w->text_buf[tail_start - shift + i] = w->text_buf[tail_start + i];
    }
    kmemcpy(w->text_buf + found_at, repl, rlen);
    w->text_len = new_len;
    w->text_buf[new_len] = '\0';
    w->editor_modified = true;
    w->cursor_pos = found_at + rlen;
}

/* -- Editing ------------------------------------------------------------------------- */
static u32 line_start(window_t *w, u32 i) { while (i > 0 && w->text_buf[i - 1] != '\n') i--; return i; }
static u32 line_end(window_t *w, u32 i) { while (i < w->text_len && w->text_buf[i] != '\n') i++; return i; }
static u32 line_of(window_t *w, u32 pos) { u32 n = 0; for (u32 i = 0; i < pos && i < w->text_len; i++) if (w->text_buf[i] == '\n') n++; return n; }
static u32 line_offset(window_t *w, u32 line) {
    u32 i = 0;
    while (line && i < w->text_len) { if (w->text_buf[i] == '\n') line--; i++; }
    return i;
}

/* Text changed outside the engine (a load, a tab switch, Replace): the undo
 * steps no longer fit it. */
static void ed_reset_undo(window_t *w) {
    if (w->undo) tedit_undo_clear(w->undo);
    w->sel_anchor = w->cursor_pos;
}

/* Byte offset under (x, y) in the code view. */
static u32 ed_pos_at(window_t *w, estate_t *s, i32 x, i32 y) {
    if (s->lh <= 0) return w->cursor_pos;
    i32 row = (y - s->code_y) / s->lh;
    if (y < s->code_y) row = -1;
    i32 ln_i = (i32)w->scroll + row; if (ln_i < 0) ln_i = 0;
    u32 ln = (u32)ln_i;
    u32 total = line_of(w, w->text_len);
    if (ln > total) return w->text_len;
    u32 ls = line_offset(w, ln), le = line_end(w, ls);
    i32 col = s->chw > 0 ? (x - s->code_x + s->chw / 2) / s->chw : 0;
    if (col < 0) col = 0;
    return ls + ((u32)col < le - ls ? (u32)col : le - ls);
}

/* -- Drafts: unsaved tabs survive a crash or a closed window ------------------------------ */
/* Write every tab with unsaved changes to ~/.drafts/editor.draft (or remove
 * the draft when none has any). Called a moment after typing stops, after a
 * save, and by gui/appguard.c when the editor faults. */
bool app_editor_write_draft(window_t *w) {
    estate_t *s = (estate_t *)w->app_state;
    if (!s || s->ntabs > ETABS || s->cur >= ETABS) return false;
    draft_doc_t d[DRAFT_DOCS_MAX]; u32 n = 0;
    for (u32 i = 0; i < s->ntabs && n < DRAFT_DOCS_MAX; i++) {
        etab_t *t = &s->tabs[i];
        bool cur = i == s->cur;
        bool mod = cur ? w->editor_modified : t->modified;
        if (!mod) continue;
        t->path[FS_PATH_MAX - 1] = '\0';
        d[n].path = cur ? w->editor_path : t->path;
        d[n].text = cur ? w->text_buf : t->buf;
        d[n].len = cur ? (w->text_len < w->text_cap ? w->text_len : 0) : t->len;
        if (!d[n].text) continue;
        if (kstrlen(d[n].path) >= DRAFT_PATH_MAX) continue;
        n++;
    }
    return draft_write("editor", d, n);
}

static void editor_restore_draft(window_t *w, estate_t *s) {
    draft_doc_t d[DRAFT_DOCS_MAX]; char paths[DRAFT_DOCS_MAX][DRAFT_PATH_MAX]; char *hold = NULL;
    int n = draft_read("editor", d, DRAFT_DOCS_MAX, paths, &hold);
    u32 put = 0;
    for (int i = 0; i < n; i++) {
        if (d[i].len + 1 > WIN_TEXT_MAX) continue;
        fs_node_t *f = d[i].path[0] ? vfs_resolve_path(d[i].path) : NULL;
        if (f && f->type == FS_FILE) tab_open_file(w, s, f);
        else if (put || w->editor_modified || s->tabs[s->cur].path[0]) {   /* untitled: a fresh tab */
            if (s->ntabs >= ETABS) continue;
            tab_park(w, s); s->cur = s->ntabs++; kmemset(&s->tabs[s->cur], 0, sizeof(etab_t));
            win_clear(w); w->editor_path[0] = '\0';
        }
        if (!win_reserve(w, d[i].len + 1)) continue;
        kmemcpy(w->text_buf, d[i].text, d[i].len);
        w->text_len = d[i].len; w->text_buf[w->text_len] = '\0';
        w->cursor_pos = 0; w->scroll = 0;
        w->editor_modified = true;
        s->tabs[s->cur].modified = true;
        put++;
    }
    if (hold) kfree(hold);
    if (put) {
        s->restored_ms = timer_ms();
        notify_push("CareStudio", "Restored unsaved changes", g_theme->info);
    }
}

/* Closing the window: Save / Don't save / Cancel when a tab is unsaved. */
bool app_editor_close_query(window_t *w) {
    estate_t *s = (estate_t *)w->app_state;
    if (!s) return true;
    u32 nmod = 0, first = 0;
    for (u32 i = 0; i < s->ntabs; i++) {
        bool mod = i == s->cur ? w->editor_modified : s->tabs[i].modified;
        if (mod) { if (!nmod) first = i; nmod++; }
    }
    if (!nmod) return true;
    char msg[160];
    if (nmod == 1) ksprintf(msg, "%s has changes that are not saved yet.", tab_name(&s->tabs[first]));
    else ksprintf(msg, "%u files have changes that are not saved yet.", nmod);
    int r = dialog_choice("Save your changes?", msg, "Cancel", "Don't save", "Save", 2);
    if (r == 0) return false;                       /* Cancel (or Esc) */
    if (r == 1) { draft_clear("editor"); return true; }
    for (u32 i = 0; i < s->ntabs; i++) {
        if (i != s->cur) { if (!s->tabs[i].modified) continue; tab_switch(w, s, i); }
        else if (!w->editor_modified) continue;
        if (w->editor_path[0]) editor_save_to_path(w, w->editor_path);
        else {
            char home[64], out[FS_PATH_MAX]; app_home_path(home);
            if (!dialog_file_save("Save as", home, "untitled.cl", out, sizeof out)) return false;
            editor_save_to_path(w, out);
        }
        if (w->editor_modified) return false;         /* the save failed: keep the window */
    }
    draft_clear("editor");
    return true;
}

/* -- Init ----------------------------------------------------------------------------- */
void app_editor_init(window_t *w){
    win_clear(w);
    win_append(w,"# CareOS Care Language script\n\n");
    win_append(w,"var greeting = \"Hello, World!\";\n");
    win_append(w,"print greeting;\n\n");
    win_append(w,"var x = 5;\n");
    win_append(w,"while (x > 0) {\n");
    win_append(w,"    print x;\n");
    win_append(w,"    x = x - 1;\n");
    win_append(w,"}\n");
    win_append(w,"print \"Done!\";\n");
    w->tab = 0;
    w->input_buf[0] = '\0';
    w->input_len = 0;
    w->cursor_pos = 0;
    w->editor_path[0] = '\0';
    w->editor_modified = false;
    estate_t *s = est(w);
    if (s) { app_home_path(s->dir); if (!vfs_resolve_path(s->dir)) kstrcpy(s->dir, "/"); }
    /* CareStudio ships ten lessons: start on the first one, with the lessons folder in the Explorer. */
    static const char *const FIRST[] = { "01-hello.cl", "02-decisions.cl", "03-loops.cl", "04-functions.cl", "05-lists-maps.cl",
        "06-first-window.cl", "07-click-me.cl", "08-keys-and-motion.cl", "09-saving.cl", "10-share-it.cl" };
#ifdef CAREOS_QA_LESSON
    const char *first = FIRST[(CAREOS_QA_LESSON) - 1];             /* QA only: open a chosen lesson instead of the first */
#else
    const char *first = FIRST[0];
#endif
    char lpath[96]; kstrcpy(lpath, "/apps/carestudio/lessons/"); kstrcat(lpath, first);
    fs_node_t *lesson = vfs_resolve_path(lpath);
    if (s && lesson && lesson->type == FS_FILE) tab_open_file(w, s, lesson);
    if (s) editor_restore_draft(w, s);
}

void app_editor_close(window_t *w) {
    estate_t *s = (estate_t *)w->app_state;
    if (!s) return;
    for (u32 i = 0; i < ETABS; i++) if (s->tabs[i].buf) { kfree(s->tabs[i].buf); s->tabs[i].buf = NULL; }
    for (u32 i = 0; i < s->nterm; i++) { term_free(s->term[i]); s->term[i] = NULL; }
    s->nterm = 0;
}

/* -- Title-bar toolbar ------------------------------------------------------------------ */
bool app_editor_toolbar(window_t *w, rect_t bar) {
    estate_t *s = est(w);
    if (!s) return false;
    epal_t p = epal();
    s->ntb = 0;
    /* Bar: the app's name, the folder it is working in, then Terminal and Run
     * as small buttons at the right. */
    const char *d = s->dir[0] ? base_name(s->dir) : "";
    if (!d[0]) d = "/";
    i32 pmx, pmy; wm_pointer(&pmx, &pmy);
    i32 h = TK_BTN_SM_H, y = bar.y + (bar.h - h) / 2;
    bool can_run = tab_lang(&s->tabs[s->cur]) == CS_LANG_CARE;
    i32 rx = bar.x + bar.w;
    if (can_run) {
        i32 rw = 10 + 12 + 6 + gfx_str_role_width("Run", FONT_ROLE_UI, 1, FONT_W_BOLD) + 10;
        rect_t r = rect_make(rx - rw, y, rw, h);
        gfx_rect_rounded(r.x, r.y, r.w, r.h, TK_R_CONTROL, g_theme->ac);
        if (rect_contains(r, pmx, pmy)) gfx_rect_rounded_blend(r.x, r.y, r.w, r.h, TK_R_CONTROL, CD_WHITE, 20);
        ui_glyph(UI_GLYPH_PLAY, r.x + 10, r.y + (h - 12) / 2, 12, g_theme->ac_ink);
        gfx_str_role(r.x + 28, gfx_role_label_y(r.y, h, FONT_ROLE_UI, 1, FONT_W_BOLD), "Run", g_theme->ac_ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
        s->tb[s->ntb].r = r; s->tb[s->ntb].act = EA_RUN; s->ntb++;
        rx -= rw + 6;
    }
    {
        i32 tbw = 10 + 14 + 6 + gfx_str_role_width("Terminal", FONT_ROLE_UI, 1, FONT_W_BOLD) + 10;
        rect_t tr = rect_make(rx - tbw, y, tbw, h);
        if (tr.x > bar.x + 120) {
            bool on = s->out_open && pane_term_active(s);
            u32 bg = on ? g_theme->ac_soft : rect_contains(tr, pmx, pmy) ? g_theme->hover2 : g_theme->card;
            gfx_rect_rounded(tr.x, tr.y, tr.w, tr.h, TK_R_CONTROL, bg);
            if (!on) gfx_rect_rounded_outline(tr.x, tr.y, tr.w, tr.h, TK_R_CONTROL, tk_hair(bg));
            ui_glyph(UI_GLYPH_TERM, tr.x + 10, tr.y + (h - 14) / 2, 14, on ? g_theme->ac_tx : p.ink2);
            gfx_str_role(tr.x + 30, gfx_role_label_y(tr.y, h, FONT_ROLE_UI, 1, FONT_W_BOLD), "Terminal", p.ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
            s->tb[s->ntb].r = tr; s->tb[s->ntb].act = EA_TERM; s->ntb++;
            rx -= tbw + 6;
        }
    }
    i32 tw = gfx_str_role_width("CareStudio", FONT_ROLE_UI, 1, FONT_W_BOLD), room = rx - 6 - bar.x;
    if (room >= tw) {
        gfx_str_role(bar.x, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 1, FONT_W_BOLD), "CareStudio", w->focused ? p.ink : p.muted, FONT_ROLE_UI, 1, FONT_W_BOLD);
        if (room > tw + 40)
            gfx_str_role_fit(bar.x + tw + 9, gfx_role_label_y(bar.y, bar.h, FONT_ROLE_UI, 0, FONT_W_REGULAR), room - tw - 9, d, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }
    return true;
}

bool app_editor_toolbar_click(window_t *w, i32 x, i32 y) {
    estate_t *s = est(w);
    if (!s) return false;
    for (u32 i = 0; i < s->ntb; i++) {
        if (!rect_contains(s->tb[i].r, x, y)) continue;
        if (s->tb[i].act == EA_RUN) { editor_run(w, s); return true; }
        if (s->tb[i].act == EA_TERM) { term_toggle(s); return true; }
    }
    return false;
}

/* -- Drawing ------------------------------------------------------------------------------ */
static void draw_explorer(window_t *w, estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    gfx_rect(x, y, wd, h, p->side);
    gfx_vline(x + wd, y, h, p->line);
    i32 ix = x + 10, iw = wd - 20, iy = y + 14;
    gfx_str_role(ix + 8, iy, "EXPLORER", p->muted, FONT_ROLE_UI, 0, FONT_W_BOLD);
    iy += lh(0) + 10;
    fs_node_t *d = vfs_resolve_path(s->dir[0] ? s->dir : "/");
    if (!d) d = vfs_root();
    /* the folder itself: click goes up */
    ui_glyph(UI_GLYPH_CHEVRON_D, ix + 6, iy + 8, 16, p->ink);
    gfx_str_role_fit(ix + 28, gfx_role_label_y(iy, 32, FONT_ROLE_UI, 2, FONT_W_BOLD), iw - 36, d->name[0] ? d->name : "/", p->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
    if (d->parent) hit(s, rect_make(ix, iy, iw, 32), EA_DIR_UP, 0);
    iy += 34;
    i32 problems_h = 76;
    i32 limit = y + h - problems_h - 20;
    char cur[FS_PATH_MAX]; kstrcpy(cur, s->tabs[s->cur].path);
    for (u32 pass = 0; pass < 2; pass++) {                 /* files, then folders */
        for (u32 i = 0; i < d->child_count && iy + 32 <= limit; i++) {
            fs_node_t *c = d->children[i];
            if (c->name[0] == '.') continue;
            bool dir = c->type == FS_DIR;
            if ((pass == 0) == dir) continue;
            char cp[FS_PATH_MAX]; vfs_get_path(c, cp, sizeof cp);
            bool on = !dir && !kstrcmp(cp, cur);
            if (on) gfx_rect_rounded(ix, iy, iw, 32, TK_R(8), p->sel);
            if (dir) {
                ui_glyph(UI_GLYPH_CHEVRON_R, ix + 6, iy + 8, 16, p->ink2);
                gfx_str_role_fit(ix + 28, gfx_role_label_y(iy, 32, FONT_ROLE_UI, 2, FONT_W_REGULAR), iw - 36, c->name, p->ink2, FONT_ROLE_UI, 2, FONT_W_REGULAR);
                hit(s, rect_make(ix, iy, iw, 32), EA_DIR, (i32)i);
            } else {
                cs_lang_t lg = care_syntax_lang(c->name);
                const char *dot = kstrrchr(c->name, '.');
                u32 dc = lg == CS_LANG_CARE ? CD_CARE : lg == CS_LANG_C ? CD_KIND_C
                       : (dot && !kstrcmp(dot, ".md")) ? CD_KIND_NOTE : p->muted;
                gfx_rect_rounded(ix + 26, iy + 11, 10, 10, 3, dc);
                gfx_str_role_fit(ix + 44, gfx_role_label_y(iy, 32, FONT_ROLE_UI, 2, FONT_W_REGULAR), iw - 52, c->name, on ? p->ink : p->ink2, FONT_ROLE_UI, 2, on ? FONT_W_BOLD : FONT_W_REGULAR);
                hit(s, rect_make(ix, iy, iw, 32), EA_FILE, (i32)i);
            }
            iy += 34;
        }
    }
    /* Problems: from the last Run of this file */
    i32 py = y + h - problems_h - 12;
    gfx_rect_rounded(ix, py, iw, problems_h, TK_R(14), p->card);
    gfx_str_role(ix + 12, py + 12, "Problems", p->ink, FONT_ROLE_UI, 1, FONT_W_BOLD);
    i32 ly = py + 12 + lh(1) + 6;
    bool this_file = s->ran && !kstrcmp(s->ran_path, s->tabs[s->cur].path);
    if (tab_lang(&s->tabs[s->cur]) != CS_LANG_CARE) {
        gfx_str_role_fit(ix + 12, ly, iw - 24, "Checked when a .cl file runs", p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    } else if (!this_file) {
        gfx_str_role_fit(ix + 12, ly, iw - 24, "Not checked yet -- press Run", p->muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    } else if (s->ok) {
        ui_glyph(UI_GLYPH_CHECK, ix + 12, ly, 14, g_theme->success);
        gfx_str_role_fit(ix + 32, ly, iw - 44, "No problems found", g_theme->success, FONT_ROLE_UI, 0, FONT_W_BOLD);
    } else {
        char m[48] = "Stopped at line ", n[12];
        kutoa(s->err_line, n, 10); kstrcat(m, n);
        gfx_str_role_fit(ix + 12, ly, iw - 24, m, g_theme->error, FONT_ROLE_UI, 0, FONT_W_BOLD);
    }
}

/* Name lists for the docs panel, built once: what an app window adds, and the language's own. */
static char docs_app[700], docs_lang[900];
static void docs_prepare(void) {
    if (docs_app[0]) return;
    for (u32 pass = 0; pass < 2; pass++) {
        char *out = pass ? docs_lang : docs_app; u32 cap = pass ? sizeof docs_lang : sizeof docs_app;
        u32 n = pass ? care_lang_builtin_count() : app_script_native_count();
        out[0] = '\0';
        for (u32 i = 0; i < n; i++) {
            const char *nm = pass ? care_lang_builtin_name(i) : app_script_native_name(i);
            if (kstrlen(out) + kstrlen(nm) + 3 >= cap) break;
            kstrcat(out, nm); kstrcat(out, "  ");
        }
    }
}

static void draw_docs(estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    (void)s;
    gfx_rect(x, y, wd, h, p->side);
    gfx_vline(x, y, h, p->line);
    i32 ix = x + 16, iw = wd - 32, iy = y + 16;
    gfx_str_role(ix, iy, "CARE LANGUAGE DOCS", p->muted, FONT_ROLE_UI, 0, FONT_W_BOLD);
    iy += lh(0) + 12;
    static const char *const cards[5][2] = {
        { "Make an app", "func on_draw() {\n  clear(0x141828)\n  text(20, 20, \"Hi\", 0xFFFFFF)\n}\nfunc on_click(x, y) { ... }\nfunc on_key(k) { ... }" },
        { "Basics",       "var x = 10\nvar who = \"Pip\"\nprint who + \"!\"" },
        { "Functions",    "func add(a, b) {\n  return a + b\n}" },
        { "Control flow", "if x > 5 { ... }\nelse { ... }\nwhile x > 0 { ... }\nfor i in range(9) { ... }" },
        { "Lists, maps",  "var l = [1, 2]\npush(l, 3)\nvar m = {a: 1}\nprint m.a" },
    };
    docs_prepare();
    i32 mlh = gfx_role_line_h(FONT_ROLE_MONO, 0) + 3;
    i32 mcw = gfx_str_role_width("m", FONT_ROLE_MONO, 0, FONT_W_REGULAR);
    gfx_set_clip(x, y, wd, h);
    for (u32 c = 0; c < 7 && iy < y + h - 40; c++) {
        bool names = c >= 5;
        const char *ntext = c == 5 ? docs_app : docs_lang;
        u32 lines = 0;
        if (!names) { lines = 1; for (const char *q = cards[c][1]; *q; q++) if (*q == '\n') lines++; }
        else {
            u32 per = (mcw > 0 && iw - 28 > mcw) ? (u32)((iw - 28) / mcw) : 20;
            lines = (u32)kstrlen(ntext) / per + 1;
        }
        i32 chh = 14 + lh(2) + 6 + (i32)lines * mlh + 12;
        gfx_rect_rounded(ix, iy, iw, chh, TK_R(14), p->card);
        gfx_str_role(ix + 14, iy + 14, !names ? cards[c][0] : (c == 5 ? "Inside an app window" : "Built-ins"), p->ink, FONT_ROLE_UI, 2, FONT_W_BOLD);
        i32 ty = iy + 14 + lh(2) + 6;
        if (!names) {
            const char *q = cards[c][1];
            while (*q) {
                const char *e = q; while (*e && *e != '\n') e++;
                char ln[64]; u32 n = (u32)(e - q) < 63 ? (u32)(e - q) : 63;
                kmemcpy(ln, q, n); ln[n] = '\0';
                cs_tok_t tk[16]; u32 nt = care_syntax_line(CS_LANG_CARE, ln, n, tk, 16); if (nt > 16) nt = 16;
                i32 tx = ix + 14;
                for (u32 t = 0; t < nt; t++) {
                    char seg[64]; kmemcpy(seg, ln + tk[t].start, tk[t].len); seg[tk[t].len] = '\0';
                    gfx_str_role(tx, ty, seg, p->syn[tk[t].kind], FONT_ROLE_MONO, 0, FONT_W_REGULAR);
                    tx += gfx_str_role_width(seg, FONT_ROLE_MONO, 0, FONT_W_REGULAR);
                }
                ty += mlh;
                q = *e ? e + 1 : e;
            }
        } else {
            gfx_str_role_wrap(ix + 14, ty, iw - 28, ntext, p->builtin, FONT_ROLE_MONO, 0, FONT_W_REGULAR, 3);
        }
        iy += chh + 12;
    }
    gfx_clear_clip();
}

static void draw_code(window_t *w, estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    gfx_rect(x, y, wd, h, p->code);
    i32 mlh = gfx_role_line_h(FONT_ROLE_MONO, 2);
    s->lh = mlh * 13 / 10 + 3;
    s->chw = gfx_str_role_width("M", FONT_ROLE_MONO, 2, FONT_W_REGULAR);
    i32 gut = 56;
    s->code_x = x + gut; s->code_y = y + 12; s->code_h = h - 12;
    u32 vis = (u32)((h - 24) / s->lh); if (vis < 1) vis = 1;
    u32 total = line_of(w, w->text_len) + 1;
    u32 caret = w->cursor_pos > w->text_len ? w->text_len : w->cursor_pos;
    u32 cline = line_of(w, caret);
    if (w->scroll + vis > total) w->scroll = total > vis ? total - vis : 0;
    hit(s, rect_make(x, y, wd, h), EA_CODE, 0);
    cs_lang_t lang = tab_lang(&s->tabs[s->cur]);
    u32 off = line_offset(w, w->scroll);
    gfx_set_clip(x, y, wd, h);
    for (u32 ln = w->scroll; ln < total && ln < w->scroll + vis + 1; ln++) {
        i32 ly = s->code_y + (i32)(ln - w->scroll) * s->lh;
        u32 e = line_end(w, off);
        if (ln == cline) gfx_rect(x, ly - 2, wd, s->lh, p->curline);
        if (s->ran && !s->ok && s->err_line == ln + 1 && !kstrcmp(s->ran_path, s->tabs[s->cur].path))
            gfx_rect_blend(x, ly - 2, wd, s->lh, g_theme->error, 40);
        {   u32 sa, sb;
            if (w->sel_anchor != caret && (sa = w->sel_anchor < caret ? w->sel_anchor : caret,
                                           sb = w->sel_anchor < caret ? caret : w->sel_anchor, sb > off && sa <= e)) {
                u32 c0 = sa > off ? sa - off : 0, c1 = (sb < e ? sb : e) - off;
                i32 x1 = s->code_x + (i32)c1 * s->chw + (sb > e ? s->chw / 2 : 0);
                text_sel_band(s->code_x + (i32)c0 * s->chw, x1, ly - 2, s->lh);
            }
        }
        char num[12]; kutoa(ln + 1, num, 10);
        i32 nw = gfx_str_role_width(num, FONT_ROLE_MONO, 2, FONT_W_REGULAR);
        gfx_str_role(x + gut - 16 - nw, ly + (s->lh - mlh) / 2 - 2, num, ln == cline ? p->ink : p->gutter, FONT_ROLE_MONO, 2, FONT_W_REGULAR);
        u32 n = e - off; if (n > 240) n = 240;
        char buf[244];
        for (u32 i = 0; i < n; i++) buf[i] = w->text_buf[off + i] == '\t' ? ' ' : w->text_buf[off + i];
        cs_tok_t tk[64]; u32 nt = care_syntax_line(lang, buf, n, tk, 64); if (nt > 64) nt = 64;
        i32 tx = s->code_x;
        for (u32 t = 0; t < nt; t++) {
            char seg[244]; kmemcpy(seg, buf + tk[t].start, tk[t].len); seg[tk[t].len] = '\0';
            u32 col = p->syn[tk[t].kind];
            u32 after = tk[t].start + tk[t].len;
            if (tk[t].kind == CS_TEXT && after < n && buf[after] == '(' && seg[0] != ' ') col = p->builtin;   /* calls */
            gfx_str_role(tx, ly + (s->lh - mlh) / 2 - 2, seg, col, FONT_ROLE_MONO, 2, FONT_W_REGULAR);
            tx += (i32)tk[t].len * s->chw;
        }
        if (ln == cline && w->focused && w->tab == 0 && ((timer_ms() / 500) & 1) == 0)
            gfx_rect(s->code_x + (i32)(caret - off) * s->chw, ly, 2, s->lh - 6, g_theme->care);
        if (e >= w->text_len) break;
        off = e + 1;
    }
    gfx_clear_clip();
}

/* Panel header: Output + one tab per terminal, a "+" to add one, and a close
 * button for the whole panel. Returns the x where the tabs end. */
static void draw_pane_header(estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd) {
    const i32 hh = EPANE_HDR;
    i32 tx = x + 12, right = x + wd - 46;
    for (i32 i = -1; i < (i32)s->nterm; i++) {
        char nm[24];
        if (i < 0) kstrcpy(nm, "Output");
        else { char n[8]; kutoa(s->term_num[i], n, 10); kstrcpy(nm, "Terminal "); kstrcat(nm, n); }
        bool on = s->pane_tab == i;
        i32 tw = gfx_str_role_width(nm, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
        i32 cw = tw + 8 + (i >= 0 ? 22 : 0);
        if (tx + cw > right - 34) break;
        gfx_str_role(tx + 4, gfx_role_label_y(y, hh, FONT_ROLE_UI, 1, FONT_W_REGULAR), nm, on ? p->ink : p->muted, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
        if (on) gfx_rect(tx + 4, y + hh - 2, tw, 2, g_theme->care);
        if (i >= 0) {
            ui_glyph(UI_GLYPH_CLOSE, tx + tw + 10, y + (hh - 12) / 2, 12, p->muted);
            hit(s, rect_make(tx + tw + 6, y + 6, 22, hh - 8), EA_PTERM_CLOSE, i);
        }
        hit(s, rect_make(tx, y + 2, cw - (i >= 0 ? 22 : 0), hh - 2), EA_PTAB, i);
        tx += cw + 12;
    }
    if (s->nterm < ETERMS && tx + 30 < right) {
        ui_glyph(UI_GLYPH_PLUS, tx + 5, y + (hh - 16) / 2, 16, p->ink2);
        hit(s, rect_make(tx, y + 3, 28, hh - 6), EA_PADD, 0);
    }
    ui_glyph(UI_GLYPH_CLOSE, x + wd - 34, y + 11, 16, p->muted);
    hit(s, rect_make(x + wd - 42, y + 3, 32, 32), EA_OUT_CLOSE, 0);
}

/* The active terminal session, drawn in the panel body at the panel's width,
 * so dragging the top edge (or resizing the window) re-wraps it like the
 * Terminal app does. */
static void draw_terminal_pane(window_t *w, estate_t *s, i32 x, i32 y, i32 wd, i32 h) {
    window_t *tw = s->term[s->pane_tab];
    i32 by = y + EPANE_HDR, bh = h - EPANE_HDR;
    if (bh < 20) return;
    tw->rect = rect_make(x, by - TITLEBAR_H, wd, bh + TITLEBAR_H);   /* client rect == the body */
    tw->focused = w->focused && s->term_focus;
    s->pane_body = rect_make(x, by, wd, bh);
    gfx_set_clip(x, by, wd, bh);
    app_terminal_draw(tw);
    gfx_clear_clip();
    if (s->term_focus && w->focused) gfx_rect(x, by, 2, bh, g_theme->care);   /* focus edge */
}

static void draw_output(estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    gfx_rect(x, y, wd, h, p->strip);
    gfx_hline(x, y, wd, p->line);
    i32 hy = y, hh = EPANE_HDR;
    char st[48];
    if (s->ok) {
        char n[12]; kstrcpy(st, "Finished in ");
        kutoa(s->run_ms / 1000, n, 10); kstrcat(st, n); kstrcat(st, ".");
        u32 cs = (s->run_ms % 1000) / 10; if (cs < 10) kstrcat(st, "0");
        kutoa(cs, n, 10); kstrcat(st, n); kstrcat(st, " s");
    } else { char n[12]; kstrcpy(st, "Stopped at line "); kutoa(s->err_line, n, 10); kstrcat(st, n); }
    i32 sw = gfx_str_role_width(st, FONT_ROLE_UI, 1, FONT_W_BOLD);
    gfx_str_role(x + wd - 52 - sw, gfx_role_label_y(hy, hh, FONT_ROLE_UI, 1, FONT_W_BOLD), st, s->ok ? g_theme->success : g_theme->error, FONT_ROLE_UI, 1, FONT_W_BOLD);
    /* the last lines that fit */
    i32 mlh = gfx_role_line_h(FONT_ROLE_MONO, 1) + 4;
    i32 rows = (h - hh - 8) / mlh; if (rows < 1) rows = 1;
    u32 total = 0, len = (u32)kstrlen(s->out);
    for (u32 i = 0; i < len; i++) if (s->out[i] == '\n') total++;
    if (len && s->out[len - 1] != '\n') total++;
    u32 skip = total > (u32)rows ? total - (u32)rows : 0;
    const char *q = s->out;
    while (skip && *q) { if (*q == '\n') skip--; q++; }
    i32 ty = hy + hh + 4;
    gfx_set_clip(x, hy + hh, wd, h - hh);
    if (!*s->out) gfx_str_role(x + 16, ty, s->ok ? "(no output)" : "The script stopped before printing anything.", p->muted, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
    while (*q) {
        const char *e = q; while (*e && *e != '\n') e++;
        char ln[200]; u32 n = (u32)(e - q) < 199 ? (u32)(e - q) : 199;
        kmemcpy(ln, q, n); ln[n] = '\0';
        gfx_str_role(x + 16, ty, ln, p->syn[CS_TEXT], FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        ty += mlh;
        q = *e ? e + 1 : e;
    }
    gfx_clear_clip();
}

static void draw_panel(window_t *w, estate_t *s, const epal_t *p, i32 x, i32 y, i32 wd, i32 h) {
    s->pane_body = rect_make(0, 0, 0, 0);
    if (s->pane_tab >= 0 && (u32)s->pane_tab < s->nterm) {
        gfx_rect(x, y, wd, h, p->strip);
        gfx_hline(x, y, wd, p->line);
        draw_terminal_pane(w, s, x, y, wd, h);
    } else {
        draw_output(s, p, x, y, wd, h);
    }
    draw_pane_header(s, p, x, y, wd);
    hit(s, rect_make(x, y + EPANE_HDR, wd, h - EPANE_HDR), EA_PBODY, 0);
    hit(s, rect_make(x, y - 3, wd, 7), EA_SPLIT, 0);                 /* drag to resize */
    gfx_rect(x, y, wd, 1, s->split_drag ? g_theme->care : p->line);
}

void app_editor_draw(window_t *w){
    rect_t cr = wm_client_rect(w);
    estate_t *s = est(w);
    epal_t p = epal();
    gfx_rect(cr.x, cr.y, cr.w, cr.h, p.code);
    if (!s) return;
    s->nhits = 0;
    /* Another app (Files) may have loaded a file into this window. */
    if (kstrcmp(s->tabs[s->cur].path, w->editor_path)) {
        kstrcpy(s->tabs[s->cur].path, w->editor_path);
        s->tabs[s->cur].modified = w->editor_modified;
        if (w->editor_path[0]) set_explorer_dir(s, w->editor_path);
    }
    s->tabs[s->cur].modified = w->editor_modified;
    if (s->draft_due && (i32)(timer_ms() - s->draft_due) >= 0) { s->draft_due = 0; app_editor_write_draft(w); }

    i32 sb_h = TK_SBAR_H;
    i32 exw = cr.w >= 900 ? 200 : 0;
    i32 dw = (s->docs && cr.w >= 1180) ? 300 : 0;
    if (exw) draw_explorer(w, s, &p, cr.x, cr.y, exw, cr.h - sb_h);
    i32 mx = cr.x + exw + (exw ? 1 : 0), mw = cr.w - (mx - cr.x) - dw;
    if (dw) { gfx_set_clip(cr.x + cr.w - dw, cr.y, dw, cr.h - sb_h); draw_docs(s, &p, cr.x + cr.w - dw, cr.y, dw, cr.h - sb_h); gfx_clear_clip(); }

    /* Tabs */
    i32 th = 40;
    gfx_rect(mx, cr.y, mw, th, p.strip);
    i32 tx = mx + 8;
    for (u32 i = 0; i < s->ntabs; i++) {
        const etab_t *t = &s->tabs[i];
        bool on = i == s->cur;
        const char *nm = tab_name(t);
        i32 tw = gfx_str_role_width(nm, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR) + 28 + (on ? 26 : 0);
        if (tx + tw > mx + mw - 8) break;
        if (on) gfx_rect_rounded(tx, cr.y + 10, tw, th - 10 + 10, TK_R_CONTROL, p.code);
        bool mod = on ? w->editor_modified : t->modified;
        if (mod) gfx_circle_fill(tx + 14, cr.y + 6 + (th - 6) / 2, 3, g_theme->ac);
        gfx_str_role(tx + (mod ? 24 : 14), gfx_role_label_y(cr.y + 6, th - 6, FONT_ROLE_UI, 1, FONT_W_REGULAR), nm, on ? p.ink : p.muted, FONT_ROLE_UI, 1, on ? FONT_W_BOLD : FONT_W_REGULAR);
        if (on) {
            ui_glyph(UI_GLYPH_CLOSE, tx + tw - 24, cr.y + 6 + (th - 6 - 14) / 2, 14, p.muted);
            hit(s, rect_make(tx + tw - 28, cr.y + 6, 24, th - 6), EA_TAB_CLOSE, (i32)i);
        }
        hit(s, rect_make(tx, cr.y + 6, tw, th - 6), EA_TAB, (i32)i);
        tx += tw + 2;
    }

    /* Find / replace / path bar */
    i32 bar_h = w->tab ? 44 : 0;
    i32 by = cr.y + th;
    if (bar_h) {
        gfx_rect(mx, by, mw, bar_h, p.strip);
        gfx_hline(mx, by + bar_h - 1, mw, p.line);
        const char *lab = w->tab == 1 ? "Find" : w->tab == 2 ? "Find" : (s_save_mode ? "Save as" : "Open");
        gfx_str_role(mx + 16, gfx_role_label_y(by, bar_h, FONT_ROLE_UI, 1, FONT_W_BOLD), lab, p.ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
        i32 fx = mx + 90, fw = w->tab == 2 ? (mw - 90 - 200) / 2 : mw - 90 - 140;
        if (fw < 80) fw = 80;
        ui_field_frame(rect_make(fx, by + 6, fw, bar_h - 12), TK_R_BUTTON, w->tab != 2 || !s_replace_field);
        gfx_str_role_fit(fx + 10, gfx_role_label_y(by, bar_h, FONT_ROLE_MONO, 1, FONT_W_REGULAR), fw - 20, w->input_buf, p.ink, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        if (w->tab == 2) {
            i32 rx = fx + fw + 80;
            gfx_str_role(fx + fw + 14, gfx_role_label_y(by, bar_h, FONT_ROLE_UI, 1, FONT_W_BOLD), "Replace", p.ink2, FONT_ROLE_UI, 1, FONT_W_BOLD);
            ui_field_frame(rect_make(rx, by + 6, fw, bar_h - 12), TK_R_BUTTON, s_replace_field);
            gfx_str_role_fit(rx + 10, gfx_role_label_y(by, bar_h, FONT_ROLE_MONO, 1, FONT_W_REGULAR), fw - 20, w->input_buf + 128, p.ink, FONT_ROLE_MONO, 1, FONT_W_REGULAR);
        }
        const char *hint = w->tab == 2 ? "Tab switches - Esc" : "Enter - Esc";
        i32 hw = gfx_str_role_width(hint, FONT_ROLE_UI, 0, FONT_W_REGULAR);
        gfx_str_role(mx + mw - 16 - hw, gfx_role_label_y(by, bar_h, FONT_ROLE_UI, 0, FONT_W_REGULAR), hint, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    }

    /* Code + output */
    i32 code_y = by + bar_h;
    i32 avail = cr.y + cr.h - sb_h - code_y;                    /* code + panel */
    i32 max_pane = avail - 120;                                  /* keep >= 120 px of code */
    if (s->pane_h > max_pane) s->pane_h = max_pane;
    if (s->pane_h < EPANE_MIN) s->pane_h = EPANE_MIN;
    i32 out_h = (s->out_open && avail >= EPANE_MIN + 120) ? s->pane_h : 0;
    i32 code_h = avail - out_h;
    draw_code(w, s, &p, mx, code_y, mw, code_h);
    if (out_h) draw_panel(w, s, &p, mx, code_y + code_h, mw, out_h);
    else s->pane_body = rect_make(0, 0, 0, 0);

    /* Status bar: quiet, like every other window's. Language on the left;
     * position, indent and whether the file is saved on the right. */
    i32 sy = cr.y + cr.h - sb_h;
    gfx_rect(cr.x, sy, cr.w, sb_h, p.code);
    gfx_hline(cr.x, sy, cr.w, p.line);
    i32 ty = gfx_role_label_y(sy, sb_h, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    cs_lang_t lg = tab_lang(&s->tabs[s->cur]);
    gfx_str_role(cr.x + 12, ty, lg == CS_LANG_CARE ? "Care Language" : lg == CS_LANG_C ? "C" : "Plain text", p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    u32 caret = w->cursor_pos > w->text_len ? w->text_len : w->cursor_pos;
    char pos[64], n[12];
    kstrcpy(pos, "Ln "); kutoa(line_of(w, caret) + 1, n, 10); kstrcat(pos, n);
    kstrcat(pos, ", Col "); kutoa(caret - line_start(w, caret) + 1, n, 10); kstrcat(pos, n);
    kstrcat(pos, "  -  Spaces 4  -  ");
    kstrcat(pos, s->restored_ms && timer_ms() - s->restored_ms < 12000 ? "Restored unsaved changes"
                 : w->editor_modified ? "Unsaved" : "Saved");
    i32 pw = gfx_str_role_width(pos, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    gfx_str_role(cr.x + cr.w - 12 - pw, ty, pos, p.muted, FONT_ROLE_UI, 0, FONT_W_REGULAR);
    ui_dot(cr.x + cr.w - 12 - pw - 10, sy + sb_h / 2, 3, w->editor_modified ? g_theme->warning : g_theme->success);
}

/* -- Input -------------------------------------------------------------------------------- */
void app_editor_click(window_t *w, i32 x, i32 y, mouse_t *m) {
    (void)m;
    estate_t *s = est(w);
    if (!s) return;
    for (u32 k = s->nhits; k-- > 0;) {
        const ehit_t *h = &s->hits[k];
        if (!rect_contains(h->r, x, y)) continue;
        if (h->act != EA_TAB_CLOSE) s->close_armed = false;
        switch (h->act) {
        case EA_TAB:       tab_switch(w, s, (u32)h->arg); break;
        case EA_TAB_CLOSE: tab_close(w, s, (u32)h->arg); break;
        case EA_DIR_UP: {
            fs_node_t *d = vfs_resolve_path(s->dir);
            if (d && d->parent) { vfs_get_path(d->parent, s->dir, FS_PATH_MAX); if (!s->dir[0]) kstrcpy(s->dir, "/"); }
            break;
        }
        case EA_DIR: case EA_FILE: {
            fs_node_t *d = vfs_resolve_path(s->dir);
            if (!d || (u32)h->arg >= d->child_count) break;
            fs_node_t *c = d->children[h->arg];
            if (h->act == EA_DIR) { vfs_get_path(c, s->dir, FS_PATH_MAX); vfs_resolve_path(s->dir); }
            else tab_open_file(w, s, c);
            break;
        }
        case EA_OUT_CLOSE: s->out_open = false; s->term_focus = false; break;
        case EA_PTAB:
            s->pane_tab = (i32)h->arg;
            s->term_focus = h->arg >= 0;
            break;
        case EA_PADD:      term_add(s); break;
        case EA_PTERM_CLOSE: term_remove(s, (u32)h->arg); break;
        case EA_SPLIT:     s->split_drag = true; break;
        case EA_PBODY:
            if (pane_term_active(s)) {
                s->term_focus = true;
                app_terminal_click(s->term[s->pane_tab], x, y);
            }
            break;
        case EA_CODE: {
            s->term_focus = false;
            if (s->lh <= 0) break;
            u32 pos = ed_pos_at(w, s, x, y);
            tedit_t t = win_tedit(w, true);
            tedit_click(&t, pos, gui_click_count(x, y), keyboard_shift_held(), (tdrag_t *)&w->tdrag);
            win_tedit_store(w, &t);
            s->sel_drag = true; w->text_drag = true;
            if (w->tab) w->tab = 0;
            break;
        }
        default: break;
        }
        return;
    }
}

/* Keep the caret's line on screen. */
static void follow_caret(window_t *w, estate_t *s) {
    if (!s || s->lh <= 0) return;
    u32 vis = (u32)((s->code_h - 12) / s->lh); if (vis < 1) vis = 1;
    u32 cl = line_of(w, w->cursor_pos);
    if (cl < w->scroll) w->scroll = cl;
    else if (cl >= w->scroll + vis) w->scroll = cl - vis + 1;
}

static void editor_key(window_t *w, char c);
/* Every key that changes a file schedules a draft refresh 1.5 s later; more
 * typing pushes it back, so drafts are written when typing pauses. */
void app_editor_key(window_t *w, char c){
    bool was = w->editor_modified;
    u32 len0 = w->text_len;
    editor_key(w, c);
    estate_t *s = (estate_t *)w->app_state;
    if (s && (w->editor_modified != was || (w->editor_modified && w->text_len != len0) || (w->editor_modified && c >= 32)))
        s->draft_due = timer_ms() + 1500;
}

static void editor_key(window_t *w, char c){
    estate_t *s = est(w);
    u8 k = (u8)c;
    if (s && s->term_focus && pane_term_active(s)) {
        /* A terminal has the keyboard. The editor's own shortcuts still work;
         * the ones that act on the file hand focus back to the code first. */
        if (c == 0x0B) { s->out_open = false; s->term_focus = false; return; }        /* Ctrl+K: hide */
        if (c == 0x0E) { term_add(s); return; }                                         /* Ctrl+N: new terminal */
        if (c == 0x17) { term_remove(s, (u32)s->pane_tab); return; }                    /* Ctrl+W: close terminal */
        if (c == 0x05 || c == 0x13 || c == 0x06 || c == 0x12 || c == 0x0F) s->term_focus = false;
        else if (c != 0x02) { app_terminal_key(s->term[s->pane_tab], c); return; }
    }
    if (s && c == 0x0B) { term_toggle(s); return; }                  /* Ctrl+K: terminal panel */
    if (s && c == 0x0E) { term_add(s); return; }                     /* Ctrl+N: new terminal */
    if (c == 0x02) { if (s) s->docs = !s->docs; return; }            /* Ctrl+B: docs panel */
    if (c == 0x05) { if (s) editor_run(w, s); return; }             /* Ctrl+E: Run */
    if (c == 0x17) { if (s) tab_close(w, s, s->cur); return; }      /* Ctrl+W: close tab */
    if (c == 0x06) { w->tab = 1; w->input_buf[0] = '\0'; w->input_len = 0; return; }   /* Ctrl+F */
    if (c == 0x12) { w->tab = 2; w->cursor_pos = w->cursor_pos; w->input_buf[0] = '\0'; w->input_len = 0; w->input_buf[128] = '\0'; return; }
    if (c == 0x0F) {                                                 /* Ctrl+O: Open */
        w->tab = 3; s_save_mode = false;
        kstrncpy(w->input_buf, w->editor_path, 127); w->input_buf[127] = '\0';
        w->input_len = (u32)kstrlen(w->input_buf);
        if (s) s->close_armed = false;
        return;
    }

    /* Find / replace / open-save bars. */
    if (w->tab == 1 || w->tab == 2 || w->tab == 3) {
        if (c == 0x1B) { w->tab = 0; return; }
        if (w->tab == 2 && c == '\t') { s_replace_field = !s_replace_field; return; }
        char *buf = (w->tab == 2 && s_replace_field) ? w->input_buf + 128 : w->input_buf;
        u32 len = (u32)kstrlen(buf);
        if (c == '\n') {
            if (w->tab == 1) editor_find(w);
            else if (w->tab == 2) editor_replace_first(w);
            else {
                w->input_buf[w->input_len] = '\0';
                if (s_save_mode) editor_save_to_path(w, w->input_buf);
                else {
                    fs_node_t *f = vfs_resolve_path(w->input_buf);
                    if (f && f->type == FS_FILE && s) { tab_open_file(w, s, f); w->tab = 0; }
                    else notify_push("CareStudio", "File not found", g_theme->error);
                }
                s_save_mode = false;
            }
            return;
        }
        if (c == '\b') { if (len) buf[len - 1] = '\0'; }
        else if (c >= 32 && c < 127 && len < 126) { buf[len] = c; buf[len + 1] = '\0'; }
        if (buf == w->input_buf) w->input_len = (u32)kstrlen(w->input_buf);
        return;
    }

    if (c == 0x13) {                                                 /* Ctrl+S */
        if (w->editor_path[0]) editor_save_to_path(w, w->editor_path);
        else {
            w->tab = 3; s_save_mode = true;
            char home[64]; app_home_path(home); kstrcpy(w->input_buf, home); kstrcat(w->input_buf, "/untitled.cl");
            w->input_len = (u32)kstrlen(w->input_buf);
        }
        return;
    }

    /* The code: the shared engine (gui/tedit.h) plus the editor's own habits. */
    u32 mods = te_mods();
    bool shift = (mods & TE_SHIFT) != 0;
    tedit_t t = win_tedit(w, true);
    u32 cp = t.caret;
    int res = TE_NONE;
    if (k == KEY_NAV_HOME && !(mods & TE_CTRL)) {                     /* smart home */
        u32 ls = tedit_line_start(&t, cp), fi = ls;
        while (fi < t.len && t.buf[fi] == ' ') fi++;
        tedit_set_caret(&t, cp == fi ? ls : fi, shift);
        res = TE_MOVED;
    } else if (k == KEY_NAV_UP || k == KEY_NAV_DOWN || k == KEY_NAV_PGUP || k == KEY_NAV_PGDN) {
        u32 step = 1;
        if ((k == KEY_NAV_PGUP || k == KEY_NAV_PGDN) && s && s->lh > 0) step = (u32)((s->code_h - 12) / s->lh) - 1;
        if (step < 1) step = 1;
        bool up = k == KEY_NAV_UP || k == KEY_NAV_PGUP;
        u32 ln = line_of(w, cp), col = cp - line_start(w, cp);
        u32 total = line_of(w, w->text_len);
        ln = up ? (ln > step ? ln - step : 0) : (ln + step > total ? total : ln + step);
        u32 ls = line_offset(w, ln), le = line_end(w, ls);
        tedit_set_caret(&t, ls + (col < le - ls ? col : le - ls), shift);
        res = TE_MOVED;
    } else if (c == '\b' && !tedit_has_sel(&t) && cp && !(mods & TE_CTRL)) {
        /* Backspace in leading spaces removes a whole indent step. */
        u32 ls = line_start(w, cp);
        bool lead = cp - ls >= 4 && (cp - ls) % 4 == 0;
        for (u32 i = ls; i < cp && lead; i++) if (t.buf[i] != ' ') lead = false;
        if (lead) { tedit_set_caret(&t, cp - 4, false); tedit_set_caret(&t, cp, true); tedit_delete_sel(&t); res = TE_EDITED; }
        else res = tedit_key(&t, c, mods);
    } else if (c == '\n') {                                           /* keep the indent; one more after { */
        u32 a, b; tedit_sel(&t, &a, &b);
        u32 ls = line_start(w, a), indent = 0;
        while (ls + indent < a && t.buf[ls + indent] == ' ') indent++;
        i32 q = (i32)a - 1;
        while (q >= (i32)ls && t.buf[q] == ' ') q--;
        if (q >= (i32)ls && t.buf[q] == '{') indent += 4;
        char ins[128]; u32 n = 0;
        ins[n++] = '\n';
        for (u32 i = 0; i < indent && n < 127; i++) ins[n++] = ' ';
        tedit_undo_break(&t); tedit_insert(&t, ins, n); tedit_undo_break(&t);
        res = TE_EDITED;
    } else if (c == '\t') {
        tedit_insert(&t, "    ", 4);
        res = TE_EDITED;
    } else if (c == '}' && !tedit_has_sel(&t)) {                      /* a closing brace steps back */
        u32 ls = line_start(w, cp);
        bool only = cp - ls >= 4;
        for (u32 i = ls; i < cp; i++) if (t.buf[i] != ' ') only = false;
        if (only) { tedit_set_caret(&t, cp - 4, false); tedit_set_caret(&t, cp, true); }
        tedit_insert(&t, "}", 1);
        res = TE_EDITED;
    } else {
        if (c == 0x03 || c == 0x18) clip_set_source(APP_EDITOR);
        res = tedit_key(&t, c, mods);
        clip_set_source(APP_NONE);
    }
    win_tedit_store(w, &t);
    if (res == TE_EDITED) w->editor_modified = true;
    if (res != TE_NONE) follow_caret(w, s);
}

/* -- Panel resize and wheel ------------------------------------------------------------ */
/* Button held: drag the panel's top edge to resize it. */
void app_editor_drag(window_t *w, i32 x, i32 y) {
    estate_t *s = (estate_t *)w->app_state;
    if (s && s->sel_drag && !s->split_drag) {                      /* select by dragging */
        tedit_t t = win_tedit(w, true);
        tedit_drag(&t, ed_pos_at(w, s, x, y), (const tdrag_t *)&w->tdrag);
        win_tedit_store(w, &t);
        follow_caret(w, s);
        return;
    }
    if (!s || !s->split_drag) return;
    rect_t cr = wm_client_rect(w);
    i32 bottom = cr.y + cr.h - 30;                       /* status bar */
    s->pane_h = bottom - y;
    if (s->pane_h < EPANE_MIN) s->pane_h = EPANE_MIN;
    i32 max_pane = cr.h - 30 - 40 - 120;
    if (s->pane_h > max_pane) s->pane_h = max_pane;
}

void app_editor_release(window_t *w) {
    estate_t *s = (estate_t *)w->app_state;
    if (s) { s->split_drag = false; s->sel_drag = false; }
}

/* Right-click in the code: the text menu (the caret moves there first unless
 * the click is inside the selection). True if it was the code. */
bool app_editor_rclick(window_t *w, i32 x, i32 y) {
    estate_t *s = est(w);
    if (!s || s->lh <= 0 || w->tab || pane_term_active(s) && s->term_focus) return false;
    if (x < s->code_x - 56 || y < s->code_y - 12 || y > s->code_y + s->code_h) return false;
    tedit_t t = win_tedit(w, true);
    u32 pos = ed_pos_at(w, s, x, y), a, b;
    if (!tedit_sel(&t, &a, &b) || pos < a || pos > b) tedit_set_caret(&t, pos, false);
    win_tedit_store(w, &t);
    textmenu_open(w, x, y, TM_EDITABLE | (tedit_has_sel(&t) ? TM_HAS_SEL : 0) |
                           (tedit_can_undo(&t) ? TM_UNDO : 0) | (tedit_can_redo(&t) ? TM_REDO : 0));
    return true;
}

/* Wheel over the terminal scrolls its scrollback; returns true if consumed. */
bool app_editor_scroll(window_t *w, i32 x, i32 y, i32 delta) {
    estate_t *s = (estate_t *)w->app_state;
    if (!s || !pane_term_active(s) || !rect_contains(s->pane_body, x, y)) return false;
    app_terminal_scroll(s->term[s->pane_tab], delta * 3);
    return true;
}

/* Open `path` in a tab of this Editor window (used by file associations and
 * drag-and-drop). */
bool app_editor_open_path(window_t *w, const char *path) {
    estate_t *s = est(w);
    fs_node_t *f = path ? vfs_resolve_path(path) : NULL;
    if (!s || !f || f->type != FS_FILE) return false;
    tab_open_file(w, s, f);
    return true;
}
