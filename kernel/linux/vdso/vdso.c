/* CareOS kernel/linux/vdso/vdso.c -- the little library the kernel puts into
 * every Linux program (AT_SYSINFO_EHDR), as Linux does. It tells the time as
 * timer_us() (drivers/timer.c) does, to the microsecond. User code: built on its own,
 * linked by vdso.lds, carried in the kernel as a file. */
#include "../lx_vdso.h"
typedef long i64; typedef unsigned long u64;
/* Not const, though it cannot be written here: the compiler would take it never to change. */
extern volatile lx_vvar_t vvar __attribute__((visibility("hidden")));

static inline i64 ask(long n, long a, long b) {
    i64 r; __asm__ volatile ("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b) : "rcx", "r11", "memory"); return r;
}
/* Microseconds since boot, or since 1970; 0 if the kernel has to be asked. */
static inline u64 now_us(int wall) {
    for (;;) {
        unsigned s = vvar.seq, per = vvar.per_us;
        if (s & 1) { __asm__ volatile ("pause"); continue; }
        __asm__ volatile ("" ::: "memory");
        u64 at = vvar.tsc, us = vvar.us, epoch = vvar.epoch_us; unsigned most = vvar.tick_us - 1, lo, hi;
        __asm__ volatile ("lfence; rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
        if (vvar.seq != s) continue;
        if (!per || (wall && !epoch)) return 0;
        i64 d = (i64)(((u64)hi << 32 | lo) - at);
        u64 in = d > 0 ? (u64)d / per : 0;
        return us + (in > most ? most : in) + (wall ? epoch : 0);
    }
}
int __vdso_clock_gettime(int clk, i64 *ts) {
    u64 us = (unsigned)clk > 9 ? 0 : now_us(clk == 0 || clk == 5 || clk == 8);
    if (!us) return (int)ask(228, clk, (long)ts);
    ts[0] = (i64)(us / 1000000); ts[1] = (i64)(us % 1000000 * 1000);
    return 0;
}
int __vdso_gettimeofday(i64 *tv, void *tz) {
    u64 us = tv ? now_us(1) : 0;
    if (!us) return (int)ask(96, (long)tv, (long)tz);
    tv[0] = (i64)(us / 1000000); tv[1] = (i64)(us % 1000000);
    return 0;
}
i64 __vdso_time(i64 *t) {
    u64 us = now_us(1);
    if (!us) return ask(201, (long)t, 0);
    i64 s = (i64)(us / 1000000); if (t) *t = s;
    return s;
}
int __vdso_clock_getres(int clk, i64 *ts) { return (int)ask(229, clk, (long)ts); }
#define ALSO(name) __typeof__(__vdso_##name) name __attribute__((weak, alias("__vdso_" #name)))
ALSO(clock_gettime); ALSO(gettimeofday); ALSO(time); ALSO(clock_getres);
