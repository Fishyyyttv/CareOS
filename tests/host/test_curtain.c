/* The Flow switch: bands sweep over the old picture and leave the new one. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "curtain.h"

#define W 640
#define H 360
static u32 from[W], to[W], row[W + 2], other[W];
static const u32 BAND[3] = { 0xFF0000AA, 0xFF0000BB, 0xFF0000CC };
#define OLD(p) ((p) >> 16 == 0xFF01)
#define NEW(p) ((p) >> 16 == 0xFF02)

static void paint(u32 ms, i32 y, bool back, u32 *dst) {
    curtain_t c;
    curtain_at(&c, ms, W, H);
    curtain_paint(&c, y, 0, W, back, from, to, BAND, dst);
}
static int count(const u32 *p, u32 v) { int n = 0; for (int x = 0; x < W; x++) n += p[x] == v; return n; }

int main(void) {
    for (u32 x = 0; x < W; x++) { from[x] = 0xFF010000u | x; to[x] = 0xFF020000u | x; }

    /* It starts with the old picture and ends with the new one, unshifted. */
    for (i32 y = 0; y < H; y += 7) {
        paint(0, y, false, row);               assert(!memcmp(row, from, sizeof from));
        paint(CURTAIN_MS, y, false, row);      assert(!memcmp(row, to, sizeof to));
        paint(CURTAIN_MS + 500, y, true, row); assert(!memcmp(row, to, sizeof to));
        paint(0, y, true, row);                assert(!memcmp(row, from, sizeof from));
    }

    /* Half way: old, the three bands, new, in that order; the first band about a
     * quarter of the screen, the others about half of that. */
    int widest[3] = { 0, 0, 0 };
    for (u32 t = 0; t <= CURTAIN_MS; t += 4) {
        paint(t, H / 2, false, row);
        for (int b = 0; b < 3; b++) { int n = count(row, BAND[b]); if (n > widest[b]) widest[b] = n; }
    }
    assert(widest[0] > W * 18 / 100 && widest[0] < W * 32 / 100);
    for (int b = 1; b < 3; b++) assert(widest[b] > W * 8 / 100 && widest[b] < W * 18 / 100);

    /* Never backwards: no edge moves back, no edge passes another, all rows. */
    i32 last[CURTAIN_EDGES];
    for (i32 y = 0; y < H; y += 13) {
        for (int k = 0; k < CURTAIN_EDGES; k++) last[k] = 0x7FFFFFFF;
        for (u32 t = 0; t <= CURTAIN_MS; t += 3) {
            curtain_t c; i32 e[CURTAIN_EDGES];
            curtain_at(&c, t, W, H);
            curtain_row(&c, y, e);
            for (int k = 0; k < CURTAIN_EDGES; k++) {
                assert(e[k] <= last[k]);
                if (k) assert(e[k] >= e[k - 1]);
                last[k] = e[k];
            }
        }
    }

    /* Bowed: the middle of the screen is ahead of the top and the bottom. */
    {
        curtain_t c; i32 top[CURTAIN_EDGES], mid[CURTAIN_EDGES], bot[CURTAIN_EDGES];
        curtain_at(&c, CURTAIN_MS / 2, W, H);
        curtain_row(&c, 0, top); curtain_row(&c, H / 2, mid); curtain_row(&c, H - 1, bot);
        for (int k = 0; k < CURTAIN_EDGES; k++) {
            assert(mid[k] < top[k] - 256 * W / 50);
            assert(top[k] - bot[k] < 512 && bot[k] - top[k] < 512);
        }
    }

    /* Back to the previous Flow is the mirror image: the new one appears on the left. */
    paint(CURTAIN_MS / 2, 90, true, other);
    paint(CURTAIN_MS / 2, 90, false, row);
    assert(NEW(other[0]) && OLD(other[W - 1]) && OLD(row[0]) && NEW(row[W - 1]));
    for (int b = 0; b < 3; b++) assert(count(other, BAND[b]) == count(row, BAND[b]));

    /* Every pixel comes from inside a picture, at every time; a part of a row is
     * the same as in the whole row and nothing next to it is touched. */
    for (u32 t = 0; t <= CURTAIN_MS; t += 11)
        for (i32 y = 0; y < H; y += 59) {
            paint(t, y, false, other);
            curtain_t c; curtain_at(&c, t, W, H);
            memset(row, 0x5A, sizeof row);
            curtain_paint(&c, y, 100, 333, false, from, to, BAND, row);
            assert(!memcmp(row + 100, other + 100, 233 * 4) && row[99] == 0x5A5A5A5A && row[333] == 0x5A5A5A5A);
            for (u32 x = 0; x < W; x++) if (OLD(other[x]) || NEW(other[x])) assert((other[x] & 0xFFFF) < W);
        }
    puts("curtain: ok");
    return 0;
}
