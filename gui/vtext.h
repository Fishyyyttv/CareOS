/* gui/vtext.h -- drawing text at any size (over gui/vfont.c). Text is UTF-8; y is the
 * top of the line, as everywhere else. */
#ifndef CAREOS_VTEXT_H
#define CAREOS_VTEXT_H
#include "vfont.h"

typedef struct { u32 face; i32 px, track; } vstyle_t;          /* VF_*, size, thousandths of it between letters */

bool vtext_ready(u32 face);                                     /* false: that typeface cannot be used */
bool vtext_plain(const char *s);                                /* only letters the ready-made sizes have */
i32  vtext_line_h(vstyle_t t);
i32  vtext_cap_h(vstyle_t t);
i32  vtext_width(vstyle_t t, const char *s);
void vtext_at(vstyle_t t, i32 x, i32 y, const char *s, u32 color);
void vtext_base(vstyle_t t, i32 x, i32 base, const char *s, u32 color);
void vtext_room(vstyle_t t, i32 x, i32 y, i32 room, const char *s, u32 color);      /* ends in ... when it is too long */
/* Wrapped at w, gap between lines; returns the height. COL_TRANSPARENT only measures. */
i32  vtext_wrap(vstyle_t t, i32 x, i32 y, i32 w, const char *s, u32 color, i32 gap);
#endif
