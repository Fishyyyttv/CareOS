/* The start screen's list follows what is really going on. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "bootline.h"

int main(void) {
    u8 st[BOOT_ROWS];
    bootline_t b;

    /* Everything known already: one row after the other, then over after the hold. */
    memset(&b, 0, sizeof b); memset(st, BOOT_OK, sizeof st);
    for (u32 t = 0; t < BOOT_FIRST_MS; t += 10) { bootline_tick(&b, t, st, false); assert(b.n == 0); }
    u32 t = BOOT_FIRST_MS, last = 0;
    for (; !b.done_at; t += 5) {
        bootline_tick(&b, t, st, false);
        assert(b.n >= last && b.n <= last + 1 && b.ready <= b.n);
        last = b.n;
        assert(t < 5000);
    }
    assert(b.n == BOOT_ROWS && b.ready == BOOT_ROWS);
    for (u32 k = 1; k < BOOT_ROWS; k++) assert(b.at[k] >= b.at[k - 1] + BOOT_ROW_MS);
    assert(b.done_at >= b.at[BOOT_ROWS - 1] + BOOT_ROW_MS);
    assert(!bootline_over(&b, b.done_at + BOOT_HOLD_MS - 1, false) && bootline_over(&b, b.done_at + BOOT_HOLD_MS, false));
    assert(bootline_typed(&b, 2, b.at[2], false) == 0 && bootline_typed(&b, 2, b.at[2] + BOOT_ROW_MS, false) == 256);

    /* A slow one holds the list: nothing after it, no end, however long it takes. */
    memset(&b, 0, sizeof b); st[BOOT_NET] = BOOT_WAIT;
    for (t = 0; t < 20000; t += 16) bootline_tick(&b, t, st, false);
    assert(b.n == BOOT_NET + 1 && b.ready == BOOT_NET && !b.done_at && !bootline_over(&b, t, false));
    st[BOOT_NET] = BOOT_NONE;                             /* not there is an answer too */
    for (; !b.done_at && t < 25000; t += 16) bootline_tick(&b, t, st, false);
    assert(b.done_at && b.ready == BOOT_ROWS);

    /* Quick: no waiting for the looks, but still for the thing itself. */
    memset(&b, 0, sizeof b); st[BOOT_COMP] = BOOT_WAIT;
    bootline_tick(&b, 1, st, true);
    assert(b.n == BOOT_COMP + 1 && b.ready == BOOT_COMP && !b.done_at && bootline_typed(&b, 0, 1, true) == 256);
    st[BOOT_COMP] = BOOT_OK; bootline_tick(&b, 40, st, true);
    assert(b.done_at && bootline_over(&b, 40, true));

    /* The curve: ends where it should, never backwards, and the CSS "ease" at its middle (0.8024). */
    i32 p = -1;
    for (i32 x = 0; x <= 65536; x += 256) { i32 y = bootline_bezier(30, 10, 20, 100, x); assert(y >= p); p = y; }
    assert(bootline_bezier(30, 10, 20, 100, 0) == 0 && bootline_bezier(30, 10, 20, 100, 65536) == 65536);
    i32 e = bootline_bezier(25, 10, 25, 100, 32768);
    assert(e > 52586 - 200 && e < 52586 + 200);

    /* A ring covers its area, stays between its radii and lets nothing through in between. */
    enum { N = 200 };
    static u32 row[N + 1];
    u64 sum = 0;
    for (i32 y = 0; y < N; y++) {
        memset(row, 0, sizeof row); row[N] = 0xABCDEF;
        bootline_ring(row, N, y, 100 * 256, 100 * 256, 60 * 256, 80 * 256, 0xFFFFFF, 256);
        assert(row[N] == 0xABCDEF);
        for (i32 x = 0; x < N; x++) {
            i32 d2 = (2 * x + 1 - 200) * (2 * x + 1 - 200) + (2 * y + 1 - 200) * (2 * y + 1 - 200);     /* twice the distance, squared */
            u32 v = row[x] & 255u;
            sum += v;
            if (d2 < 118 * 118 || d2 > 162 * 162) assert(v == 0);
            if (d2 > 122 * 122 && d2 < 158 * 158) assert(v >= 254);
        }
    }
    u64 want = 255ull * 8796;                             /* pi (80^2 - 60^2) */
    assert(sum > want * 99 / 100 && sum < want * 101 / 100);
    /* Partly off the row, and a disc (r0 = 0). */
    bootline_ring(row, N, 100, -50 * 256, 100 * 256, 0, 90 * 256, 0xFFFFFF, 128);
    assert((row[0] & 255u) > 120 && (row[0] & 255u) < 135 && row[60] == 0);
    /* Sine: the known points, odd, within half a percent in between. */
    assert(bootline_sin(0) == 0 && bootline_sin(16384) == 65536 && bootline_sin(32768) == 0 && bootline_sin(49152) == -65536);
    i32 s = bootline_sin(5461);                           /* 30 degrees */
    assert(s > 32768 - 330 && s < 32768 + 330 && bootline_sin(5461 + 32768) == -s && bootline_sin(65536 + 5461) == s);
    /* Part of a ring: that share of its area, beginning at the top, going right. */
    for (i32 turn = 8192; turn <= 65536; turn += 8192) {
        u64 part = 0;
        for (i32 y = 0; y < N; y++) {
            memset(row, 0, sizeof row);
            bootline_arc(row, N, y, 100 * 256, 100 * 256, 60 * 256, 80 * 256, 0xFFFFFF, 256, turn);
            for (i32 x = 0; x < N; x++) { part += row[x] & 255u; if (turn <= 32768 && x < 99) assert(!row[x]); }
        }
        u64 w2 = want * (u64)turn / 65536;
        assert(part > w2 * 96 / 100 && part < w2 * 104 / 100);
    }
    u32 a2[3] = { 0xFF000000u, 0x102030u, 0xFFFFFFu }, b2[3] = { 0xFFFFFFFFu, 0x302010u, 0x000000u }, o2[3];
    bootline_mix(o2, a2, b2, 3, 0);   assert(!((o2[0] ^ a2[0]) & 0xFFFFFFu) && !((o2[1] ^ a2[1]) & 0xFFFFFFu) && !((o2[2] ^ a2[2]) & 0xFFFFFFu));
    bootline_mix(o2, a2, b2, 3, 256); assert(!((o2[0] ^ b2[0]) & 0xFFFFFFu) && !((o2[1] ^ b2[1]) & 0xFFFFFFu) && !((o2[2] ^ b2[2]) & 0xFFFFFFu));
    bootline_mix(o2, a2, b2, 3, 128); assert((o2[1] & 0xFFFFFFu) == 0x202020u);
    puts("bootline: ok");
    return 0;
}
