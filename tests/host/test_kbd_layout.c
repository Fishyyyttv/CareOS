/* tests/host/test_kbd_layout.c -- keyboard layouts. */
#include "pure.h"
#include "kbd_layout.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    assert(!strcmp(kbl_name(KBL_US), "US QWERTY") && !strcmp(kbl_name(KBL_DVORAK), "Dvorak"));
    assert(!strcmp(kbl_name(99), "US QWERTY"));
    assert(kbl_translate(KBL_US, 0x15, false, 'y') == 'y');                  /* US unchanged */
    assert(kbl_translate(KBL_DE, 0x15, false, 'y') == 'z');                  /* QWERTZ swap */
    assert(kbl_translate(KBL_DE, 0x2C, true, 'Z') == 'Y');
    assert(kbl_translate(KBL_DE, 0x10, false, 'q') == 'q');                  /* untouched key */
    assert(kbl_translate(KBL_DE, 0x03, true, '@') == '"');
    assert(kbl_translate(KBL_UK, 0x03, true, '@') == '"');
    assert(kbl_translate(KBL_UK, 0x28, true, '"') == '@');
    /* Dvorak home row reads "aoeuidhtns" */
    static const u8 home[] = { 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27 };
    char out[11];
    for (int i = 0; i < 10; i++) out[i] = kbl_translate(KBL_DVORAK, home[i], false, '?');
    out[10] = 0;
    assert(!strcmp(out, "aoeuidhtns"));
    /* Dvorak is a permutation: every letter is produced by exactly one key */
    int seen[26] = {0};
    for (int sc = 0x10; sc <= 0x35; sc++) {
        char c = kbl_translate(KBL_DVORAK, (u8)sc, false, 0);
        if (c >= 'a' && c <= 'z') seen[c - 'a']++;
    }
    for (int i = 0; i < 26; i++) assert(seen[i] == 1);
    puts("kbd_layout ok");
    return 0;
}
