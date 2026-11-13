/* web/third_party/ffmpeg_careos.h -- forced-included into every FFmpeg file
 * (web/third_party/ffmpeg). Fills the parts of the C library FFmpeg's decoders
 * need that CareOS's small libc (include/libc) does not declare. The bodies
 * are in web/third_party/ffmpeg_shim.c. */
#ifndef CAREOS_FFMPEG_CAREOS_H
#define CAREOS_FFMPEG_CAREOS_H
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

#ifndef EPERM
#define EPERM    1
#endif
#ifndef ESRCH
#define ESRCH    3
#endif
#ifndef EINTR
#define EINTR    4
#endif
#ifndef ENXIO
#define ENXIO    6
#endif
#ifndef E2BIG
#define E2BIG    7
#endif
#ifndef EBADF
#define EBADF    9
#endif
#ifndef EAGAIN
#define EAGAIN  11
#endif
#ifndef EBUSY
#define EBUSY   16
#endif
#ifndef ENODEV
#define ENODEV  19
#endif
#ifndef ENOTDIR
#define ENOTDIR 20
#endif
#ifndef ENFILE
#define ENFILE  23
#endif
#ifndef EMFILE
#define EMFILE  24
#endif
#ifndef EFBIG
#define EFBIG   27
#endif
#ifndef ENOSPC
#define ENOSPC  28
#endif
#ifndef ESPIPE
#define ESPIPE  29
#endif
#ifndef EROFS
#define EROFS   30
#endif
#ifndef EPIPE
#define EPIPE   32
#endif
#ifndef EDOM
#define EDOM    33
#endif
#ifndef ERANGE
#define ERANGE  34
#endif
#ifndef ENOSYS
#define ENOSYS  38
#endif
#ifndef EILSEQ
#define EILSEQ  84
#endif
#ifndef ENOTSUP
#define ENOTSUP 95
#endif
#ifndef ETIMEDOUT
#define ETIMEDOUT 110
#endif

#ifndef ECHILD
#define ECHILD 10
#endif
#ifndef EFAULT
#define EFAULT 14
#endif
#ifndef ENOEXEC
#define ENOEXEC 8
#endif
#ifndef EMLINK
#define EMLINK 31
#endif
#ifndef ENOTTY
#define ENOTTY 25
#endif
#ifndef EDEADLK
#define EDEADLK 35
#endif
#ifndef ENAMETOOLONG
#define ENAMETOOLONG 36
#endif
#ifndef ENOLCK
#define ENOLCK 37
#endif
#ifndef EXDEV
#define EXDEV 18
#endif
#ifndef ENOTEMPTY
#define ENOTEMPTY 39
#endif

#include <inttypes.h>
#ifndef PRId8
#define PRId8 "d"
#define PRIi8 "i"
#define PRIu8 "u"
#define PRIx8 "x"
#define PRIX8 "X"
#define PRId16 "d"
#define PRIi16 "i"
#define PRIu16 "u"
#define PRIx16 "x"
#define PRIX16 "X"
#define PRIi32 "i"
#define PRIX32 "X"
#define PRIo32 "o"
#define PRIi64 "li"
#define PRIo64 "lo"
#endif

#ifndef static_assert
#define static_assert _Static_assert
#endif

typedef long clock_t;
#define CLOCKS_PER_SEC 1000000l
clock_t clock(void);

long long strtoll(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);
double strtod(const char *s, char **end);
long long llabs(long long v);
long labs(long v);
char *strerror(int e);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strtok_r(char *s, const char *delim, char **save);
#endif
