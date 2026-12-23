/* tests/host/test_audio_slip.c -- a card whose time stands still and hurries after, and speakers that do
 * not wait (include/audio_slip.h): the pile behind the card is known, and played off without a gap. */
#include <stdio.h>
#include <stdlib.h>
#include "../../include/audio_slip.h"
static int fails;
static void run(u64 mhz, int stall_every, int stall_ms, int catch_pc, int secs, bool use) {
    slip_t s = { 0 }; double lag = 0, level = 0, worst = 0, off = 0, end = 0; int gaps = 0, piles = 0, holds = 0, stall = 0; bool pre = true, hold = false, was = false;
    srand(7);
    for (int t = 0, next = 3000; t < secs * 1000; t += 4) {
        if (stall_every && t >= next) { stall = stall_ms / 2 + rand() % stall_ms; next = t + stall_every / 2 + rand() % stall_every; }
        bool quiet = use && t % 60000 > 50000; if (quiet && !hold && t % 60000 > 58500 && t > 60000 && lag == 0 && level > SLIP_RESERVE_MS + SLIP_WORTH_MS + 30) piles++;
        double go = 4;                                        /* what the machine's time does in 4 ms of the PC's */
        if (stall > 0) { stall -= 4; lag += 4; go = 0; } else if (lag > 0) { double c = 4.0 * catch_pc / 100; if (c > lag) c = lag; lag -= c; go += c; }
        double card = hold && use ? 0 : go;
        level += card; if (pre) { if (level >= SLIP_RESERVE_MS) pre = false; }
        else { level -= 4; if (level < 0) { level = 0; gaps++; } }
        if (go > 0) { hold = slip_step(&s, (u64)t * mhz * 1000, (u32)(card * 48 + 0.5), quiet); holds += hold && !was; was = hold; }
        if (t > 12000 && go == 4) { double d = level + SLIP_BEYOND_MS - (double)slip_behind(&s); if (d < 0) d = -d; if (use && !hold && d > off) off = d; if (level > worst) worst = level; }
        end = level;
    }
    printf("%4lu MHz, stalls of ~%3d ms: %3d gaps, %2d holds, at most %4.0f ms behind, %4.0f at the end, told wrong by up to %3.0f\n", (unsigned long)mhz, stall_ms, gaps, holds, worst, end, off);
    if (use && (piles || off > 60 || (!stall_every && holds))) { fails++; puts("FAIL"); }
}
int main(void) {
    run(3600, 9000, 300, 25, 120, false);
    run(3600, 0, 0, 25, 120, true); run(3600, 9000, 60, 25, 120, true); run(3600, 9000, 300, 25, 120, true); run(2112, 15000, 400, 100, 300, true); run(4999, 7000, 250, 50, 200, true);
    puts(fails ? "audio_slip: FAIL" : "audio_slip: ok"); return fails != 0;
}
