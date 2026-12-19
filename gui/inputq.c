/* gui/inputq.c -- pointer event queue (see inputq.h). */
#include "inputq.h"

void inputq_push(inputq_t *q, input_event_t e) {
    if (q->n) {
        /* Merge into the newest event when it says the same about the buttons:
         * the queue then only grows with button changes. When full, merge anyway
         * and keep the newest state. */
        input_event_t *l = &q->e[(q->head + q->n - 1) % INPUTQ_SIZE];
        u8 before = q->n > 1 ? q->e[(q->head + q->n - 2) % INPUTQ_SIZE].buttons : q->buttons;
        if ((l->buttons == e.buttons && l->buttons == before) || q->n == INPUTQ_SIZE) {
            if (e.abs) { l->abs = true; l->ax = e.ax; l->ay = e.ay; l->dx = e.dx; l->dy = e.dy; }
            else { l->dx += e.dx; l->dy += e.dy; }
            l->wheel += e.wheel;
            l->buttons = e.buttons;
            if (l->merged < 0xFFFF) l->merged++;
            return;
        }
    }
    q->e[(q->head + q->n++) % INPUTQ_SIZE] = e;
}

bool inputq_take(inputq_t *q, input_batch_t *b) {
    if (!q->n) return false;
    kmemset(b, 0, sizeof *b);
    b->first_tsc = q->e[q->head].tsc;
    while (q->n) {
        const input_event_t *e = &q->e[q->head];
        if (e->abs) { b->abs = true; b->ax = e->ax; b->ay = e->ay; b->dx = e->dx; b->dy = e->dy; }
        else { b->dx += e->dx; b->dy += e->dy; }
        b->wheel += e->wheel;
        b->buttons = e->buttons;
        b->count += 1u + e->merged;
        q->head = (q->head + 1) % INPUTQ_SIZE; q->n--;
        if (b->buttons != q->buttons) { q->buttons = b->buttons; break; }
    }
    return true;
}
