# Native applications and the CareOS SDK

CareOS can install and execute standalone programs built for its native ABI,
without a `.care` package. The SDK compiles C source into a separate ELF64 file.
Care Language controls installation and execution; the kernel provides the
loader, isolated process memory, system calls, and cleanup.

## Try it in CareOS

Build the current image with `make`, boot it, sign in, and enter this in Terminal:

```text
care /System/install-native.cl
```

This installs `hello` and `wc` into `/home/<username>/bin`, runs a compiled C
program, then feeds text from Care Language to the compiled word-count utility.
The output appears in Terminal. The number after each call is its result:
installation returns 0 and execution returns the program's exit status.
Running the installer again reports that the names already exist; the installed
programs can still run. Use `app_remove` before replacing an installed version.

The script uses these real Care Language builtins:

```text
print app_install("/System/apps/hello", "hello");
print app_run("hello");
print app_install("/System/apps/wc", "wc");
print app_run("wc", "one two\nthree\n");
// Prints: 2 lines, 3 words, 14 bytes
```

Equivalent Terminal commands:

```text
native install /System/apps/hello hello
native list
native run hello
native run /System/apps/wc /home/user/readme.txt
native remove hello
```

Replace the input path with an existing text file. `native run` accepts either
an installed name or a file path. Standard input is the supplied text/file;
without it, reads return end-of-file. `app_remove("hello")` removes a program
from Care Language. Errors have negative results and descriptive messages.

## Compile your own program

Run the SDK on the development host (Linux or WSL), using GCC, GNU binutils,
Make, and Python 3. Compilation is not yet hosted inside CareOS.

```c
#include "care.h"

int main(void) {
    care_puts("My own native app!\n");
    return 0;
}
```

Save it as `sdk/examples/myapp.c`, then from the repository root:

```sh
make -C sdk APP=myapp
python3 tools/stage-native.py sdk/build/myapp.elf
make careos.iso
```

After booting the resulting ISO:

```text
native install /System/apps/myapp myapp
native run myapp
```

For a source file elsewhere, pass an absolute `SOURCE=/path/to/program.c` to
the SDK Makefile. Applications are GRUB modules on the ISO; replacing one only
requires repacking the ISO, not linking its code into the kernel. The kernel
imports them as `/System/apps/<name>` before physical-page allocation starts.
Booting a new image is necessary to load newly staged files.

The same installer can consume an executable already present elsewhere in the
CareOS filesystem. A browser download alone does not make a foreign binary
compatible, and this feature does not add a network app store.

## ABI v1

- Statically linked x86-64 ELF `ET_EXEC`, little endian; no dynamic linker.
- Code starts at `0x8000000000`. The supplied linker script aligns segments to
  separate pages. Startup calls `int main(void)` and forwards its return value.
- The SDK stamps `CARE` and ABI version 1 into ELF identification padding.
  This identifies the required interface; it is not a signature or a translator.
- `int 0x80`: number in RAX; arguments in RBX, RCX, RDX, RSI, RDI; signed result
  in RAX. This deliberately differs from the Linux ABI.
- Calls: exit (1), read (2), write (3), open (4), close (5), sleep milliseconds
  (6), process ID (7), clock milliseconds (9), yield (10); ABI 1.1 adds
  abi_version (11), abi_features (12), gethome (13). The numbers are frozen:
  see `sdk/docs/abi.md` and `sdk/include/careos_abi.h`. `make sdk-test` builds
  the examples against the SDK alone; `sdk/bin/care-cc` builds outside the tree.
- `care_open(path, CARE_READ)` reads an existing file. `CARE_WRITE` appends to
  an existing file; `CARE_WRITE | CARE_CREATE` also creates a missing file.
  Paths are absolute. Each process has separate descriptors. Closing/reopening
  a read descriptor resets its offset.
- File reads allow the native app's home (`/home/<username>`) and `/System`;
  writes stay inside that home. This includes `/home/root` for native root apps,
  because `/home` is the kernel's persistent filesystem subtree.
- `care_alloc` provides a 64 KiB, 16-byte-aligned arena in the process's private
  BSS. `care_alloc_reset` releases all arena allocations together. There is no
  individual free or dynamic heap-growth syscall yet.

## Current limits

This is the first console-app SDK, with `hello` and a small word-count example.
Porting another C program means adapting its platform calls to these interfaces;
there is no full libc, POSIX environment, GUI SDK, argv, networking, or audio API
for external programs yet. Existing Windows/Linux executables, Spotify, Firefox,
and Chromium are not supported by this implementation. Care Language remains
interpreted; it orchestrates the compiled programs.

Execution is synchronous: the calling terminal waits for completion, up to five
seconds. Only one native runner is active at a time. Exit 124 means timeout;
128 plus the CPU exception number means the process crashed. User faults stop
that process, and its address space, descriptors, and kernel stack are reclaimed.
These protections are tested, but this hobby kernel is not a hardened sandbox
for untrusted software.

The terminal/native-call output buffer is 4 KiB; a full buffer causes partial
writes or `-28` (no space). Care Language's existing outer output buffer and
63-character strings also bound script input/output. Input is text, not an
interactive keyboard session. ELF files and mapped segments are limited to
16 MiB, plus the private 2 MiB stack.

Installed programs survive reboot when `/home` is backed by the ext2 data disk.
The older fallback home store has a small total capacity and a 64 KiB per-file
limit, so use ext2 for durable applications. A session without storage keeps
installations in memory only. The integration tests use a fresh disposable disk
and never modify `careos.img`.

## Verification

```sh
python3 tests/run_native.py
```

This runs ASan/UBSan ELF validation tests, builds independent programs, boots a
separate QEMU ISO, verifies output, input, file operations, pointer checks,
Care Language installation, 48 repeated launches, crash containment, timeout,
uninstallation, and boots again to verify an installed ELF survives reboot.
Logs are written to `build/native-smoke/`. The kernel test entry point activates
only with the explicit `native-selftest` boot argument.
