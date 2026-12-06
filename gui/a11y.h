/* gui/a11y.h -- Settings > Accessibility, applied live.
 *
 *   High contrast   theme_set_high_contrast (gui/theme.c builds it from theme_t)
 *   Text size       100 / 115 / 130 %: UI type roles (gui/font_roles.c)
 *   Reduce motion   motion_set_reduced (gui/motion.c, kept in ~/.flows)
 *   Bigger pointer  the arrow drawn at twice the size (gui/mouse.c)
 *   Keyboard        Tab / Shift+Tab move a focus ring, Space / Enter press
 *
 * The per-user values live in ~/.prefs (gui/userprefs.c). */
#ifndef CAREOS_A11Y_H
#define CAREOS_A11Y_H
#include "tokens.h"

void theme_set_high_contrast(bool on);
bool theme_high_contrast(void);

void a11y_set_text_scale(u32 pct);     /* snaps to 100 / 115 / 130; relayouts everything */
u32  a11y_text_scale(void);
void a11y_set_big_pointer(bool on);
bool a11y_big_pointer(void);
i32  a11y_pointer_extent(void);       /* damage box side around the pointer, px */

/* Next focus index among n controls (wraps); cur < 0 starts at the first
 * (or, going back, the last). Pure. */
i32  a11y_focus_step(i32 cur, u32 n, bool back);

/* The keyboard focus ring itself is ui_focus_ring (gui/ui.c). */

#endif
