// nostdlib
/* brk, mmap, munmap, mprotect from a raw Linux program. */
#include "lxt.h"
#define SYS_mmap 9
#define SYS_mprotect 10
#define SYS_munmap 11
#define SYS_brk 12
static void fail(const char *m) { lxt_puts("FAIL "); lxt_puts(m); lxt_puts("\n"); lxt_exit(1); }
static void body(void) {
    long b0 = lxt_sys(SYS_brk, 0, 0, 0);
    if (b0 <= 0) fail("brk query");
    long b1 = lxt_sys(SYS_brk, b0 + (1 << 20), 0, 0);
    if (b1 != b0 + (1 << 20)) fail("brk grow");
    volatile char *p = (char *)b0;
    for (long i = 0; i < (1 << 20); i += 4096) p[i] = (char)i;
    if (p[4096 * 7] != (char)(4096 * 7)) fail("brk touch");
    if (lxt_sys(SYS_brk, b0 + 4096, 0, 0) != b0 + 4096) fail("brk shrink");
    if (lxt_sys(SYS_brk, b0 - 4096 * 1000, 0, 0) != b0 + 4096) fail("brk below start must not move");

    long n = 8 << 20;
    char *m = (char *)lxt_sys6(SYS_mmap, 0, n, 3 /*RW*/, 0x22 /*PRIVATE|ANON*/, -1, 0);
    if ((long)m < 0) fail("mmap");
    for (long i = 0; i < n; i += 4096) m[i] = (char)(i >> 12);
    for (long i = 0; i < n; i += 4096) if (m[i] != (char)(i >> 12)) fail("mmap readback");
    if (m[1] != 0) fail("mmap zeroed");
    if (lxt_sys(SYS_munmap, (long)m + 4096 * 10, 4096 * 4, 0) != 0) fail("munmap middle");
    m[4096 * 9] = 1; m[4096 * 14] = 2;
    if (lxt_sys(SYS_mprotect, (long)m, 4096, 1 /*R*/) != 0) fail("mprotect");
    m[4096 * 2] = 3;
    if (m[0] != 0) fail("mprotect keeps contents");
    if (lxt_sys(SYS_munmap, (long)m + 1, 4096, 0) != -22) fail("munmap unaligned EINVAL");
    if (lxt_sys6(SYS_mmap, 0, 0, 3, 0x22, -1, 0) != -22) fail("mmap len 0 EINVAL");
    char *fx = (char *)lxt_sys6(SYS_mmap, (long)m + 4096 * 10, 4096, 3, 0x32 /*FIXED*/, -1, 0);
    if (fx != m + 4096 * 10) fail("mmap fixed");
    fx[5] = 9;
    if (lxt_sys(149, (long)m + 5, 8192, 0) != 0 || lxt_sys(150, (long)m, 4096, 0) != 0 || lxt_sys(325, (long)m, 4096, 0) != 0) fail("mlock");
    if (lxt_sys(149, (long)m + 4096 * 9, 4096 * 3, 0) != -12) fail("mlock over a hole ENOMEM");
    if (lxt_sys(151, 1, 0, 0) != 0 || lxt_sys(151, 0, 0, 0) != -22 || lxt_sys(152, 0, 0, 0) != 0) fail("mlockall");
    if (lxt_sys(SYS_munmap, (long)m, n, 0) != 0) fail("munmap all");
    lxt_puts("mem ok\n");
}
LXT_START(body())
