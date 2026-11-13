/* web/third_party/ffmpeg_shim.c -- the C library pieces FFmpeg's decoders use
 * that the kernel's libc (kernel/libc_shim.c, musl-math) does not have.
 * Built with the FP flags like the rest of web/. */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "ffmpeg_careos.h"


/* ---- math (float versions are computed in double: fine for decoding) ---- */
float  atanf(float x)            { return (float)atan(x); }
float  cbrtf(float x)            { return (float)cbrt(x); }
double exp2(double x)            { return exp(x * 0.69314718055994530942); }
float  exp2f(float x)            { return (float)exp2(x); }
float  ldexpf(float x, int e)    { return (float)scalbn(x, e); }
float  log2f(float x)            { return (float)(log(x) * 1.44269504088896340736); }
float  powf(float x, float y)    { return (float)pow(x, y); }
long   lrintf(float x)           { return (long)rint(x); }
long long llrint(double x)       { return (long long)rint(x); }
long long llrintf(float x)       { return (long long)rint(x); }
long long llabs(long long v)     { return v < 0 ? -v : v; }
long labs(long v)                { return v < 0 ? -v : v; }
/* gcc turns sin(x) and cos(x) of the same x into these -- including here, which
 * would make sincos call itself forever: this file is built with -fno-builtin,
 * and the barrier keeps the two calls apart even so. */
void sincos(double x, double *s, double *c) { double y = x; *s = sin(x); __asm__ volatile ("" : "+x"(y)); *c = cos(y); }
void sincosf(float x, float *s, float *c) { double y = x; *s = (float)sin(x); __asm__ volatile ("" : "+x"(y)); *c = (float)cos(y); }

int __fpclassify(double x) {
    union { double d; uint64_t u; } v = { x };
    int e = (int)(v.u >> 52 & 0x7ff);
    if (!e) return (v.u << 1) ? FP_SUBNORMAL : FP_ZERO;
    if (e == 0x7ff) return (v.u << 12) ? FP_NAN : FP_INFINITE;
    return FP_NORMAL;
}

/* ---- strings / numbers ---- */
size_t strspn(const char *s, const char *acc) {
    size_t n = 0;
    while (s[n] && strchr(acc, s[n])) n++;
    return n;
}
size_t strcspn(const char *s, const char *rej) {
    size_t n = 0;
    while (s[n] && !strchr(rej, s[n])) n++;
    return n;
}
unsigned long long strtoull(const char *s, char **end, int base) { return strtoul(s, end, base); }

double strtod(const char *s, char **end) {
    const char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    int neg = 0;
    if (*p == '+' || *p == '-') neg = (*p++ == '-');
    double v = 0; int any = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); any = 1; }
    if (*p == '.') { p++; double f = 0.1; while (*p >= '0' && *p <= '9') { v += (*p++ - '0') * f; f *= 0.1; any = 1; } }
    if (any && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1; int en = 0, e = 0;
        if (*q == '+' || *q == '-') en = (*q++ == '-');
        if (*q >= '0' && *q <= '9') { while (*q >= '0' && *q <= '9') e = e * 10 + (*q++ - '0'); v *= pow(10, en ? -e : e); p = q; }
    }
    if (end) *end = (char *)(any ? p : s);
    return neg ? -v : v;
}

void *bsearch(const void *key, const void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *)) {
    const unsigned char *b = (const unsigned char *)base;
    while (n) {
        size_t mid = n / 2;
        int c = cmp(key, b + mid * sz);
        if (!c) return (void *)(b + mid * sz);
        if (c > 0) { b += (mid + 1) * sz; n -= mid + 1; } else n = mid;
    }
    return NULL;
}

/* ---- time: only used for metadata dates and random seeds ---- */
clock_t clock(void) { return (clock_t)(timer_ms() * 1000); }

static struct tm s_tm;
struct tm *gmtime_r(const time_t *t, struct tm *r) {
    long long s = *t, days = s / 86400, rem = s % 86400;
    if (rem < 0) { rem += 86400; days--; }
    r->tm_hour = (int)(rem / 3600); r->tm_min = (int)(rem % 3600 / 60); r->tm_sec = (int)(rem % 60);
    r->tm_wday = (int)((days + 4) % 7); if (r->tm_wday < 0) r->tm_wday += 7;
    long long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = (long long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    r->tm_year = (int)(y - 1900); r->tm_mon = (int)m - 1; r->tm_mday = (int)d;
    r->tm_yday = 0; r->tm_isdst = 0;
    return r;
}
struct tm *gmtime(const time_t *t) { return gmtime_r(t, &s_tm); }
struct tm *localtime(const time_t *t) { return gmtime_r(t, &s_tm); }
struct tm *localtime_r(const time_t *t, struct tm *r) { return gmtime_r(t, r); }
time_t mktime(struct tm *tm) {
    long long y = tm->tm_year + 1900, m = tm->tm_mon + 1;
    if (m <= 2) y--;
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + tm->tm_mday - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097 + doe - 719468;
    return (time_t)(days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm) {
    /* FFmpeg only formats ISO dates into metadata: "%Y-%m-%d %H:%M:%S" and kin */
    size_t n = 0;
    for (const char *f = fmt; *f && n + 1 < max; f++) {
        if (*f != '%' || !f[1]) { s[n++] = *f; continue; }
        char b[16]; b[0] = 0;
        switch (*++f) {
        case 'Y': snprintf(b, sizeof b, "%d", tm->tm_year + 1900); break;
        case 'm': snprintf(b, sizeof b, "%02d", tm->tm_mon + 1); break;
        case 'd': snprintf(b, sizeof b, "%02d", tm->tm_mday); break;
        case 'H': snprintf(b, sizeof b, "%02d", tm->tm_hour); break;
        case 'M': snprintf(b, sizeof b, "%02d", tm->tm_min); break;
        case 'S': snprintf(b, sizeof b, "%02d", tm->tm_sec); break;
        case '%': b[0] = '%'; b[1] = 0; break;
        default: break;
        }
        for (char *c = b; *c && n + 1 < max; c++) s[n++] = *c;
    }
    s[n] = 0;
    return n;
}

/* ---- stdio bits only reached from logging ---- */
int fputs(const char *s, FILE *f) { (void)f; extern void serial_write(const char *); serial_write(s); return 0; }
int fputc(int ch, FILE *f) { char b[2] = { (char)ch, 0 }; return fputs(b, f) < 0 ? -1 : ch; }
FILE *fdopen(int fd, const char *mode) { (void)fd; (void)mode; return NULL; }
