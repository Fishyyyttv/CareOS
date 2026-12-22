/* Which keys a program gets (drivers/keyraw.c). */
#include <stdio.h>
#include "../../drivers/keyraw.h"
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static key_raw_t k; static bool mine, lost;
static void press(u8 c, int chars) { keyraw_key(c, true, false); while (chars--) keyraw_char(); }
int main(void) {
    CHECK(!keyraw_take(&k, &mine, &lost));
    press(30, 1); keyraw_key(30, false, false);
    CHECK(!keyraw_take(&k, &mine, &lost));                         /* the desktop has not looked at it yet */
    keyraw_read(); keyraw_offer();
    CHECK(keyraw_take(&k, &mine, &lost) && k.code == 30 && k.down && mine && !lost);
    CHECK(keyraw_take(&k, &mine, &lost) && !k.down && mine);
    press(31, 1); keyraw_read();                                   /* a shortcut: the desktop kept it */
    CHECK(keyraw_take(&k, &mine, &lost) && k.code == 31 && !mine);
    press(0x3B, 0); CHECK(keyraw_take(&k, &mine, &lost) && mine);  /* F1 makes no character */
    press(0xC8, 3); press(32, 1); keyraw_read(); keyraw_read();
    CHECK(!keyraw_take(&k, &mine, &lost)); keyraw_read(); keyraw_offer();
    CHECK(keyraw_take(&k, &mine, &lost) && k.code == 0xC8 && mine && !keyraw_take(&k, &mine, &lost));
    keyraw_flush(); CHECK(keyraw_take(&k, &mine, &lost) && k.code == 32 && !mine);
    for (int i = 0; i < 300; i++) { press(33, 1); keyraw_read(); keyraw_offer(); }
    int n = 0; bool first = true; while (keyraw_take(&k, &mine, &lost)) { n++; CHECK(lost == first && mine); first = false; }
    CHECK(n == 256);
    for (int i = 0; i < 5000; i++) { press(34, 1); keyraw_read(); if (i % 3) keyraw_offer(); CHECK(keyraw_take(&k, &mine, &lost) && mine == (i % 3 != 0)); }
    CHECK(keyraw_evdev(30) == 30 && keyraw_evdev(0xC8) == 103 && keyraw_evdev(0xB8) == 100 && keyraw_evdev(0x57) == 87 && !keyraw_evdev(0xAA) && !keyraw_evdev(0x54));
    printf(fails ? "test_keyraw: %d failed\n" : "test_keyraw: ok\n", fails);
    return fails != 0;
}
