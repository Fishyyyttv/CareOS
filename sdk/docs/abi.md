# CareOS native ABI 1.x (frozen)

Normative source: `sdk/include/careos_abi.h` (shared by the kernel and SDK).
Current version: **1.1** (`CAREOS_ABI_VERSION == 0x00010001`).

## Calling convention

`int $0x80`. Syscall number in RAX; arguments in RBX, RCX, RDX, RSI, RDI;
result in RAX. Negative results are `-errno`. This is deliberately not the
Linux ABI.

## Syscall table (numbers never change)

| # | Name | Arguments | Result | Since |
|---|------|-----------|--------|-------|
| 0 | reserved | | always `-EINVAL` | 1.0 |
| 1 | `SYS_EXIT` | status | does not return | 1.0 |
| 2 | `SYS_READ` | fd, buf, count | bytes read, 0 at EOF | 1.0 |
| 3 | `SYS_WRITE` | fd, buf, count | bytes written | 1.0 |
| 4 | `SYS_OPEN` | path, flags | fd | 1.0 |
| 5 | `SYS_CLOSE` | fd | 0 | 1.0 |
| 6 | `SYS_SLEEP` | milliseconds | 0 | 1.0 |
| 7 | `SYS_GETPID` | | pid | 1.0 |
| 8 | `SYS_BRK` | | `-ENOSYS` (reserved) | 1.0 |
| 9 | `SYS_GETTIME` | | uptime in ms (32-bit) | 1.0 |
| 10 | `SYS_YIELD` | | 0 | 1.0 |
| 11 | `SYS_ABI_VERSION` | | `(major<<16) or minor` | 1.1 |
| 12 | `SYS_ABI_FEATURES` | requested mask | supported bits | 1.1 |
| 13 | `SYS_GETHOME` | buf, size | length of home path (NUL-terminated copy) | 1.1 |

Unassigned numbers (14 and up) return `-EINVAL`. That is how a program detects
a kernel older than a call it wants: the SDK's `care_abi_version()` treats
`-EINVAL` from call 11 as "ABI 1.0".

Semantics inherited from 1.0: `open` flags are `CARE_O_READ` (0),
`CARE_O_WRITE` (1, append to an existing file) and `CARE_O_WRITE|CARE_O_CREATE`
(3). Paths are absolute, at most 255 characters. Reads may touch the user's
home and `/System`; writes stay inside the home. User pointers are validated
against the process page tables (`-EFAULT`). Descriptors 0-2 are stdio (stdin
is the text supplied by the launcher); at most 32 descriptors. The output
buffer is 4 KiB (`-ENOSPC` when full).

## Versioning rules

* **MINOR** is bumped when syscalls or feature bits are *added*. Existing
  numbers, argument order, flag values and error codes are never changed or
  reused. Old binaries run unmodified on newer minor kernels.
* **MAJOR** is bumped only for an incompatible change. The ELF identification
  bytes `e_ident[8..11] = "CARE"`, `e_ident[12] = MAJOR` let the loader refuse
  a binary built for a major it does not implement.
* Programs should not compare version numbers to decide behaviour. Ask for
  features (below).

## Feature negotiation

`SYS_ABI_FEATURES(0)` returns every supported `CARE_FEAT_*` bit.
`SYS_ABI_FEATURES(mask)` returns `mask & supported`. In 1.x everything
supported is always active, so the call is a pure query; it is also the
reserved point where future opt-in features will be enabled, so programs
should pass the mask they need and check the result.

Supported in 1.1: `STDIO FILES CLOCK SCHED ABI_QUERY HOME`.
Reserved but **not implemented** (bit always clear): `HEAP_BRK ARGV WINDOW
INPUT_EVT NET AUDIO`. `care_require(mask, name)` prints a diagnostic and exits
with status 78 when a needed feature is missing.

## Loader contract

Static x86-64 ELF64 `ET_EXEC`, little endian, no interpreter, linked at
`0x8000000000` (use `sdk/app.ld`). Entry `_start` (from `crt0.S`) runs with a
16-byte-aligned stack, no argv/envp, calls `main`, and exits with its return
value. Image and mapped segments <= 16 MiB, 2 MiB stack. A fault terminates
only that process (exit status `128 + exception`); timeout is exit 124.

Note: the kernel loader currently checks only the `CARE` tag and the first
version byte; it does not yet reject a different major. The rule above is the
contract for when a major 2 appears.

## Compatibility tests

`make sdk-test` verifies the header constants and that every example links
with no undefined symbols at the right base address. Static assertions in
`care.h` fail the build if a frozen syscall number is edited. The in-kernel
suite (`python3 tests/run_native.py`, `tests/native/check.c`) exercises calls
11-13 and the unassigned-number error path under QEMU.
