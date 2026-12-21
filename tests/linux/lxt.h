/* Raw Linux syscall helpers for -nostdlib guest tests (tests/linux). */
#ifndef LXT_H
#define LXT_H
static inline long lxt_sys(long n, long a, long b, long c) {
    long r;
    __asm__ volatile ("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
static inline long lxt_sys6(long n, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    __asm__ volatile ("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
static inline long lxt_write(int fd, const void *p, long n) { return lxt_sys(1, fd, (long)p, n); }
static inline long lxt_strlen(const char *s) { long n = 0; while (s[n]) n++; return n; }
static inline void lxt_puts(const char *s) { lxt_write(1, s, lxt_strlen(s)); }
__attribute__((noreturn)) static inline void lxt_exit(int code) {
    for (;;) lxt_sys(231, code, 0, 0);
}
#define LXT_START(body) \
    __attribute__((noreturn)) void _start(void) { body; lxt_exit(0); }
#endif
