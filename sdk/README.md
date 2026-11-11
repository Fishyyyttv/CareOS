# Care SDK

Build CareOS user-mode executables outside the kernel tree.

    sdk/bin/care-cc -o hello.elf sdk/examples/hello.c
    make sdk-test

Layout: `include/` public headers (`careos_abi.h` is the frozen ABI),
`care.c` + `care_gfx.c` -> `libcare.a`, `crt0.S`, `app.ld`, `bin/care-cc`,
`mk/care.mk`, `template/`, `examples/`, `tests/`, `docs/` (start with
`docs/getting-started.md`, then `docs/abi.md`).
