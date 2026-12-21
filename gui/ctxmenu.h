/* CareOS gui/ctxmenu.h -- one right-click menu for the whole desktop.
 *
 * Anyone opens it with a list of items and a callback; it draws above every
 * window and the shell, takes the mouse and keyboard while it shows, and
 * closes on a pick, Esc or a click elsewhere. One level of submenus
 * (CM_SUB: hovering the row opens its items to the side).
 */
#ifndef CAREOS_CTXMENU_H
#define CAREOS_CTXMENU_H

#include "gui.h"
#include "ui.h"

#define CM_SEP      0x01u   /* a line above this item */
#define CM_DISABLED 0x02u
#define CM_SUB      0x04u   /* sub/nsub hold its items */
#define CM_CHECK    0x08u   /* drawn as switched on */

typedef struct cm_item {
    const char *label;          /* must outlive the menu (literals, static buffers) */
    const char *key;            /* shortcut hint on the right, or NULL */
    ui_glyph_t  glyph;          /* UI_GLYPH_NONE for none */
    u16         id;             /* handed to the callback */
    u8          flags;
    u8          nsub;
    const struct cm_item *sub;
} cm_item_t;

/* id is the picked item's id; ctx is what was given to ctxmenu_open. */
typedef void (*cm_pick_fn)(void *ctx, u16 id);

#define CM_MAX 24

void ctxmenu_open(i32 x, i32 y, const cm_item_t *items, u32 n, cm_pick_fn fn, void *ctx);
void ctxmenu_close(void);
bool ctxmenu_visible(void);
void ctxmenu_draw(const mouse_t *m);
bool ctxmenu_handle_mouse(mouse_t *m);   /* true: the menu took it */
bool ctxmenu_handle_key(char c);         /* true: the menu took it */

#endif
