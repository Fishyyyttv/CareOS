/* =============================================================================
 * careos_abi.h -- CareOS native user-space ABI, FROZEN contract (ABI 1.x)
 *
 * This header is shared verbatim by the kernel (kernel/syscall.c) and the SDK.
 * It is dependency-free so it can be included from freestanding C and from
 * host tools. See sdk/docs/abi.md for the normative description.
 *
 * Compatibility rules (summary):
 *   - Syscall numbers and argument meaning NEVER change once listed here.
 *   - New syscalls get new numbers and a feature bit; MINOR is bumped.
 *   - MAJOR is bumped only for an incompatible change (loader refuses old
 *     MAJOR values it does not support; ELF ident byte 12 carries MAJOR).
 *   - Applications discover capabilities at run time with SYS_ABI_FEATURES
 *     rather than by comparing version numbers.
 * ========================================================================== */
#ifndef CAREOS_ABI_H
#define CAREOS_ABI_H

#define CAREOS_ABI_MAJOR 1
#define CAREOS_ABI_MINOR 1   /* 1.0 = syscalls 1-10; 1.1 adds 11-13 */

/* Packed form returned by SYS_ABI_VERSION: (major << 16) | minor. */
#define CAREOS_ABI_VERSION ((CAREOS_ABI_MAJOR << 16) | CAREOS_ABI_MINOR)
#define CAREOS_ABI_VER_MAJOR(v) (((v) >> 16) & 0xFFFF)
#define CAREOS_ABI_VER_MINOR(v) ((v) & 0xFFFF)

/* Calling convention: `int $0x80`; number in RAX; args RBX, RCX, RDX, RSI, RDI;
 * result in RAX (negative = -errno). All other registers are preserved. */

/* ---- Syscall numbers (frozen) -------------------------------------------- */
#define SYS_RESERVED0     0  /* always -EINVAL */
#define SYS_EXIT          1  /* exit(status)                    noreturn      */
#define SYS_READ          2  /* read(fd, buf, count)            -> bytes      */
#define SYS_WRITE         3  /* write(fd, buf, count)           -> bytes      */
#define SYS_OPEN          4  /* open(path, flags, 0)            -> fd         */
#define SYS_CLOSE         5  /* close(fd)                       -> 0          */
#define SYS_SLEEP         6  /* sleep(milliseconds)             -> 0          */
#define SYS_GETPID        7  /* getpid()                        -> pid        */
#define SYS_BRK           8  /* reserved; returns -ENOSYS in ABI 1.x          */
#define SYS_GETTIME       9  /* gettime()                       -> ms uptime  */
#define SYS_YIELD        10  /* yield()                         -> 0          */
/* ABI 1.1 */
#define SYS_ABI_VERSION  11  /* abi_version()                   -> packed ver */
#define SYS_ABI_FEATURES 12  /* abi_features(requested_mask)    -> granted    */
#define SYS_GETHOME      13  /* gethome(buf, size)              -> length     */
#define SYS_COUNT        14  /* one past the last frozen ABI 1.x core number   */

/* ---- Extension syscalls (CareOS 'everything' tree) -------------------------
 * Assigned by the integration merge; numbers are unique across all features.
 * Kernel dispatch table size is SYS_TABLE_SIZE (nr >= it -> -EINVAL), plus the
 * separate UI range 32..38 (care_ui_abi.h). */
