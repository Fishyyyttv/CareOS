#ifndef CARE_SDK_H
#define CARE_SDK_H
/* CareOS SDK public header. ABI contract: careos_abi.h / docs/abi.md.
 * This is NOT the Linux syscall ABI. Freestanding: no libc is available. */
#include "careos_abi.h"

typedef unsigned long care_size;
#define CARE_SDK_VERSION_MAJOR 1
#define CARE_SDK_VERSION_MINOR 1
#ifndef NULL
#define NULL ((void *)0)
#endif

/* Legacy names kept for source compatibility with SDK 1.0 programs. */
enum { CARE_READ = CARE_O_READ, CARE_WRITE = CARE_O_WRITE, CARE_CREATE = CARE_O_CREATE };

/* Raw syscall, up to 5 arguments (RBX, RCX, RDX, RSI, RDI). */
static inline long care_syscall5(long n, long a, long b, long c, long d, long e) {
    register long rsi __asm__("rsi") = d;
    register long rdi __asm__("rdi") = e;
    __asm__ volatile ("int $0x80" : "+a"(n)
                      : "b"(a), "c"(b), "d"(c), "r"(rsi), "r"(rdi) : "memory", "cc");
    return n;
}
static inline long care_call(long n, long a, long b, long c) {
    return care_syscall5(n, a, b, c, 0, 0);
}

static inline long care_read(int fd, void *p, care_size n) { return care_call(SYS_READ, fd, (long)p, n); }
static inline long care_write(int fd, const void *p, care_size n) { return care_call(SYS_WRITE, fd, (long)p, n); }
static inline int care_open(const char *p, int flags) { return (int)care_call(SYS_OPEN, (long)p, flags, 0); }
static inline int care_close(int fd) { return (int)care_call(SYS_CLOSE, fd, 0, 0); }
static inline void care_sleep(unsigned ms) { care_call(SYS_SLEEP, ms, 0, 0); }
static inline int care_pid(void) { return (int)care_call(SYS_GETPID, 0, 0, 0); }
static inline unsigned care_time(void) { return (unsigned)care_call(SYS_GETTIME, 0, 0, 0); }
static inline void care_yield(void) { care_call(SYS_YIELD, 0, 0, 0); }
__attribute__((noreturn)) static inline void care_exit(int code) {
    care_call(SYS_EXIT, code, 0, 0);
    for (;;) care_yield();
}

/* ---- Logging (SYS_LOG / SYS_DMESG) ---------------------------------------
 * care_log() appends a tagged record (tag = process name) to the kernel log;
 * care_dmesg() copies formatted log text into buf (returns length, negative on
 * error). Levels follow syslog: 0 emerg .. 3 err, 4 warn, 6 info, 7 debug. */
enum { CARE_LOG_ERR = 3, CARE_LOG_WARN = 4, CARE_LOG_NOTICE = 5, CARE_LOG_INFO = 6, CARE_LOG_DEBUG = 7 };
static inline int care_log(int level, const char *msg) { return (int)care_call(SYS_LOG, level, (long)msg, 0); }
static inline long care_dmesg(char *buf, care_size cap, int max_level) { return care_call(SYS_DMESG, (long)buf, (long)cap, max_level); }

/* ---- ABI negotiation -----------------------------------------------------
 * care_abi_version() returns packed (major<<16)|minor of the RUNNING kernel,
 * or 0x00010000 (1.0) if the kernel predates SYS_ABI_VERSION. */
unsigned care_abi_version(void);
/* Bitmask of supported CARE_FEAT_* (1.0 kernels: the 1.0 set). */
unsigned care_abi_features(void);
/* Non-zero if every bit in `mask` is supported. */
int care_has_features(unsigned mask);
/* Require features or print a diagnostic and exit(78). */
void care_require(unsigned mask, const char *program);
/* Copy home directory into buf; returns length or -errno. */
int care_home(char *buf, care_size size);

/* ---- strings / memory (freestanding replacements) ---------------------- */
care_size care_strlen(const char *s);
int care_strcmp(const char *a, const char *b);
char *care_strcpy(char *d, const char *s);
void *care_memcpy(void *d, const void *s, care_size n);
void *care_memset(void *d, int c, care_size n);
int care_memcmp(const void *a, const void *b, care_size n);

/* ---- console output ------------------------------------------------------ */
long care_puts(const char *s);
void care_print_int(long n);
void care_print_hex(unsigned long n);
/* Tiny printf: %s %d %u %x %c %%  (with optional l). Max 511 bytes/call. */
int care_printf(const char *fmt, ...);
/* Name of an errno value, positive or negated (e.g. -2 -> "ENOENT"). */
const char *care_strerror(int err);

/* ---- file helpers -------------------------------------------------------- */
/* Read file into buf (NUL-terminated if room); returns bytes or -errno. */
long care_read_file(const char *path, void *buf, care_size cap);
/* Append all of buf, creating the file if needed; returns 0 or -errno. */
long care_write_file(const char *path, const void *buf, care_size n);
/* Build "<home>/<name>" in out; returns length or -errno. */
int care_home_path(char *out, care_size cap, const char *name);

/* ---- allocation ---------------------------------------------------------- */
void *care_alloc(care_size bytes);
void care_alloc_reset(void);

/* Compile-time frozen-ABI sanity checks. */
_Static_assert(SYS_EXIT == 1 && SYS_WRITE == 3 && SYS_YIELD == 10 && SYS_GETHOME == 13,
               "CareOS syscall numbers are frozen");
#endif
