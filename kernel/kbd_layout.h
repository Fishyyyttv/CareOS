/* kernel/kbd_layout.h -- keyboard layouts (pure; host-tested).
 * The driver decodes scancodes as US QWERTY; a layout overrides the keys that
 * differ. Only ASCII characters are produced (the console font has no accents),
 * so the layouts are the ASCII-complete ones: US, UK, German QWERTZ (without
 * umlauts / sharp s) and Dvorak. */
#ifndef CAREOS_KBD_LAYOUT_H
#define CAREOS_KBD_LAYOUT_H
#include "pure.h"

typedef enum { KBL_US = 0, KBL_UK, KBL_DE, KBL_DVORAK, KBL_COUNT } kbl_id_t;

const char *kbl_name(u32 layout);                         /* "US QWERTY", ... */
/* The character for set-1 make code `sc`. `upper` = shift XOR caps lock.
 * us_char is what the US table produced (returned unchanged for US and for
 * keys the layout does not remap). */
char kbl_translate(u32 layout, u8 sc, bool upper, char us_char);

#endif
