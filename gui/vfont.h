/* gui/vfont.h -- text at any size, from TrueType outlines (pure; host-tested).
 *
 * The interface's own sizes are drawn ahead of time (gui/font_roles.c). This is
 * for every other size: widgets, page titles, and letters outside ASCII. Each
 * glyph is drawn once per face and size and kept. Text is UTF-8. One task at a
 * time, like all drawing; it uses XMM registers. */
#ifndef CAREOS_VFONT_H
#define CAREOS_VFONT_H
#include "pure.h"

#define VF_MIN 6
#define VF_MAX 400
#define VF_CACHE_BYTES (3u << 20)       /* past this all glyphs are let go and drawn again when needed */

enum { VF_UI, VF_UI_BOLD, VF_DISPLAY, VF_DISPLAY_BIG, VF_MONO, VF_MONO_BOLD, VF_COUNT };

typedef struct { const u8 *cov; i32 w, h, ox, oy; i32 adv; } vglyph_t;       /* from the pen on the baseline to the top left; adv in 1/64 px */
typedef struct { i32 ascent, descent, line_h, cap; } vmetrics_t;             /* pixels, all positive */

bool vfont_use(u32 face, const u8 *ttf, u32 len);          /* ttf stays where it is; false: not a font */
bool vfont_metrics(u32 face, i32 px, vmetrics_t *m);
bool vfont_glyph(u32 face, i32 px, u32 cp, vglyph_t *g);   /* cov is valid until the next call */
u32  vfont_utf8(const char **s, const char *end);          /* the next character; U+FFFD for a bad byte; 0 at the end */

/* n: bytes, or 0xFFFFFFFF for all. track: added after each letter, thousandths of px. */
i32  vfont_width(u32 face, i32 px, i32 track, const char *s, u32 n);
/* Bytes of s (up to a line end) that fit in w. */
u32  vfont_fit(u32 face, i32 px, i32 track, const char *s, i32 w);
/* The first line of s wrapped at w: its bytes, at least one letter; *skip: where the next one starts. */
u32  vfont_break(u32 face, i32 px, i32 track, const char *s, i32 w, u32 *skip);
typedef void (*vfont_put_t)(void *u, i32 x, i32 y, const u8 *cov, i32 w, i32 h);
void vfont_draw(u32 face, i32 px, i32 track, i32 x, i32 base, const char *s, u32 n, vfont_put_t put, void *u);

/* The line made exactly `width` wide (1/64 px, 0: as wide as it is), what that takes shared evenly between the
 * letters, each where it belongs to a quarter of a pixel; x too in 1/64 px. For text enlarged with its window. */
void vfont_draw_wide(u32 face, i32 px, i32 track, i32 x, i32 base, const char *s, u32 n, i32 width, vfont_put_t put, void *u);

void vfont_stats(u32 *bytes, u32 *glyphs, u32 *made);      /* kept now; drawn since the start */
void vfont_forget(void);
#endif
