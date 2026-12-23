/* =============================================================================
 * CareOS - drivers/timer.c
 * PIT (Programmable Interval Timer) driver
 * ============================================================================= */
#include "kernel.h"
#include "usb.h"
void audio_pump(void);   /* kernel/audio.c */
void lx_vdso_tick(u64 tsc, u64 us, u32 per_us, u32 tick_us);   /* kernel/linux/lx_vdso.c: programs read the same clock */

static volatile u32 ticks = 0;

/* Between two ticks the processor's own counter tells the time. Its speed is
 * measured against the ticks, over a second or so at a time. */
#define TICK_US (1000000u / PIT_HZ)
#define SPAN    256u                             /* ticks */
static u64 s_tsc, s_span_tsc; static u32 s_span_tick, s_per_us;
static inline u64 tsc(void) { u32 lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static void tick_mark(void) {
    s_tsc = tsc();
    u32 n = ticks - s_span_tick;
    if (!s_span_tsc) { s_span_tsc = s_tsc; s_span_tick = ticks; return; }
    if (n < SPAN && (s_per_us || n < 8)) return;                    /* a first guess early on */
    u64 per = (s_tsc - s_span_tsc) / ((u64)n * TICK_US);
    if (per && per < 100000) s_per_us = (u32)per;
    if (n >= SPAN) { s_span_tsc = s_tsc; s_span_tick = ticks; }
}
/* Microseconds since boot: never goes back, never past the next tick. */
u64 timer_us(void) {
    u64 f; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    static u64 s_last;
    u64 in = s_per_us ? (tsc() - s_tsc) / s_per_us : 0;
    if (in >= TICK_US) in = TICK_US - 1;
    u64 t = (u64)ticks * TICK_US + in;
    if (t < s_last) t = s_last; else s_last = t;
    if (f & 0x200) __asm__ volatile ("sti" ::: "memory");
    return t;
}
u32 timer_ms_fine(void) { return (u32)(timer_us() / 1000); }
/* timer_ms(), but not before now: now + n of this is never early. */
u32 timer_ms_up(void) { return (u32)((timer_us() + 999) / 1000); }

void timer_tick_advance(void) {
    ticks++;
    tick_mark();
    lx_vdso_tick(s_tsc, (u64)ticks * TICK_US, s_per_us, TICK_US);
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
