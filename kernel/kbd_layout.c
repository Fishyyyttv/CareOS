/* kernel/kbd_layout.c -- keyboard layouts (pure). See kbd_layout.h. */
#include "kbd_layout.h"

typedef struct { u8 sc; char n, s; } kbl_key_t;

static const kbl_key_t UK[] = {
    { 0x03, '2', '"' }, { 0x28, '\'', '@' }, { 0x2B, '#', '~' }, { 0x56, '\\', '|' },
};
static const kbl_key_t DE[] = {
    { 0x15, 'z', 'Z' }, { 0x2C, 'y', 'Y' },
    { 0x03, '2', '"' }, { 0x07, '6', '&' }, { 0x08, '7', '/' }, { 0x09, '8', '(' },
    { 0x0A, '9', ')' }, { 0x0B, '0', '=' },
    { 0x35, '-', '_' }, { 0x1B, '+', '*' }, { 0x2B, '#', '\'' }, { 0x56, '<', '>' },
    { 0x0D, '\'', '`' },
    { 0x33, ',', ';' }, { 0x34, '.', ':' },
};
static const kbl_key_t DVORAK[] = {
    { 0x0C, '[', '{' }, { 0x0D, ']', '}' },
    { 0x10, '\'', '"' }, { 0x11, ',', '<' }, { 0x12, '.', '>' }, { 0x13, 'p', 'P' }, { 0x14, 'y', 'Y' },
    { 0x15, 'f', 'F' }, { 0x16, 'g', 'G' }, { 0x17, 'c', 'C' }, { 0x18, 'r', 'R' }, { 0x19, 'l', 'L' },
    { 0x1A, '/', '?' }, { 0x1B, '=', '+' },
    { 0x1E, 'a', 'A' }, { 0x1F, 'o', 'O' }, { 0x20, 'e', 'E' }, { 0x21, 'u', 'U' }, { 0x22, 'i', 'I' },
    { 0x23, 'd', 'D' }, { 0x24, 'h', 'H' }, { 0x25, 't', 'T' }, { 0x26, 'n', 'N' }, { 0x27, 's', 'S' },
    { 0x28, '-', '_' },
    { 0x2C, ';', ':' }, { 0x2D, 'q', 'Q' }, { 0x2E, 'j', 'J' }, { 0x2F, 'k', 'K' }, { 0x30, 'x', 'X' },
    { 0x31, 'b', 'B' }, { 0x32, 'm', 'M' }, { 0x33, 'w', 'W' }, { 0x34, 'v', 'V' }, { 0x35, 'z', 'Z' },
};

static const char *const NAMES[KBL_COUNT] = { "US QWERTY", "UK QWERTY", "German QWERTZ", "Dvorak" };

const char *kbl_name(u32 l) { return l < KBL_COUNT ? NAMES[l] : NAMES[0]; }

char kbl_translate(u32 layout, u8 sc, bool upper, char us_char) {
    const kbl_key_t *t = 0; u32 n = 0;
    switch (layout) {
    case KBL_UK:     t = UK;     n = (u32)(sizeof UK / sizeof UK[0]); break;
    case KBL_DE:     t = DE;     n = (u32)(sizeof DE / sizeof DE[0]); break;
    case KBL_DVORAK: t = DVORAK; n = (u32)(sizeof DVORAK / sizeof DVORAK[0]); break;
    default: return us_char;
    }
    for (u32 i = 0; i < n; i++) if (t[i].sc == sc) return upper ? t[i].s : t[i].n;
    return us_char;
}
