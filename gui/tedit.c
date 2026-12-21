/* CareOS gui/tedit.c -- the shared text-editing engine (see tedit.h).
 *
 * Undo keeps up to TU_MAX steps. Each step is one replace: at pos, the bytes
 * that were removed and the bytes that were put in, plus the caret and anchor
 * from before, so undoing a replaced selection brings the selection back.
 * Typing a word and a run of Backspace or Delete each make one step.
 */
#include "tedit.h"

bool clip_set_text(const char *s, u32 len, bool cut);
const char *clip_text(u32 *len);

#define TU_MAX 128

enum { UK_EDIT, UK_TYPE, UK_BACK, UK_FWD };

typedef struct {
    u32   pos;
    char *del; u32 dn;
    char *ins; u32 in;
    u32   c0, a0;          /* caret and anchor before */
    u8    kind;
} urec_t;

struct tundo {
    urec_t r[TU_MAX];
    u32    n, cur;         /* r[0..cur) are applied; r[cur..n) can be redone */
    bool   open;           /* the last step may still grow */
};

/* ---- small helpers -------------------------------------------------------- */
static void bmove(char *d, const char *s, u32 n) {
    if (d < s) for (u32 i = 0; i < n; i++) d[i] = s[i];
    else if (d > s) for (u32 i = n; i-- > 0;) d[i] = s[i];
}
static char *bdup(const char *s, u32 n) {
    char *p = (char *)kmalloc(n ? n : 1);
    if (p) bmove(p, s, n);
    return p;
}
static bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || (u8)c >= 0x80;
}
static bool is_space(char c) { return c == ' ' || c == '\t'; }
static u32 clampu(u32 v, u32 hi) { return v > hi ? hi : v; }

/* Replace rm bytes at pos with s[0..n). No undo. */
static bool raw_replace(tedit_t *t, u32 pos, u32 rm, const char *s, u32 n) {
    if (pos > t->len) pos = t->len;
    if (rm > t->len - pos) rm = t->len - pos;
    u32 nl = t->len - rm + n;
    if (nl > t->cap && (!t->reserve || !t->reserve(t, nl) || nl > t->cap)) return false;
    bmove(t->buf + pos + n, t->buf + pos + rm, t->len - pos - rm);
    if (n) bmove(t->buf + pos, s, n);
    t->len = nl;
    return true;
}

/* ---- undo store ----------------------------------------------------------- */
tundo_t *tedit_undo_new(void) {
    tundo_t *u = (tundo_t *)kmalloc(sizeof *u);
    if (!u) return NULL;
    u->n = u->cur = 0; u->open = false;
    return u;
}
static void rec_free(urec_t *r) { if (r->del) kfree(r->del); if (r->ins) kfree(r->ins); r->del = r->ins = NULL; }
void tedit_undo_clear(tundo_t *u) {
    if (!u) return;
    for (u32 i = 0; i < u->n; i++) rec_free(&u->r[i]);
    u->n = u->cur = 0; u->open = false;
}
void tedit_undo_free(tundo_t *u) { if (u) { tedit_undo_clear(u); kfree(u); } }
void tedit_undo_break(tedit_t *t) { if (t->undo) t->undo->open = false; }

static urec_t *push(tundo_t *u) {
    for (u32 i = u->cur; i < u->n; i++) rec_free(&u->r[i]);   /* a new edit ends the redo history */
    u->n = u->cur;
    if (u->n == TU_MAX) {                                       /* forget the oldest step */
        rec_free(&u->r[0]);
        for (u32 i = 1; i < u->n; i++) u->r[i - 1] = u->r[i];
        u->n--;
    }
    urec_t *r = &u->r[u->n++];
    u->cur = u->n;
    r->del = r->ins = NULL; r->dn = r->in = 0;
    return r;
}
static urec_t *top_open(tundo_t *u, u8 kind) {
    if (!u || !u->open || !u->cur || u->cur != u->n) return NULL;
    urec_t *r = &u->r[u->cur - 1];
    return r->kind == kind ? r : NULL;
}
static bool grow_str(char **p, u32 *n, const char *s, u32 k, bool front) {
    char *q = (char *)kmalloc(*n + k);
    if (!q) return false;
    if (front) { bmove(q, s, k); bmove(q + k, *p, *n); }
    else       { bmove(q, *p, *n); bmove(q + *n, s, k); }
    kfree(*p); *p = q; *n += k;
    return true;
}

