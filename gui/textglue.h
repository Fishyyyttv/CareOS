/* CareOS gui/textglue.h -- tedit for apps: a window's text as a tedit_t,
 * click counting for double/triple clicks, and the text right-click menu. */
#ifndef CAREOS_TEXTGLUE_H
#define CAREOS_TEXTGLUE_H

#include "gui.h"
#include "tedit.h"

/* The window's text_buf/text_len/cursor_pos/sel_anchor/undo as an editor.
 * Call win_tedit_store after editing to write the state back. */
tedit_t win_tedit(window_t *w, bool multiline);
void    win_tedit_store(window_t *w, const tedit_t *t);

/* A fixed char[] field (NUL-terminated) as an editor; caret/anchor/undo are
 * the caller's. cap counts the NUL. */
tedit_t field_tedit(char *buf, u32 cap, u32 caret, u32 anchor, struct tundo **undo);
void    field_tedit_store(const tedit_t *t, u32 *caret, u32 *anchor);

u32  te_mods(void);                        /* TE_SHIFT / TE_CTRL held now */
u32  gui_click_count(i32 x, i32 y);        /* 1, 2 or 3: call once per press */

/* Undo, Redo, Cut, Copy, Paste, Select all for window w at (x, y). A pick is
 * sent to the window as its Ctrl key (Ctrl+Z, Ctrl+X, ...). */
#define TM_EDITABLE 1u
#define TM_HAS_SEL  2u
#define TM_UNDO     4u
#define TM_REDO     8u
#define TM_NO_CUT  16u     /* a prompt: Paste, but no Undo/Redo/Cut */
void textmenu_open(window_t *w, i32 x, i32 y, u32 flags);

/* Draw a selection band behind text: x0..x1 on a row at y, h tall. */
void text_sel_band(i32 x0, i32 x1, i32 y, i32 h);

#endif
