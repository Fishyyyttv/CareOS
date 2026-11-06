#include "pure.h"
#include "hue.h"
#include <assert.h>
static int absd(int a, int b) { return a > b ? a - b : b - a; }
int main(void) {
    u32 grey[3] = { 0xFF808080u, 0xFF000000u, 0xFFFFFFFFu };
    hue_rotate_px(grey, 3, 120);
    for (int i = 0; i < 3; i++) {                         /* grey stays grey */
        int r = (grey[i] >> 16) & 255, g = (grey[i] >> 8) & 255, b = grey[i] & 255;
        assert(absd(r, g) <= 2 && absd(g, b) <= 2);
        assert((grey[i] >> 24) == 0xFF);
    }
    /* Muted colours stay inside the RGB gamut at every angle, so a full turn returns them (a
     * saturated blue clips at 120 degrees, which is inherent to rotating hue). */
    u32 c[2] = { 0x80A07A70u, 0xFF6078A0u }, orig[2] = { c[0], c[1] };
    hue_rotate_px(c, 2, 0); assert(c[0] == orig[0] && c[1] == orig[1]);          /* 0 = untouched */
    hue_rotate_px(c, 2, 360); assert(c[0] == orig[0] && c[1] == orig[1]);
    for (int t = 0; t < 3; t++) hue_rotate_px(c, 2, 120);                         /* three thirds = a full turn */
    for (int i = 0; i < 2; i++)
        for (int sh = 0; sh <= 16; sh += 8) assert(absd((c[i] >> sh) & 255, (orig[i] >> sh) & 255) <= 12);
    assert((c[0] >> 24) == 0x80);                                                 /* alpha kept */
    u32 red = 0xFFE03020u; hue_rotate_px(&red, 1, 180);                           /* opposite hue: red -> cyan-ish */
    assert(((red >> 16) & 255) < ((red >> 8) & 255) && ((red >> 16) & 255) < (red & 255));
    int br0 = (0xE0 * 3 + 0x30 * 6 + 0x20) / 10; (void)br0;
    puts("hue: ok");
    return 0;
}
