#ifndef CARE_SDK_H
#define CARE_SDK_H
/* CareOS native ABI v1. This is not the Linux syscall ABI. */
typedef unsigned long care_size;
enum { CARE_READ = 0, CARE_WRITE = 1, CARE_CREATE = 2 };
static inline long care_call(long n, long a, long b, long c) {
    __asm__ volatile ("int $0x80" : "+a"(n) : "b"(a), "c"(b), "d"(c) : "memory", "cc");
    return n;
}
static inline long care_read(int fd, void *p, care_size n) { return care_call(2, fd, (long)p, n); }
static inline long care_write(int fd, const void *p, care_size n) { return care_call(3, fd, (long)p, n); }
static inline int care_open(const char *p, int flags) { return (int)care_call(4, (long)p, flags, 0); }
static inline int care_close(int fd) { return (int)care_call(5, fd, 0, 0); }
static inline void care_sleep(unsigned ms) { care_call(6, ms, 0, 0); }
static inline int care_pid(void) { return (int)care_call(7, 0, 0, 0); }
static inline unsigned care_time(void) { return (unsigned)care_call(9, 0, 0, 0); }
static inline void care_yield(void) { care_call(10, 0, 0, 0); }
__attribute__((noreturn)) static inline void care_exit(int code) {
    care_call(1, code, 0, 0);
    for (;;) care_yield();
}
care_size care_strlen(const char *s);
long care_puts(const char *s);
void care_print_int(long n);
void *care_alloc(care_size bytes);
void care_alloc_reset(void);
#endif
