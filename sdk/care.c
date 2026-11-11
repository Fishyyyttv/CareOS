#include "care.h"
#include <stdarg.h>

/* ---- compiler-required memory routines (gcc may emit calls to these) ---- */
void *memcpy(void *d, const void *s, care_size n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    while (n--) *dd++ = *ss++;
    return d;
}
void *memmove(void *d, const void *s, care_size n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    if (dd < ss) while (n--) *dd++ = *ss++;
    else { dd += n; ss += n; while (n--) *--dd = *--ss; }
    return d;
}
void *memset(void *d, int c, care_size n) {
    unsigned char *dd = d; while (n--) *dd++ = (unsigned char)c; return d;
}
int memcmp(const void *a, const void *b, care_size n) {
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

care_size care_strlen(const char *s) { care_size n = 0; while (s[n]) n++; return n; }
int care_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
char *care_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
void *care_memcpy(void *d, const void *s, care_size n) { return memcpy(d, s, n); }
void *care_memset(void *d, int c, care_size n) { return memset(d, c, n); }
int care_memcmp(const void *a, const void *b, care_size n) { return memcmp(a, b, n); }

/* ---- ABI negotiation ---------------------------------------------------- */
#define LEGACY_FEATURES (CARE_FEAT_STDIO | CARE_FEAT_FILES | CARE_FEAT_CLOCK | CARE_FEAT_SCHED)
unsigned care_abi_version(void) {
    long r = care_call(SYS_ABI_VERSION, 0, 0, 0);
    return r > 0 ? (unsigned)r : 0x00010000u;   /* -EINVAL on a 1.0 kernel */
}
unsigned care_abi_features(void) {
    long r = care_call(SYS_ABI_FEATURES, 0, 0, 0);
    return r > 0 ? (unsigned)r : LEGACY_FEATURES;
}
int care_has_features(unsigned mask) { return (care_abi_features() & mask) == mask; }
void care_require(unsigned mask, const char *program) {
    unsigned have = care_abi_features();
    if ((have & mask) == mask) return;
    care_printf("%s: kernel lacks required features 0x%x (has 0x%x, ABI %u.%u)\n",
                program ? program : "program", mask & ~have, have,
                care_abi_version() >> 16, care_abi_version() & 0xFFFF);
    care_exit(78);
}
int care_home(char *buf, care_size size) { return (int)care_call(SYS_GETHOME, (long)buf, (long)size, 0); }

/* ---- console ------------------------------------------------------------- */
long care_puts(const char *s) { return care_write(1, s, care_strlen(s)); }
void care_print_int(long n) {
    char b[24]; unsigned i = sizeof b;
    unsigned long v = n < 0 ? 0UL - (unsigned long)n : (unsigned long)n;
    do { b[--i] = '0' + v % 10; v /= 10; } while (v);
    if (n < 0) b[--i] = '-';
    care_write(1, b + i, sizeof b - i);
}
void care_print_hex(unsigned long v) {
    char b[24]; unsigned i = sizeof b;
    do { b[--i] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
    care_write(1, b + i, sizeof b - i);
}

int care_printf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char out[512]; unsigned n = 0;
#define PUT(ch) do { if (n < sizeof out - 1) out[n++] = (ch); } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { PUT(*fmt); continue; }
        fmt++;
        int lng = 0;
        while (*fmt == 'l') { lng++; fmt++; }
        char tmp[24]; unsigned t = sizeof tmp;
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s) PUT(*s++);
            continue; }
        case 'c': PUT((char)va_arg(ap, int)); continue;
        case '%': PUT('%'); continue;
        case 'd': {
            long v = lng ? va_arg(ap, long) : va_arg(ap, int);
            unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;
            do { tmp[--t] = '0' + u % 10; u /= 10; } while (u);
            if (v < 0) tmp[--t] = '-';
            break; }
        case 'u': case 'x': {
            unsigned long u = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            unsigned base = *fmt == 'x' ? 16 : 10;
            do { tmp[--t] = "0123456789abcdef"[u % base]; u /= base; } while (u);
            break; }
        case 0: fmt--; continue;
        default: PUT('%'); PUT(*fmt); continue;
        }
        for (unsigned i = t; i < sizeof tmp; i++) PUT(tmp[i]);
    }
#undef PUT
    va_end(ap);
    care_write(1, out, n);
    return (int)n;
}

const char *care_strerror(int e) {
    if (e < 0) e = -e;
    switch (e) {
    case CARE_EPERM: return "EPERM";   case CARE_ENOENT: return "ENOENT";
    case CARE_EIO: return "EIO";       case CARE_EBADF: return "EBADF";
    case CARE_ENOMEM: return "ENOMEM"; case CARE_EACCES: return "EACCES";
    case CARE_EFAULT: return "EFAULT"; case CARE_EISDIR: return "EISDIR";
    case CARE_EINVAL: return "EINVAL"; case CARE_EMFILE: return "EMFILE";
    case CARE_ENOSPC: return "ENOSPC"; case CARE_ENOSYS: return "ENOSYS";
    default: return "EUNKNOWN";
    }
}

/* ---- files --------------------------------------------------------------- */
long care_read_file(const char *path, void *buf, care_size cap) {
    int fd = care_open(path, CARE_O_READ);
    if (fd < 0) return fd;
    care_size total = 0; long r;
    while (total < cap && (r = care_read(fd, (char *)buf + total, cap - total)) > 0) total += (care_size)r;
    care_close(fd);
    if (total < cap) ((char *)buf)[total] = 0;
    return (long)total;
}
long care_write_file(const char *path, const void *buf, care_size n) {
    int fd = care_open(path, CARE_O_WRITE | CARE_O_CREATE);
    if (fd < 0) return fd;
    care_size done = 0;
    while (done < n) {
        long r = care_write(fd, (const char *)buf + done, n - done);
        if (r <= 0) { care_close(fd); return r ? r : -CARE_EIO; }
        done += (care_size)r;
    }
    care_close(fd);
    return 0;
}
int care_home_path(char *out, care_size cap, const char *name) {
    int h = care_home(out, cap);
    if (h < 0) return h;
    care_size nl = care_strlen(name);
    if ((care_size)h + 1 + nl + 1 > cap) return -CARE_EINVAL;
    out[h] = '/'; care_strcpy(out + h + 1, name);
    return (int)(h + 1 + nl);
}

/* ---- arena allocator (64 KiB, private BSS) ------------------------------ */
static unsigned char arena[65536] __attribute__((aligned(16)));
static care_size used;
void *care_alloc(care_size n) {
    if (!n || n > sizeof arena - used) return (void *)0;
    care_size rounded = (n + 15) & ~15UL;
    if (rounded > sizeof arena - used) return (void *)0;
    void *p = arena + used; used += rounded; return p;
}
void care_alloc_reset(void) { used = 0; }
