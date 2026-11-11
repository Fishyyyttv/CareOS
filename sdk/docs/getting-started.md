# Getting started with the Care SDK

Requirements on the development host (Linux/WSL): `gcc`, GNU binutils
(`ld`, `ar`), POSIX `sh`, optionally `make`. No kernel source tree needed.

## 1. Build a program with `care-cc`

```sh
export CARE_SDK=/path/to/sdk          # optional; defaults to the script's parent
$CARE_SDK/bin/care-cc -o hello.elf $CARE_SDK/examples/hello.c
$CARE_SDK/bin/care-cc -o app.elf main.c util.c -DDEBUG=1 -I./inc
```

`care-cc` builds and caches `libcare.a` (in `$CARE_BUILD`, default
`$CARE_SDK/build/sdk`), compiles with the freestanding flags the kernel
requires, links `crt0.o` + your objects + `libcare.a` with `app.ld`, and stamps
the ELF as ABI 1 so the loader accepts it. `--print-abi` prints the SDK's ABI.

## 2. Or use the Makefile template

```make
SDK  ?= /path/to/sdk
APP  := myapp
SRCS := main.c
include $(SDK)/mk/care.mk
```

`make` produces `build/myapp.elf`. `sdk/template/` is a ready-to-copy project.

## 3. Get it onto CareOS

Native programs are GRUB modules in the ISO (see `docs/native-apps.md`):

```sh
python3 tools/stage-native.py build/myapp.elf   # run in the CareOS tree
make careos.iso
```

then in the Terminal: `native install /System/apps/myapp myapp` and
`native run myapp`. Care Language can drive it with `app_install` / `app_run`.
The existing in-tree flow `make -C sdk APP=name` is unchanged.

## 4. Test the SDK

```sh
make sdk-test            # from the CareOS root, or: make -C sdk sdk-test
```

Copies only `sdk/` to a scratch directory, builds all examples and the
template, and checks the ELFs. Set `SDK_TEST_DIR` to choose the scratch dir.

## Examples

| File | Shows |
|------|-------|
| `examples/hello.c` | stdout, pid, ABI version/features, arena allocator |
| `examples/wc.c` | reading stdin until EOF |
| `examples/fileio.c` | home path, write/read files, errno names, `care_require` |
| `examples/window.c` | software canvas + text; window front-end with PPM fallback |