#define SYS_GETUID       14  /* getuid()                        -> uid        */
#define SYS_GETGID       15  /* getgid()                        -> gid        */
#define SYS_ACCESS       16  /* access(path, mode 4r/2w/1x)     -> 0/-errno   */
#define SYS_CHMOD        17  /* chmod(path, mode)               -> 0/-errno   */
#define SYS_CHOWN        18  /* chown(path, uid, gid)           -> 0/-errno   */
#define SYS_LOG          19  /* log(level, msg)                 -> 0/-errno   */
#define SYS_DMESG        20  /* dmesg(buf, cap, max_level)      -> len/-errno */
#define SYS_IPC          21  /* multiplexed IPC: (op, a, b, c, d); see care_ipc.h */
#define SYS_AUDIO_OPEN   22  /* (rate, channels, bits)          -> handle     */
#define SYS_AUDIO_WRITE  23  /* (handle, buf, len)              -> bytes      */
#define SYS_AUDIO_CLOSE  24  /* (handle)                        -> 0          */
#define SYS_AUDIO_VOLUME 25  /* (handle|master, percent)        -> 0          */
#define SYS_AUDIO_CTL    26  /* (op, a, b)                                    */
#define SYS_CRASH_TEST   27  /* TEST BUILDS ONLY (CRASH_TEST=1): ring-0 fault in a syscall */
#define SYS_TABLE_SIZE   28  /* one past the last number in the INT 0x80 table */

/* ---- Feature bits (SYS_ABI_FEATURES) --------------------------------------
 * abi_features(0)    returns every bit the running kernel supports.
 * abi_features(mask) returns (mask & supported). The app compares the result
 * with what it needs and degrades or exits; nothing is "enabled" by asking in
 * ABI 1.x (all supported features are always on), but the call is the
 * negotiation point reserved for future opt-in features. */
#define CARE_FEAT_STDIO     (1u << 0)  /* read/write on fds 0,1,2            */
#define CARE_FEAT_FILES     (1u << 1)  /* open/read/write/close on files     */
#define CARE_FEAT_CLOCK     (1u << 2)  /* gettime, sleep                     */
#define CARE_FEAT_SCHED     (1u << 3)  /* yield, getpid                      */
#define CARE_FEAT_ABI_QUERY (1u << 4)  /* syscalls 11 and 12                 */
#define CARE_FEAT_HOME      (1u << 5)  /* gethome (13)                       */
/* Reserved, NOT implemented in ABI 1.x (always clear): */
#define CARE_FEAT_HEAP_BRK  (1u << 8)  /* brk / dynamic heap                 */
#define CARE_FEAT_ARGV      (1u << 9)  /* argc/argv                          */
#define CARE_FEAT_WINDOW    (1u << 10) /* compositor window surface          */
#define CARE_FEAT_INPUT_EVT (1u << 11) /* keyboard/mouse event queue         */
#define CARE_FEAT_NET       (1u << 12) /* sockets                            */
#define CARE_FEAT_AUDIO     (1u << 13) /* PCM output                         */

/* ---- open() flags -------------------------------------------------------- */
#define CARE_O_READ   0   /* existing file, read                              */
#define CARE_O_WRITE  1   /* append to an existing file                       */
#define CARE_O_CREATE 2   /* only valid combined with CARE_O_WRITE (3)        */

/* ---- Error numbers (returned negated) ------------------------------------ */
#define CARE_EPERM    1
#define CARE_ENOENT   2
#define CARE_EIO      5
#define CARE_EBADF    9
#define CARE_ENOMEM  12
#define CARE_EACCES  13
#define CARE_EFAULT  14
#define CARE_EISDIR  21
#define CARE_EINVAL  22
#define CARE_EMFILE  24
#define CARE_ENOSPC  28
#define CARE_ENOSYS  38

/* ---- Loader contract ------------------------------------------------------
 * ELF64 ET_EXEC, little endian, static, linked at 0x8000000000.
 * e_ident[8..11] = "CARE", e_ident[12] = ABI MAJOR. Process starts at _start
 * with RSP 16-byte aligned, no argv/envp; main()'s return value is the exit
 * status. Limits: 16 MiB image, 2 MiB stack, 32 descriptors, 256-byte paths. */
#define CAREOS_ELF_BASE   0x8000000000ULL
#define CAREOS_FD_MAX     32
#define CAREOS_PATH_MAX   256

#endif /* CAREOS_ABI_H */
