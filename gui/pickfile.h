/* CareOS gui/pickfile.h -- the window that asks for a file: the person's
 * folders on the left, what is in one as pictures and names on the right. Used by
 * CareOS's apps (dialog_file_open, dialog_file_save) and, through the portal
 * (gui/wl/wl_portal.c), by Linux programs. */
#ifndef CAREOS_PICKFILE_H
#define CAREOS_PICKFILE_H
#include "gui.h"
typedef struct {
    const char *title, *accept;        /* accept: the button's text; both may be NULL */
    const char *dir, *name;            /* where to begin (NULL: home); the proposed name when saving */
    const char *pats, *kind;           /* see po_ask_t in kernel/linux/portal.h; NULL: any file */
    bool save, many, folder;
    bool (*over)(void);                /* asked every turn: nobody wants the answer any more; may be NULL */
} pick_t;
/* Paths, one to a line. false: cancelled. */
bool pickfile(const pick_t *p, char *out, u32 cap);
#ifdef CAREOS_QA_WL
bool pickfile_qa(const char *what, rect_t *r);     /* where a file, a place or a button is; "" : is it open? */
#endif
#endif
