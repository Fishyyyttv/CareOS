/* gui/inputq.h -- pointer events between the drivers and the desktop (pure,
 * host-tested).
 *
 * The drivers push one timestamped event per report. The desktop takes batches:
 * any run of movement and wheel becomes one batch, so panning never builds up a
 * backlog, while a change of buttons ends the batch, so a quick click between
 * two frames is neither lost nor moved. One producer side and one consumer;
 * the caller keeps interrupts off around both. */
#ifndef CAREOS_INPUTQ_H
#define CAREOS_INPUTQ_H
#include "pure.h"

#define INPUTQ_SIZE 64
#define INPUT_LEFT   1u
#define INPUT_RIGHT  2u
#define INPUT_MIDDLE 4u

typedef struct {
    u64  tsc;
    i32  dx, dy;                 /* Q8 pixels */
    i32  wheel;
    u32  ax, ay;                 /* 0..32767 across the screen, when abs */
    bool abs;
    u8   buttons;                /* state after this event */
    u16  merged;                 /* reports folded into this one */
} input_event_t;

typedef struct {
    u64  first_tsc;              /* when the oldest merged event came in */
    i32  dx, dy, wheel;          /* dx, dy: after the absolute position, if there is one */
    u32  ax, ay;
    bool abs;
    u8   buttons;
    u32  count;
} input_batch_t;

typedef struct {
    input_event_t e[INPUTQ_SIZE];
    u32 head, n;
    u8  buttons;                 /* as of the last batch taken */
} inputq_t;

void inputq_push(inputq_t *q, input_event_t e);
bool inputq_take(inputq_t *q, input_batch_t *out);      /* false: nothing happened */

#endif
