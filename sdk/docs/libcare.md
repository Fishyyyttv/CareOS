# libcare reference

Header `care.h` (includes `careos_abi.h`); graphics in `care_gfx.h`. There is
no libc: no `malloc`, `printf`, `errno`, argv, or dynamic heap in ABI 1.x.

**Syscall wrappers** (inline): `care_read/write/open/close/sleep/pid/time/yield/exit`,
`care_call`, `care_syscall5`. Errors are `-errno` values (`CARE_ENOENT` ...).

**ABI**: `care_abi_version()`, `care_abi_features()`, `care_has_features(mask)`,
`care_require(mask, name)`, `care_home(buf, size)`.

**Text**: `care_puts`, `care_print_int`, `care_print_hex`, `care_printf`
(`%s %d %u %x %c %%`, `l` modifier, 511 bytes per call, no width/precision),
`care_strerror`. **Strings/memory**: `care_strlen/strcmp/strcpy/memcpy/memset/memcmp`
(plus plain `memcpy/memmove/memset/memcmp` the compiler may call).

**Files**: `care_read_file`, `care_write_file` (appends; creates), `care_home_path`.
Writes only succeed inside the account home.

**Memory**: `care_alloc` (64 KiB bump arena, 16-byte aligned), `care_alloc_reset`.
Use large static arrays in `.bss` for anything bigger.

**Graphics** (`care_gfx.h`): `care_canvas_*` software drawing (rect, line, 5x7
text, clear, pixel), `care_canvas_save_ppm`, and the `care_window_*` front-end,
which returns `-CARE_ENOSYS` until a kernel advertises `CARE_FEAT_WINDOW`.

## Extending

Add syscalls to `careos_abi.h` with a new number and feature bit, bump MINOR,
implement in `kernel/syscall.c`, and add a wrapper to libcare that falls back
cleanly when the kernel returns `-EINVAL`. Never renumber.
