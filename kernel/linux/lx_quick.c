/* CareOS kernel/linux/lx_quick.c -- calls answered on the processor they come from.
 *
 * Programs' threads run on the other processors, the kernel on the first
 * (kernel/smp.c): each call is a trip there and back, and takes the desktop's
 * time. Those that only ask something the answer to which can be read from
 * here need no trip: "wake whoever waits for this word" when nobody does,
 * "sleep while the word is N" when it is not, and giving way to nobody.
 * Runs on another processor's trap stack, interrupts off, in the program's
 * address space: nothing here may write to the kernel's data, take long, or
 * touch the program's memory other than by smp_peek. false: the kernel's turn. */
#include "lx.h"
#include "smp.h"

#ifdef CAREOS_SMP
extern volatile u32 lx_futex_waiting[1024];              /* lx_futex.c: who waits, by the place in the page */
extern volatile bool sched_crowded;                      /* scheduler.c: a thread waits for a processor */
bool lx_quick(registers_t *r) {
    if (r->rax == 24) { if (sched_crowded) return false; __asm__ volatile ("pause"); r->rax = 0; return true; }      /* sched_yield */
    if (r->rax != 202) return false;
    u64 at = r->rdi; u32 op = (u32)r->rsi, cmd = op & 127, v;
    if (at & 3 || at >= 0x800000000000ull) return false;
    u64 cr3; __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    if (cmd == 1 || (cmd == 10 && (u32)r->r9)) {          /* FUTEX_WAKE, FUTEX_WAKE_BITSET */
        __sync_synchronize();                            /* what it wrote to the word is out: who comes to wait from now on sees it */
        if (lx_futex_waiting[(at & 4095) >> 2]) return false;
        r->rax = 0; return true;
    }
    if ((cmd == 0 || (cmd == 9 && (u32)r->r9)) && (at = low_in(cr3, at)) >= LX_USER_MIN && smp_peek(at, &v) && v != (u32)r->rdx) { r->rax = (u64)-(i64)LX_EAGAIN; return true; }
    return false;
}
#endif