/* An edit through the undo store. kind decides whether it may join the last step. */
static bool edit(tedit_t *t, u32 pos, u32 rm, const char *s, u32 n, u8 kind) {
    if (pos > t->len) pos = t->len;
    if (rm > t->len - pos) rm = t->len - pos;
    char *removed = rm ? bdup(t->buf + pos, rm) : NULL;
    if (rm && !removed) return false;
    u32 c0 = t->caret, a0 = t->anchor;
    if (!raw_replace(t, pos, rm, s, n)) { if (removed) kfree(removed); return false; }
    tundo_t *u = t->undo;
    if (u) {
        urec_t *r = NULL;
        if (kind == UK_TYPE && !rm && n == 1) {
            urec_t *p = top_open(u, UK_TYPE);
            bool word_ends = p && p->in && is_space(p->ins[p->in - 1]) && !is_space(s[0]);
            if (p && p->pos + p->in == pos && !word_ends && grow_str(&p->ins, &p->in, s, 1, false)) r = p;
        } else if (kind == UK_BACK && rm == 1 && !n) {
            urec_t *p = top_open(u, UK_BACK);
            if (p && p->pos == pos + 1 && grow_str(&p->del, &p->dn, removed, 1, true)) { p->pos = pos; r = p; }
        } else if (kind == UK_FWD && rm == 1 && !n) {
            urec_t *p = top_open(u, UK_FWD);
            if (p && p->pos == pos && grow_str(&p->del, &p->dn, removed, 1, false)) r = p;
        }
        if (r) { if (removed) kfree(removed); }
        else {
            r = push(u);
            r->pos = pos; r->del = removed; r->dn = rm;
            r->ins = n ? bdup(s, n) : NULL; r->in = n;
            r->c0 = c0; r->a0 = a0; r->kind = kind;
            removed = NULL;
        }
        u->open = kind != UK_EDIT;
    } else if (removed) kfree(removed);
    t->caret = t->anchor = pos + n;
    return true;
}

bool tedit_can_undo(const tedit_t *t) { return t->undo && t->undo->cur > 0; }
bool tedit_can_redo(const tedit_t *t) { return t->undo && t->undo->cur < t->undo->n; }

bool tedit_undo(tedit_t *t) {
    if (!tedit_can_undo(t)) return false;
    urec_t *r = &t->undo->r[t->undo->cur - 1];
    if (!raw_replace(t, r->pos, r->in, r->del, r->dn)) return false;
    t->undo->cur--; t->undo->open = false;
    t->caret = clampu(r->c0, t->len); t->anchor = clampu(r->a0, t->len);
    return true;
}
bool tedit_redo(tedit_t *t) {
    if (!tedit_can_redo(t)) return false;
    urec_t *r = &t->undo->r[t->undo->cur];
    if (!raw_replace(t, r->pos, r->dn, r->ins, r->in)) return false;
    t->undo->cur++; t->undo->open = false;
    t->caret = t->anchor = r->pos + r->in;
    return true;
}

/* ---- caret and selection -------------------------------------------------- */
bool tedit_has_sel(const tedit_t *t) { return t->caret != t->anchor; }
u32 tedit_sel(const tedit_t *t, u32 *a, u32 *b) {
    u32 x = clampu(t->caret, t->len), y = clampu(t->anchor, t->len);
    if (x > y) { u32 k = x; x = y; y = k; }
    if (a) *a = x;
    if (b) *b = y;
    return y - x;
}
void tedit_set_caret(tedit_t *t, u32 pos, bool extend) {
    t->caret = clampu(pos, t->len);
    if (!extend) t->anchor = t->caret;
    tedit_undo_break(t);
}
void tedit_select_all(tedit_t *t) { t->anchor = 0; t->caret = t->len; tedit_undo_break(t); }

