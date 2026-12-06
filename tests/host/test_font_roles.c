#include "pure.h"
#include "font_roles.h"
#include <assert.h>
int main(void) {
    assert(font_role_px(0, 0) == 11 && font_role_px(0, 4) == 20);
    assert(font_role_px(1, 3) == 52 && font_role_px(1, 4) == 64);
    assert(font_role_px(2, 2) == 14);
    assert(font_role_px(1, 99) == 64);                 /* slot clamps */
    assert(font_role_px(9, 0) == font_role_px(0, 0));  /* unknown role -> UI */
    /* nearest of today's 5 sizes: CAPTION=0 .. H1=4 */
    assert(font_role_fallback_size(0, 1) == 1);        /* UI 13 -> FONT_BODY */
    assert(font_role_fallback_size(1, 4) == 4);        /* Display 64 -> FONT_H1 */
    assert(font_role_fallback_size(1, 0) == 2);        /* Display 17 -> FONT_H3 */
    assert(font_role_fallback_size(2, 2) == 1);        /* Mono 14 -> 13 px face */
    /* Text size: UI scales through its own cuts, other roles stay put. */
    assert(font_scale_snap(100) == 100 && font_scale_snap(120) == 115 && font_scale_snap(200) == 130 && font_scale_snap(50) == 100);
    assert(font_role_px_scaled(0, 1, 100) == 13 && font_role_px_scaled(0, 1, 115) == 15 && font_role_px_scaled(0, 1, 130) == 17);
    assert(font_role_px_scaled(0, 4, 130) == 26 && font_role_px_scaled(0, 9, 130) == 26);
    for (u32 sl = 0; sl < 5; sl++) {           /* never smaller, roughly the named ratio */
        u32 a = font_role_px_scaled(0, sl, 100), b = font_role_px_scaled(0, sl, 115), c = font_role_px_scaled(0, sl, 130);
        assert(a < b && b < c);
        assert(c * 100 >= a * 125 && c * 100 <= a * 135);
    }
    assert(font_role_px_scaled(2, 2, 130) == 14 && font_role_px_scaled(1, 3, 130) == 52);
    assert(font_head_px_scaled(24, 130) == 31 && font_head_px_scaled(24, 100) == 24);
    puts("font_roles ok");
    return 0;
}
