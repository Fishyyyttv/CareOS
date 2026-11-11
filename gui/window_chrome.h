/* Window chrome geometry shared by painting and input (CareOS Next).
 *
 * A 40 px bar: the app icon and title on the left, and on the right one
 * capsule of three controls -- minimize, arrange, close. No framebuffer or
 * window-manager dependency, so boundary cases can be tested on the host. */
#ifndef CAREOS_WINDOW_CHROME_H
#define CAREOS_WINDOW_CHROME_H
#include "pure.h"
#include "tokens.h"

#define WM_CHROME_RADIUS TK_R_WINDOW
#define WM_BAR_PAD_L     11                 /* bar padding: 0 6px 0 11px */
#define WM_BAR_PAD_R     6
#define WM_BAR_GAP       9
#define WM_TITLE_LEFT    (WM_BAR_PAD_L + TK_BAR_ICON + WM_BAR_GAP)
#define WM_CAPS_W        (3 * TK_CAP_W + 2 * TK_CAP_GAP + 2 * TK_CAP_PAD)   /* 94 */
#define WM_CAPS_H        (TK_CAP_H + 2 * TK_CAP_PAD)                        /* 30 */
#define WM_BAR_RIGHT     (WM_BAR_PAD_R + WM_CAPS_W + WM_BAR_GAP)            /* kept clear for the capsule */

/* The arrange menu (popover under the capsule): four rows, a rule, one row. */
#define WM_SNAP_WIDTH    214
#define WM_SNAP_ROW      TK_ROW_H
#define WM_SNAP_SEP      11
#define WM_SNAP_PAD      6
#define WM_SNAP_ROWS     5
#define WM_SNAP_HEIGHT   (2 * WM_SNAP_PAD + WM_SNAP_ROWS * WM_SNAP_ROW + WM_SNAP_SEP)

/* Values are stable API; the capsule shows them as minimize, arrange, close. */
enum { WM_CONTROL_NONE = -1, WM_CONTROL_CLOSE, WM_CONTROL_MIN, WM_CONTROL_MAX };
#define WM_CONTROL_ARRANGE WM_CONTROL_MAX

static inline i32 wm_control_slot(i32 control) {
    return control == WM_CONTROL_MIN ? 0 : control == WM_CONTROL_MAX ? 1 : 2;
}

static inline i32 wm_caps_x(i32 wx, i32 ww) { return wx + ww - WM_BAR_PAD_R - WM_CAPS_W; }
static inline i32 wm_caps_y(i32 wy, i32 title_h) { return wy + (title_h - WM_CAPS_H) / 2; }

/* Left edge of a control's 28x24 button. */
static inline i32 wm_control_x(i32 wx, i32 ww, i32 control) {
    return wm_caps_x(wx, ww) + TK_CAP_PAD + wm_control_slot(control) * (TK_CAP_W + TK_CAP_GAP);
}

/* Non-overlapping targets: each button owns its 28 px plus the gap to its right. */
static inline i32 wm_control_hit(i32 wx, i32 wy, i32 ww, i32 title_h, i32 mx, i32 my) {
    i32 y = wm_caps_y(wy, title_h) + TK_CAP_PAD;
    if (my < y || my >= y + TK_CAP_H) return WM_CONTROL_NONE;
    i32 x = wm_caps_x(wx, ww) + TK_CAP_PAD;
    if (mx < x || mx >= x + 3 * TK_CAP_W + 2 * TK_CAP_GAP) return WM_CONTROL_NONE;
    i32 slot = (mx - x) / (TK_CAP_W + TK_CAP_GAP);
    return slot == 0 ? WM_CONTROL_MIN : slot == 1 ? WM_CONTROL_MAX : WM_CONTROL_CLOSE;
}

/* The arrange menu hangs 8 px in from the window's right edge and stays on
 * screen, even when the window is partly off screen. */
static inline i32 wm_snap_x(i32 wx, i32 ww, i32 screen_w) {
    i32 x = wx + ww - 8 - WM_SNAP_WIDTH;
    i32 last = screen_w - WM_SNAP_WIDTH - 4;
    if (x > last) x = last;
    return x < 4 ? 4 : x;
}

/* Row of the arrange menu under (my - menu top): 0..4, or -1 on padding / the rule. */
static inline i32 wm_snap_row(i32 dy) {
    dy -= WM_SNAP_PAD;
    if (dy < 0) return -1;
    if (dy < 4 * WM_SNAP_ROW) return dy / WM_SNAP_ROW;
    dy -= 4 * WM_SNAP_ROW + WM_SNAP_SEP;
    return (dy >= 0 && dy < WM_SNAP_ROW) ? 4 : -1;
}

typedef struct {
    u32 body, bar, border, border_focus, divider, title, muted;
    u32 caps, caps_hover, glyph, glyph_hover, close;
} wm_chrome_palette_t;

/* Palette lives with the other theme colours, not in the renderer. */
const wm_chrome_palette_t *theme_window_chrome(void);
#endif