u32 tedit_line_start(const tedit_t *t, u32 pos) {
    pos = clampu(pos, t->len);
    while (pos > 0 && t->buf[pos - 1] != '\n') pos--;
    return pos;
}
u32 tedit_line_end(const tedit_t *t, u32 pos) {
    pos = clampu(pos, t->len);
    while (pos < t->len && t->buf[pos] != '\n') pos++;
    return pos;
}
u32 tedit_word_left(const tedit_t *t, u32 pos) {
    pos = clampu(pos, t->len);
    while (pos > 0 && !is_word(t->buf[pos - 1])) pos--;
    while (pos > 0 && is_word(t->buf[pos - 1])) pos--;
    return pos;
}
u32 tedit_word_right(const tedit_t *t, u32 pos) {
    pos = clampu(pos, t->len);
    while (pos < t->len && !is_word(t->buf[pos])) pos++;
    while (pos < t->len && is_word(t->buf[pos])) pos++;
    return pos;
}
void tedit_select_word(tedit_t *t, u32 pos) {
    pos = clampu(pos, t->len);
    if (!t->len) { tedit_set_caret(t, 0, false); return; }
    if (pos == t->len) pos--;
    char c = t->buf[pos];
    bool w = is_word(c), sp = is_space(c);
    u32 a = pos, b = pos;
    if (w)       { while (a > 0 && is_word(t->buf[a - 1])) a--;   while (b < t->len && is_word(t->buf[b])) b++; }
    else if (sp) { while (a > 0 && is_space(t->buf[a - 1])) a--;  while (b < t->len && is_space(t->buf[b])) b++; }
    else b = pos + 1;
    t->anchor = a; t->caret = b; tedit_undo_break(t);
}
void tedit_select_line(tedit_t *t, u32 pos) {
    if (!t->multiline) { tedit_select_all(t); return; }
    u32 a = tedit_line_start(t, pos), b = tedit_line_end(t, pos);
    if (b < t->len) b++;
    t->anchor = a; t->caret = b; tedit_undo_break(t);
}

/* ---- editing -------------------------------------------------------------- */
bool tedit_insert(tedit_t *t, const char *s, u32 n) {
    u32 a, b; tedit_sel(t, &a, &b);
    return edit(t, a, b - a, s, n, (b == a && n == 1 && s[0] != '\n') ? UK_TYPE : UK_EDIT);
}
bool tedit_delete_sel(tedit_t *t) {
    u32 a, b;
    if (!tedit_sel(t, &a, &b)) return false;
    return edit(t, a, b - a, "", 0, UK_EDIT);
}
bool tedit_copy(tedit_t *t) {
    u32 a, b, n = tedit_sel(t, &a, &b);
    return n && clip_set_text(t->buf + a, n, false);
}
bool tedit_cut(tedit_t *t) {
    u32 a, b, n = tedit_sel(t, &a, &b);
    if (!n || !clip_set_text(t->buf + a, n, true)) return false;
    return tedit_delete_sel(t);
}
bool tedit_paste(tedit_t *t) {
    u32 n = 0;
    const char *s = clip_text(&n);
    if (!s || !n) return false;
    char *tmp = (char *)kmalloc(n);
    if (!tmp) return false;
    u32 k = 0;
    for (u32 i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\r') { if (i + 1 < n && s[i + 1] == '\n') continue; c = '\n'; }
        if (c == '\n' && !t->multiline) c = ' ';
        if ((u8)c < 32 && c != '\n' && c != '\t') continue;
        tmp[k++] = c;
    }
    tedit_undo_break(t);
    bool ok = k && tedit_insert(t, tmp, k);
    tedit_undo_break(t);
    kfree(tmp);
    return ok;
}

static void erase(tedit_t *t, bool back, bool word) {
    if (tedit_has_sel(t)) { tedit_delete_sel(t); return; }
    u32 c = clampu(t->caret, t->len);
    if (back) {
        if (!c) return;
        u32 to = word ? tedit_word_left(t, c) : c - 1;
        if (word) edit(t, to, c - to, "", 0, UK_EDIT);
        else      edit(t, to, 1, "", 0, UK_BACK);
    } else {
        if (c >= t->len) return;
        u32 to = word ? tedit_word_right(t, c) : c + 1;
        if (word) edit(t, c, to - c, "", 0, UK_EDIT);
        else      edit(t, c, 1, "", 0, UK_FWD);
        t->caret = t->anchor = c;
    }
}

