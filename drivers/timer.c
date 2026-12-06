/* =============================================================================
 * CareOS - drivers/timer.c
 * PIT (Programmable Interval Timer) driver
 * ============================================================================= */
#include "kernel.h"
#include "usb.h"
void audio_pump(void);   /* kernel/audio.c */

static volatile u32 ticks = 0;

void timer_tick_advance(void) {
    ticks++;
    usb_poll_irq();     /* the scheduler replaces timer_irq, so poll from the tick itself */
    audio_pump();       /* likewise: from timer_irq alone the mixer stopped once the scheduler ran */
}

static void timer_irq(registers_t *r) {
    (void)r;
    timer_tick_advance();
}

void timer_init(u32 hz) {
    register_interrupt_handler(IRQ0, timer_irq);

    u32 divisor = 1193180 / hz;
    outb(PIT_CMD, 0x36);                     /* Channel 0, lobyte/hibyte, mode 3 */
    outb(PIT_CHANNEL0, (u8)(divisor & 0xFF));
    outb(PIT_CHANNEL0, (u8)((divisor >> 8) & 0xFF));
}

u32 timer_get_ticks(void) { return ticks; }

/* Milliseconds since boot. The one clock GUI/net code should use -- raw
 * ticks were once mistaken for ms throughout the GUI while PIT_HZ was 100. */
u32 timer_ms(void) { return ticks * (1000u / PIT_HZ); }

/* Waits at least `ms`: the first tick can come right after the call, so one
 * extra tick is added (hardware reset delays must not come up short). */
void timer_wait(u32 ms) {
	u32 start = timer_ms(), want = ms ? ms + 1000u / PIT_HZ : 0;
	while ((u32)(timer_ms() - start) < want) {
		__asm__ volatile ("hlt");
	}
}
