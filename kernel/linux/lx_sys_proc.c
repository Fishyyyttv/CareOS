/* CareOS kernel/linux/lx_sys_proc.c -- process, identity and stdio syscalls. */
#include "lx.h"
#include "native.h"

i64 lx_sys_exit(u64 code, u64 b, u64 c, u64 d, u64 e, u64 f) {
    (void)b; (void)c; (void)d; (void)e; (void)f;
    task_exit_with_status((int)(code & 0xFF));
}

i64 lx_sys_write(u64 fd, u64 buf, u64 n, u64 d, u64 e, u64 f) {
    (void)d; (void)e; (void)f;
    if (fd > 2) return -LX_EBADF;
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    i32 r = syscall_user_write((u32)fd, (const char *)(uintptr_t)buf, (u32)n);
    if (r == -14) return -LX_EFAULT;
    return r;
}