int tedit_key(tedit_t *t, char c, u32 mods) {
    bool shift = (mods & TE_SHIFT) != 0, ctrl = (mods & TE_CTRL) != 0;
    u8 k = (u8)c;
    u32 a, b;
    switch (k) {
    case 0x01: tedit_select_all(t); return TE_MOVED;                          /* Ctrl+A */
    case 0x03: tedit_copy(t); return TE_MOVED;                                /* Ctrl+C */
    case 0x18: return tedit_cut(t) ? TE_EDITED : TE_MOVED;                    /* Ctrl+X */
    case 0x16: return tedit_paste(t) ? TE_EDITED : TE_MOVED;                  /* Ctrl+V */
    case 0x1A: return (shift ? tedit_redo(t) : tedit_undo(t)) ? TE_EDITED : TE_MOVED;   /* Ctrl+Z */
    case 0x19: return tedit_redo(t) ? TE_EDITED : TE_MOVED;                   /* Ctrl+Y */
    case '\b': erase(t, true, ctrl); return TE_EDITED;
    case KEY_NAV_DELETE: erase(t, false, ctrl); return TE_EDITED;
    case KEY_NAV_LEFT:
        if (tedit_has_sel(t) && !shift) { tedit_sel(t, &a, &b); tedit_set_caret(t, a, false); return TE_MOVED; }
        tedit_set_caret(t, ctrl ? tedit_word_left(t, t->caret) : (t->caret ? t->caret - 1 : 0), shift);
        return TE_MOVED;
    case KEY_NAV_RIGHT:
        if (tedit_has_sel(t) && !shift) { tedit_sel(t, &a, &b); tedit_set_caret(t, b, false); return TE_MOVED; }
        tedit_set_caret(t, ctrl ? tedit_word_right(t, t->caret) : t->caret + 1, shift);
        return TE_MOVED;
    case KEY_NAV_HOME:
        tedit_set_caret(t, (t->multiline && !ctrl) ? tedit_line_start(t, t->caret) : 0, shift);
        return TE_MOVED;
    case KEY_NAV_END:
        tedit_set_caret(t, (t->multiline && !ctrl) ? tedit_line_end(t, t->caret) : t->len, shift);
        return TE_MOVED;
    default: break;
    }
    if (c == '\n' || c == '\t') {
        if (!t->multiline) return TE_NONE;
        tedit_undo_break(t);
        tedit_insert(t, &c, 1);
        tedit_undo_break(t);
        return TE_EDITED;
    }
    if (k >= 32 && k < 127) { tedit_insert(t, &c, 1); return TE_EDITED; }
    return TE_NONE;
}

void tedit_click(tedit_t *t, u32 pos, u32 clicks, bool shift, tdrag_t *d) {
    if (clicks >= 3) tedit_select_line(t, pos);
    else if (clicks == 2) tedit_select_word(t, pos);
    else tedit_set_caret(t, pos, shift);
    if (d) {
        d->unit = clicks >= 3 ? 3 : clicks == 2 ? 2 : 1;
        d->a = t->anchor < t->caret ? t->anchor : t->caret;
        d->b = t->anchor < t->caret ? t->caret : t->anchor;
    }
}
/* The word or line around pos. */
static void unit_range(const tedit_t *t, u8 unit, u32 pos, u32 *a, u32 *b) {
    tedit_t tmp = *t;
    tmp.undo = NULL;
    if (unit >= 3) tedit_select_line(&tmp, pos); else tedit_select_word(&tmp, pos);
    *a = tmp.anchor < tmp.caret ? tmp.anchor : tmp.caret;
    *b = tmp.anchor < tmp.caret ? tmp.caret : tmp.anchor;
}
void tedit_drag(tedit_t *t, u32 pos, const tdrag_t *d) {
    pos = clampu(pos, t->len);
    if (!d || d->unit < 2) { t->caret = pos; return; }
    u32 ua, ub;
    unit_range(t, d->unit, pos, &ua, &ub);
    if (pos >= d->a) { t->anchor = d->a; t->caret = ub > d->b ? ub : d->b; }
    else             { t->anchor = d->b; t->caret = ua; }
}
