#include "window_chrome.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    const i32 ww = 600, wy = 80, th = TK_BAR_H;
    /* Every pixel of every 28x24 button belongs to exactly that control, in the
     * visual order minimize, arrange, close. Repeat with a partly off-screen
     * window. */
    for (i32 wx = -120; wx <= 120; wx += 120) {
        static const i32 order[3] = { WM_CONTROL_MIN, WM_CONTROL_MAX, WM_CONTROL_CLOSE };
        i32 top = wm_caps_y(wy, th) + TK_CAP_PAD;
        for (i32 i = 0; i < 3; i++) {
            i32 x = wm_control_x(wx, ww, order[i]);
            if (i) assert(x == wm_control_x(wx, ww, order[i - 1]) + TK_CAP_W + TK_CAP_GAP);
            for (i32 dy = 0; dy < TK_CAP_H; dy++)
                for (i32 dx = 0; dx < TK_CAP_W; dx++)
                    assert(wm_control_hit(wx, wy, ww, th, x + dx, top + dy) == order[i]);
            assert(wm_control_hit(wx, wy, ww, th, x, top - 1) == WM_CONTROL_NONE);
            assert(wm_control_hit(wx, wy, ww, th, x, top + TK_CAP_H) == WM_CONTROL_NONE);
        }
        /* The close button ends 9 px (6 margin + 3 padding) from the right edge. */
        assert(wm_control_x(wx, ww, WM_CONTROL_CLOSE) + TK_CAP_W == wx + ww - WM_BAR_PAD_R - TK_CAP_PAD);
        assert(wm_control_hit(wx, wy, ww, th, wx + ww - 8, top + 4) == WM_CONTROL_NONE);
        /* Nothing on the left: icon and title. */
        assert(wm_control_hit(wx, wy, ww, th, wx + WM_BAR_PAD_L, top + 4) == WM_CONTROL_NONE);
        assert(wm_control_hit(wx, wy, ww, th, wx + WM_TITLE_LEFT, top + 4) == WM_CONTROL_NONE);
        assert(wm_control_hit(wx, wy, ww, th, wm_caps_x(wx, ww) - 1, top + 4) == WM_CONTROL_NONE);
    }
    /* The arrange menu hangs from the right edge and stays on screen. */
    assert(wm_snap_x(160, 600, 1440) == 160 + 600 - 8 - WM_SNAP_WIDTH);
    assert(wm_snap_x(-700, 600, 1440) == 4);
    assert(wm_snap_x(1400, 600, 1440) + WM_SNAP_WIDTH == 1436);
    /* Rows: four, a rule, then "Tile every window". */
    assert(wm_snap_row(0) == -1);
    assert(wm_snap_row(WM_SNAP_PAD) == 0);
    assert(wm_snap_row(WM_SNAP_PAD + 4 * WM_SNAP_ROW - 1) == 3);
    assert(wm_snap_row(WM_SNAP_PAD + 4 * WM_SNAP_ROW) == -1);
    assert(wm_snap_row(WM_SNAP_PAD + 4 * WM_SNAP_ROW + WM_SNAP_SEP) == 4);
    assert(wm_snap_row(WM_SNAP_HEIGHT - WM_SNAP_PAD) == -1);
    puts("window chrome: capsule boundaries and arrange menu passed");
    return 0;
}
