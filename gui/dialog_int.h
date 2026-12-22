/* CareOS gui/dialog_int.h -- what the dialogs share (dialog.c), for pickfile.c. */
#ifndef CAREOS_DIALOG_INT_H
#define CAREOS_DIALOG_INT_H
#include "gui.h"
#define PAD 28
#define BTN_H 44
typedef struct { u32 *bg; i32 w, h; u32 t0; } backdrop_t;
void dlg_backdrop_begin(backdrop_t *b);
void dlg_backdrop_draw(const backdrop_t *b);
void dlg_backdrop_end(backdrop_t *b);
void dlg_card(rect_t c);
void dlg_buttons(rect_t card, const char *const *labels, u32 n, rect_t *out);   /* right-aligned; labels[0] is leftmost */
#endif
