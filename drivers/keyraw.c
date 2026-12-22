/* CareOS drivers/keyraw.c -- see keyraw.h. */
#include "keyraw.h"

#define N 256u
static key_raw_t s_q[N]; static u32 s_head, s_tail;       /* head: next to take */
static u32 s_pushed, s_read;                              /* characters, ever */
static u8 s_mine[1024 / 8];                               /* by character number */
static bool s_lost;

void keyraw_key(u8 code, bool down, bool repeat) {
    if (s_tail - s_head == N) { s_head++; s_lost = true; }
    s_q[s_tail++ % N] = (key_raw_t){ code, down, repeat, 0, s_pushed };
}
void keyraw_char(void) {
    s_mine[s_pushed % 1024 / 8] &= (u8)~(1u << (s_pushed % 8));
    s_pushed++;
    if (s_tail != s_head) s_q[(s_tail - 1) % N].chars++;
}
void keyraw_read(void) { if (s_read != s_pushed) s_read++; }
void keyraw_flush(void) { s_read = s_pushed; }
void keyraw_offer(void) { u32 i = s_read - 1; if (s_read) s_mine[i % 1024 / 8] |= (u8)(1u << (i % 8)); }
bool keyraw_take(key_raw_t *k, bool *mine, bool *lost) {
    if (s_head == s_tail) return false;
    const key_raw_t *q = &s_q[s_head % N];
    u32 end = q->first + q->chars;
    if ((i32)(end - s_read) > 0) return false;
    *k = *q; s_head++;
    *mine = !k->chars || (s_mine[(end - 1) % 1024 / 8] >> ((end - 1) % 8) & 1);
    *lost = s_lost; s_lost = false;
    return true;
}
u32 keyraw_evdev(u8 code) {
    if (code < 0x80) return code <= 0x53 || code == 0x56 || code == 0x57 || code == 0x58 ? code : 0;
    static const u8 E0[][2] = { {0x1C,96},{0x1D,97},{0x20,113},{0x2E,114},{0x30,115},{0x35,98},{0x37,99},{0x38,100},{0x47,102},{0x48,103},{0x49,104},{0x4B,105},
                                {0x4D,106},{0x4F,107},{0x50,108},{0x51,109},{0x52,110},{0x53,111},{0x5B,125},{0x5C,126},{0x5D,127} };
    for (u32 i = 0; i < sizeof E0 / sizeof E0[0]; i++) if (E0[i][0] == (code & 0x7F)) return E0[i][1];
    return 0;
}
