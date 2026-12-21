/* CareOS gui/tedit.h -- the shared text-editing engine.
 *
 * One model for every place you type: a caret and an anchor (a selection is
 * the text between them), word jumps, select word/line/all, Ctrl+A/C/X/V and
 * Ctrl+Z/Y with an undo history. It edits a caller-owned buffer; apps keep
 * their own storage and drawing, and only map a pointer position to a byte
 * offset. Pure apart from kmalloc and the clipboard (host-tested).
 */
#ifndef CAREOS_TEDIT_H
#define CAREOS_TEDIT_H

#include "kernel.h"

#ifndef KEY_NAV_UP
#define KEY_NAV_UP     0x80
#define KEY_NAV_DOWN   0x81
#define KEY_NAV_RIGHT  0x82
#define KEY_NAV_LEFT   0x83
#define KEY_NAV_HOME   0x84
#define KEY_NAV_END    0x85
#define KEY_NAV_DELETE 0x7F
#endif

/* Modifier flags for tedit_key. */
#define TE_SHIFT 1u
#define TE_CTRL  2u

/* What tedit_key did. */
#define TE_NONE   0     /* not a key the engine handles: the app's turn */
#define TE_MOVED  1     /* caret or selection changed, or text was copied */
#define TE_EDITED 2     /* the text changed */

typedef struct tundo tundo_t;

typedef struct tedit {
    char    *buf;          /* not NUL-terminated by the engine */
    u32      len, cap;     /* cap: the most bytes buf can hold */
    u32      caret, anchor;/* equal: no selection */
    bool     multiline;    /* false: pasted newlines become spaces, Enter is the app's */
    tundo_t *undo;         /* NULL: no undo */
    /* Optional: make room for need bytes (may move buf); false = no room. */
    bool   (*reserve)(struct tedit *t, u32 need);
    void    *ctx;          /* for reserve */
} tedit_t;

tundo_t *tedit_undo_new(void);
void     tedit_undo_free(tundo_t *u);
void     tedit_undo_clear(tundo_t *u);
void     tedit_undo_break(tedit_t *t);   /* the next edit starts a new undo step */

bool tedit_has_sel(const tedit_t *t);
u32  tedit_sel(const tedit_t *t, u32 *a, u32 *b);   /* ordered range; returns its length */
void tedit_set_caret(tedit_t *t, u32 pos, bool extend);
void tedit_select_all(tedit_t *t);
void tedit_select_word(tedit_t *t, u32 pos);
void tedit_select_line(tedit_t *t, u32 pos);
u32  tedit_word_left(const tedit_t *t, u32 pos);
u32  tedit_word_right(const tedit_t *t, u32 pos);
u32  tedit_line_start(const tedit_t *t, u32 pos);
u32  tedit_line_end(const tedit_t *t, u32 pos);

bool tedit_insert(tedit_t *t, const char *s, u32 n);   /* replaces the selection */
bool tedit_delete_sel(tedit_t *t);
bool tedit_copy(tedit_t *t);
bool tedit_cut(tedit_t *t);
bool tedit_paste(tedit_t *t);
bool tedit_undo(tedit_t *t);
bool tedit_redo(tedit_t *t);
bool tedit_can_undo(const tedit_t *t);
bool tedit_can_redo(const tedit_t *t);

/* Ctrl+A/C/X/V/Z/Y, Backspace, Delete, Left/Right/Home/End (with Shift and
 * Ctrl), printable characters, and Enter/Tab when multiline. */
int  tedit_key(tedit_t *t, char c, u32 mods);

/* Mouse: 1 click puts the caret (Shift extends), 2 select a word, 3 a line;
 * dragging extends from where the press was. */
/* What a press picked, so a drag after a double or triple click grows the
 * selection by whole words or lines. Kept by the caller between events. */
typedef struct { u8 unit; u32 a, b; } tdrag_t;   /* unit: 1 char, 2 word, 3 line */
void tedit_click(tedit_t *t, u32 pos, u32 clicks, bool shift, tdrag_t *d);   /* d may be NULL */
void tedit_drag(tedit_t *t, u32 pos, const tdrag_t *d);                     /* d NULL: by character */

#endif
