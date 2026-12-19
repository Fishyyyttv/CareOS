/* tests/host/test_inputq.c -- pointer events: movement is merged, button
 * changes are not, and each batch remembers when its first event came in. */
#include "inputq.h"
#include <assert.h>

int main(void) {
    inputq_t q; memset(&q, 0, sizeof q);
    input_batch_t b;
    assert(!inputq_take(&q, &b));

    /* A burst of movement and wheel is one update. */
    for (int i = 0; i < 20; i++) inputq_push(&q, (input_event_t){ .tsc = 100 + (u64)i, .dx = 256, .dy = -128, .wheel = i == 3 });
    assert(inputq_take(&q, &b));
    assert(b.dx == 20 * 256 && b.dy == -20 * 128 && b.wheel == 1 && b.buttons == 0);
    assert(b.first_tsc == 100 && b.count == 20 && !b.abs);
    assert(!inputq_take(&q, &b));

    /* A click that starts and ends between two frames is still seen, at the
     * place where it happened. */
    inputq_push(&q, (input_event_t){ .dx = 10 });
    inputq_push(&q, (input_event_t){ .dx = 5, .buttons = INPUT_LEFT });
    inputq_push(&q, (input_event_t){ .dx = 7 });
    inputq_push(&q, (input_event_t){ .dx = 1 });
    assert(inputq_take(&q, &b) && b.dx == 15 && b.buttons == INPUT_LEFT);
    assert(inputq_take(&q, &b) && b.dx == 7 && b.buttons == 0);     /* let go here, then moved on */
    assert(inputq_take(&q, &b) && b.dx == 1 && b.buttons == 0);
    assert(!inputq_take(&q, &b));

    /* A drag merges while the button stays down. */
    inputq_push(&q, (input_event_t){ .buttons = INPUT_MIDDLE });
    assert(inputq_take(&q, &b) && b.buttons == INPUT_MIDDLE);
    inputq_push(&q, (input_event_t){ .dx = 4, .buttons = INPUT_MIDDLE });
    inputq_push(&q, (input_event_t){ .dx = 4, .buttons = INPUT_MIDDLE });
    assert(inputq_take(&q, &b) && b.dx == 8 && b.buttons == INPUT_MIDDLE);
    inputq_push(&q, (input_event_t){ 0 });
    assert(inputq_take(&q, &b) && b.buttons == 0);

    /* A tablet: the last position wins, and steps after it add to it. */
    inputq_push(&q, (input_event_t){ .abs = true, .ax = 5, .ay = 6, .dx = 0 });
    inputq_push(&q, (input_event_t){ .dx = 999 });
    inputq_push(&q, (input_event_t){ .abs = true, .ax = 50, .ay = 60 });
    inputq_push(&q, (input_event_t){ .dx = 3 });
    assert(inputq_take(&q, &b) && b.abs && b.ax == 50 && b.ay == 60 && b.dx == 3);

    /* Full: movement is folded into the newest event and no button is lost. */
    for (int i = 0; i < INPUTQ_SIZE * 3; i++) inputq_push(&q, (input_event_t){ .dx = 1 });
    inputq_push(&q, (input_event_t){ .buttons = INPUT_LEFT });
    inputq_push(&q, (input_event_t){ .buttons = 0 });
    i32 dx = 0; bool down = false; u32 last = 9; int n = 0;
    while (inputq_take(&q, &b)) { dx += b.dx; if (b.buttons & INPUT_LEFT) down = true; last = b.buttons; n++; }
    assert(dx == INPUTQ_SIZE * 3 && down && last == 0 && n == 2);
    /* Even button changes beyond the size end in the right state. */
    for (int i = 0; i < INPUTQ_SIZE * 2; i++) inputq_push(&q, (input_event_t){ .buttons = (u8)(i & 1) });
    while (inputq_take(&q, &b)) last = b.buttons;
    assert(last == 1);
    puts("inputq: ok");
    return 0;
}
