# CareOS

**A custom x86-64 operating system with its own kernel, graphical desktop, applications, networking stack, web renderer, scripting language, and native application SDK.**

CareOS is an experimental operating system written primarily in freestanding C and x86 assembly. GRUB loads its kernel directly; the custom-kernel build does not run on Linux. The same source tree contains an independent Arch Linux desktop profile, described separately below.

The system includes a software-rendered desktop, 18 built-in graphical applications, preemptive tasks, isolated ring-3 executables, persistent accounts and home directories, an IPv4 network stack, an experimental TLS 1.3 client, the **Weave** HTML/CSS renderer, **Care Language**, and **CarePackage** bundles. Its interface combines a searchable launcher, glass panels, an animated dock, four workspaces, desktop widgets, and a full login/onboarding flow.

This README describes the **current source in this checkout**, including the v10 desktop work integrated into the v9 codebase and the native C SDK. Version strings still commonly say `CareOS v9` or `9.0.0`; “v10” in comments usually identifies a design phase. Features marked experimental or incomplete have code, but should not be read as production guarantees. Design documents, old backups, and separate worktrees are not evidence that a feature is in this build.

## Contents

- [Feature overview](#feature-overview)
- [Build and run](#build-and-run)
- [First boot and everyday use](#first-boot-and-everyday-use)
- [Core architecture](#core-architecture)
- [Boot sequence](#boot-sequence)
- [Memory and address spaces](#memory-and-address-spaces)
- [Tasks, interrupts, and system calls](#tasks-interrupts-and-system-calls)
- [Drivers and hardware support](#drivers-and-hardware-support)
- [Filesystems and persistence](#filesystems-and-persistence)
- [Accounts and sessions](#accounts-and-sessions)
- [Graphics and desktop](#graphics-and-desktop)
- [Application catalog](#application-catalog)
- [Browser and Weave engine](#browser-and-weave-engine)
- [Networking and cryptography](#networking-and-cryptography)
- [Terminal and shell reference](#terminal-and-shell-reference)
- [Care Language](#care-language)
- [Native applications and SDK](#native-applications-and-sdk)
- [Packages and application registry](#packages-and-application-registry)
- [Assets, fonts, and themes](#assets-fonts-and-themes)
- [Testing, debugging, and performance](#testing-debugging-and-performance)
- [Source map](#source-map)
- [Separate Arch Linux profile](#separate-arch-linux-profile)
- [Current limits and unfinished work](#current-limits-and-unfinished-work)
- [Troubleshooting](#troubleshooting)
- [Extending CareOS](#extending-careos)
- [Documentation and licensing](#documentation-and-licensing)

## Feature overview

| Area | What the current custom OS includes |
| --- | --- |
| Boot | GRUB Multiboot2 entry, 32-bit to 64-bit transition, framebuffer discovery, staged serial diagnostics, separate native-app boot modules |
| Kernel | GDT/IDT, exception handlers, legacy PIC interrupts, PIT timer, TSS, preemptive round-robin scheduling, kernel tasks and user processes |
| Memory | A 192 MiB kernel heap, 4 KiB physical frames, firmware memory-map filtering, four-level paging, private user address spaces, page-table-based syscall pointer validation |
| Hardware | PS/2 keyboard and mouse, VGA text console, COM1 serial, CMOS RTC, PCI enumeration, Bochs/QEMU graphics modes, ATA/IDE PIO, Intel e1000 Ethernet, PC speaker |
| Storage | In-memory VFS, ext2-backed `/home`, small legacy home-store fallback, separate disk-tail settings and account databases |
| Desktop | Window focus and z-order, move/resize/minimize/maximize, snapping, four workspaces, search launcher, dock, menu bar, desktop shortcuts and widgets |
| Visual system | Dark/light/automatic themes, accent colors, procedural and image wallpapers, role-based typography, glass blur, shadows, animations, notifications and software brightness |
| Sessions | Login, sign-up, guest flow, password replacement, lock screen, logout/switch user, first-run onboarding, profile avatars, preferences, power menu |
| Productivity | Terminal, Files, Editor, Notes, Calculator, Clock, Paint |
| System apps | Settings, Monitor, Users, Packages, About, Help, NetMon |
| Internet | Browser with tabs/bookmarks/history controls, native HTML/CSS layout, HTTP and experimental HTTPS, DNS and an IPv4 stack |
| Games | Generated Maze, a Wolfenstein-style raycasting demo, integrated doomgeneric DOOM port |
| Scripting | Interpreted `.cl` programs, variables, arithmetic, strings, conditions, loops, functions, desktop/system builtins, login startup scripts |
| External programs | Host-built, ABI-stamped ELF64 console programs; installation into a user's home; bounded ring-3 execution; small C SDK |
| Packaging | Text `.care` bundles, binary payloads through base64, local install/remove, manifests, application registry and launcher integration |
| Development | GNU Make build, QEMU targets, GDB target, ASan/UBSan host tests, native-app integration tests, boot/performance scripts, asset generators, host web renderer |

The desktop apps are compiled into the kernel and execute with kernel privileges. Native SDK applications use a separate ring-3 execution path. This distinction matters when discussing process isolation: closing a faulty native executable can be contained; a bug in a built-in app can still affect the whole OS.

## Build and run

### Build environment

Run the Makefile from this directory, `CareOS_v9/`. If you opened the surrounding `CareOS_v9_full/` workspace, enter `CareOS_v9` first.

The build uses a Unix shell and Unix command-line tools. **Linux or WSL is the straightforward environment.** PowerShell alone cannot execute the recipes as written. A native Windows GCC that emits PE/COFF is not a replacement for the ELF-oriented compiler/linker expected here.

| Tool/input | Purpose |
| --- | --- |
| GNU Make | Build orchestration and dependency tracking |
| GCC with x86-64 ELF support | Freestanding kernel, applications, web engine and SDK C compilation |
| GNU binutils: `ld`, `objcopy` | ELF linking, embedding assets, stripping the ISO's kernel copy |
| NASM | Boot code and ring-3 assembly fixtures |
| GRUB utilities: `grub-mkrescue` or `grub2-mkrescue` | Bootable custom-kernel ISO |
| `xorriso`, appropriate GRUB platform files, and supporting image tools | ISO creation |
| Python 3 | SDK ABI stamping and native-module staging, both used by the normal ISO build |
| Standard shell tools, including `find`, `dd`, `cmp`, `du`, and `grep` | Makefile recipes |
| QEMU `qemu-system-x86_64` | Running the VM |
| `mkfs.ext2` from e2fsprogs | Optional ext2 disk formatting |
| GDB | Optional kernel debugging |
| `doomgeneric/doomgeneric/` source and a valid `DOOM1.WAD` | Required by the current link inputs |
| `fonts/*.ttf` and generated GUI font sources | Embedded browser fonts and desktop typography |
| `assets/careos-icons.cra` | Baked graphics archive; the build can create an empty fallback if absent |

`setup.sh` is an older convenience installer/build/launch script. Its package-manager branches can help identify dependencies, but use the current Makefile and the list above as the build reference: newer Python staging and ext2 workflows are not fully represented by the older script.

**Checkout completeness:** `.gitignore` excludes `doomgeneric/`, `DOOM1.WAD`, ISO files, disk images, and generated native modules. The supplied full workspace contains more than a bare source checkout necessarily will. Verify the DOOM source and data exist before attempting the default build; there is no normal “disable DOOM” Makefile switch. Preserve the local CareOS adaptations in the supplied DOOM source when moving the project.

### Basic workflow

```sh
# From the outer CareOS_v9_full directory:
cd CareOS_v9

# Build the kernel, SDK examples, disk image, and bootable ISO.
make -j4

# Boot with the default QEMU configuration.
make run
```

The default build creates a **4,096 MiB raw IDE disk**, `careos.img`, when it does not already exist. Initial creation uses `dd`, so allow disk space and time for the file. It also creates `careos.iso`.

The default disk is blank. CareOS can use its small reserved-tail home store, but **ext2 is the useful configuration for larger files and durable native executables**. On a new disposable image, format it before putting data into it:

```sh
# Destructive: recreates the selected disk image and erases its contents.
make format-disk
make run
```

Do not format an image while a VM is using it. Copy `careos.img` before resetting it if it contains accounts or files you want to keep.

### Build outputs

| Output | Meaning |
| --- | --- |
| `kernel/kernel.elf` | Full kernel ELF with debugging information |
| `iso/boot/kernel.elf` | Stripped kernel copied into the ISO tree |
| `careos.iso` | Bootable GRUB image |
| `careos.img` | Writable raw data disk; separate from the ISO |
| `sdk/build/hello.elf`, `sdk/build/wc.elf` | Independent ABI v1 example programs |
| `iso/boot/native/*.elf` | Native programs staged as GRUB modules |
| `iso/boot/native.cfg` | Generated `module2` entries |
| `build/host/` | Host test executables |
| `build/native-smoke/` | Native integration-test artifacts and logs |

Ordinary rebuilds preserve `careos.img`. Replacing the ISO does not itself replace the data disk.

### Make targets

| Command | Behavior |
| --- | --- |
| `make` | Build the default disk and ISO |
| `make careos.iso` | Build/repack the ISO, including native example staging |
| `make kernel/kernel.elf` | Build the kernel ELF |
| `make native-apps` | Build and stage `hello` and `wc` |
| `make run` | QEMU using the configurable default acceleration and display |
| `make run-1080p` or `make run-fullscreen` | Start the same VM fullscreen; mode selection still comes from GRUB/BGA |
| `make run-kvm` | KVM acceleration and host CPU on a suitable Linux host |
| `make run-whpx` | WHPX acceleration on a suitably configured Windows QEMU host |
| `make run-nowindow` | 1 GiB, headless/serial-oriented QEMU configuration |
| `make debug` | Start QEMU paused with a GDB server on port 1234, connect GDB, break at `kernel_main` |
| `make format-disk` | Recreate and format the data disk as ext2, preserving the reserved tail in the layout |
| `make reset-disk` | Alias for the destructive ext2 formatting target |
| `make clean` | Remove main kernel/ISO build products; keep the data disk |
| `make clean-all` | Clean and reset the disk; this erases persistent data |
| `make test-elfs` | Build the ring-3 assembly test executables |
| `make host-test` | Compile and run the registered host unit tests |
| `make icons ...` | Bake the icon/wallpaper archive |
| `make help` | Print the shorter built-in target reference |

### QEMU configuration

The regular run target requests:

- 4 GiB RAM, four virtual CPUs, and `-cpu max`.
- `-vga std` and a PC machine with USB disabled.
- An IDE disk at index 0.
- User-mode networking with an e1000 NIC.
- Serial output in the launching terminal.
- SDL display and multi-threaded TCG by default.

```sh
make run QEMU_DISPLAY=gtk
make run QEMU_ACCEL=tcg,thread=multi
make run-kvm
```

The VM's four-vCPU configuration does **not** mean CareOS implements SMP scheduling. The current kernel is organized around a single active CPU, legacy PIC interrupts, and interrupt-masked shared state. More assigned vCPUs should not be interpreted as application parallelism inside the guest.

With the SDL configuration, click the VM to capture the relative PS/2 mouse, use **Ctrl+Alt+G** to release capture, and **Ctrl+Alt+F** to toggle fullscreen. Host shortcuts can vary with the selected QEMU display backend. A USB tablet is not supported by the custom kernel.

### Build switches

| Variable | Default | Effect when set to `1` |
| --- | --- | --- |
| `SMOKE` | `0` | Enable the embedded ring-3 exit/address-space smoke tests at boot |
| `QA_AUTOLOGIN` | `0` | Bypass the ordinary login gate for headless QA |
| `PERF_BENCH` | `0` | Start the compositor benchmark automatically after desktop startup |
| `QA_LAYOUT` | `0` | Cycle apps at their minimum sizes for layout inspection |

```sh
make SMOKE=1 careos.iso
make QA_AUTOLOGIN=1 PERF_BENCH=1 careos.iso

# Rebuild the ordinary configuration after a QA image.
make careos.iso
```

`.build-defs` tracks these options for the objects that consume them. `QA_AUTOLOGIN` is explicitly a testing mode. The native integration suite uses a separate `native-selftest` kernel boot argument rather than running on every normal boot.

## First boot and everyday use

1. GRUB requests a 1920×1080 framebuffer and starts the kernel.
2. The kernel initializes hardware, storage, accounts, networking, and graphics.
3. A graphical startup screen performs the remaining desktop preparation.
4. Sign in, create an account, or use the guest flow offered by the session UI.
5. Complete first-run onboarding, then open applications from the launcher or dock.

Fresh account storage seeds these bootstrap credentials:

| Account | Initial password | Role |
| --- | --- | --- |
| `user` | `CareOS123` | Standard account |
| `root` | `root` | Administrator |

Both seeded accounts are marked for password replacement. The login flow requires a new password meeting the policy before normal use. Existing disk images keep their saved credentials, so these values are not a reset mechanism.

Useful first actions:

- Tap **Super/Windows** and search for Terminal, Files, Browser, or Settings.
- Open **Files** to inspect your home directory and its persistent files.
- Open **Notes** to create Markdown notes under `/home/<username>/Notes`.
- In **Editor**, open `/System/samples/hello.cl` and run it.
- In **Terminal**, run `care /System/install-native.cl` to install and demonstrate the SDK programs.
- Open **Settings** for appearance, display, account, network, time, sound and storage controls.
- Run `res`, `free`, `ps`, or `dmesg` to inspect the running system.

### Desktop shortcuts

| Shortcut/action | Result |
| --- | --- |
| Tap Super/Windows | Open or dismiss the launcher |
| Super+L | Lock the current session |
| Alt+Tab | Cycle window focus |
| Ctrl+1 through Ctrl+4 | Switch desktop workspace |
| Ctrl+Alt+A / H | Snap the focused window left |
| Ctrl+Alt+D / L | Snap right |
| Ctrl+Alt+W / K | Snap top |
| Ctrl+Alt+S / J | Snap bottom |
| Ctrl+Alt+M / F | Snap to full available area |
| Ctrl+Alt+P | Toggle the performance overlay |
| Drag title bar / resize edge | Move / resize a window |
| Hover maximize control | Reveal snap-layout choices |
| Window controls | Close, minimize, maximize/restore |
| Mouse wheel | Scroll the relevant window content |

The Help app advertises Alt+F4, but the current GUI close-key branch actually checks **Alt+Escape**, with a comment about F4 translation. Use the visible close control when keyboard mapping is uncertain; the README does not assume a complete F4 mapping.

Clipboard, save, find, and tab shortcuts are handled by individual apps. They are not a universal POSIX terminal or desktop automation interface.

## Core architecture

CareOS uses a **monolithic kernel with kernel-resident desktop applications**, plus a separate, limited native user-process ABI.

```text
GRUB / Multiboot2
    |
    +-- kernel ELF ---------------- boot.asm -> kernel_main()
    +-- native ELF modules -------- imported into /System/apps
                                      |
                    +-----------------+------------------+
                    |                 |                  |
              Core kernel         Device drivers     Storage/services
              GDT / IDT / TSS      PS/2, PIT, RTC      VFS + ext2
              heap / paging       PCI, ATA, e1000    accounts/settings
              scheduler           VGA/BGA, speaker   appdb/carepkg
                    |                 |                  |
                    +-----------------+------------------+
                                      |
                         Software graphics / GUI loop
                         window manager / launcher / dock
                                      |
              +-----------------------+-------------------------+
              |                       |                         |
        Built-in C apps         Care interpreter          Native runner
        run in ring 0           scripts + builtins        loads ELF64
              |                       |                         |
        Browser -> Weave        startup scripts           ring-3 process
        Browser -> HTTP/TLS     .care app entries          int 0x80 -> kernel
```

The major interfaces are declared in `include/kernel.h` and `gui/gui.h`. Smaller headers isolate host-testable logic such as heap behavior, image parsing, layout arithmetic, account validation, HTTP parsing, and ELF validation.

### Execution paths

| Kind of code | Loading/execution | Isolation |
| --- | --- | --- |
| Kernel and drivers | Statically linked into `kernel.elf` | Kernel privilege |
| Built-in GUI apps | Window-manager dispatch to `app_*` functions | Kernel privilege and shared kernel memory |
| Background workers | `task_create`, scheduler-managed kernel tasks | Kernel privilege |
| Care scripts | In-kernel interpreter with bounded internal data structures | Same kernel environment; not a script sandbox |
| `.care` package entry | Registry resolves a VFS entry and invokes Care Language | Script path, not arbitrary binary execution |
| SDK executable | ELF validator/loader, private address space, ring-3 task | User page tables and bounded native syscall interface |

The runtime is freestanding. `include/libc/` and `kernel/libc_shim.c` supply the subset needed by linked code such as doomgeneric and the web engine. Having a familiar C function name or header does not imply a complete libc or POSIX operating system.

## Boot sequence

### Assembly entry

[`boot/boot.asm`](boot/boot.asm) contains the Multiboot2 header and bootstrap code:

1. Enter in 32-bit protected mode with GRUB's magic number and information pointer.
2. Set up a 2 MiB bootstrap/desktop stack, including room for bounded QuickJS calls.
3. Build temporary page tables that identity-map the first 4 GiB using 2 MiB pages.
4. Enable PAE, set `EFER.LME`, enable paging, and load a 64-bit GDT.
5. Far-jump to 64-bit code and call `kernel_main` with the boot information.

[`kernel.ld`](kernel.ld) links the image at physical address **1 MiB**, keeps the Multiboot2 header, page-aligns major sections, and exports `_kernel_end`. That symbol lets the frame allocator reserve the actual image footprint, including the static heap and embedded assets.

### Kernel stages

[`kernel/kernel.c`](kernel/kernel.c) reports five stages over serial:

| Stage | Work |
| --- | --- |
| 1: Hardware init | Initialize the heap, GDT, SSE support, VGA terminal, serial and IDT; verify Multiboot2 magic |
| 2: Core services | Start PIT and keyboard, create the VFS, import native modules, seed standard directories and samples, initialize paging, apply the firmware memory map, install syscalls |
| 3: Devices and persistence | Initialize RTC, PCI and ATA; attempt ext2; load settings and `/home`; expose embedded DOOM data; initialize users, application registry, packages, scheduler, optional tests, e1000 and networking |
| 4: Framebuffer detection | Parse framebuffer address, pitch, dimensions and RGB masks; try a Bochs/QEMU VBE fallback if necessary; map framebuffer memory |
| 5: GUI launch | Initialize graphics, resources, PS/2 mouse and window manager; initialize runtime display modes; enter the graphical session |

The native boot importer runs **before free physical pages are handed out**, so module bytes can be copied into VFS-owned memory before the allocator reuses their original locations.

If `gui_run()` ever returns, the kernel has a text-shell fallback. Missing framebuffer discovery is currently fatal; boot does not automatically become a full text-only operating mode when graphics are unavailable.

## Memory and address spaces

### Kernel heap

`kernel/memory.c` owns a statically allocated **192 MiB** arena in `.bss`. `kernel/heap.c` implements the allocator:

- First-fit free-list allocation.
- 16-byte allocation alignment.
- Splitting and coalescing blocks.
- Constant-time used/free/peak accounting.
- Interrupt masking around mutations, because other kernel tasks can allocate after preemption.
- Checks that reject pointers outside the arena and obvious invalid/double frees.

`pmm_init()` is historically named: it initializes this heap. Physical page management is implemented separately in `kernel/paging.c`. `KERNEL_HEAP_START` is a vestigial constant; the actual heap follows the linked `.bss` placement.

The heap is a fixed resource even if the VM has more RAM. Raising guest RAM does not automatically enlarge `kmalloc` capacity.

### Physical pages

The physical allocator tracks **4 KiB frames below 4 GiB** with a bitmap. It reserves at least 256 MiB and extends that reservation to cover `_kernel_end` when necessary.

`pmm_apply_map()` uses parsed Multiboot2 usable-memory ranges to withdraw frames that are not real RAM, including firmware/PCI holes, and reserves the boot-information block. If no usable map is available, a conservative fallback excludes the conventional 3–4 GiB PCI area. Supplying more than 4 GiB RAM does not expand the current bitmap.

### Virtual memory

The kernel uses x86-64 PML4 → PDPT → PD → PT translation. Kernel identity mappings are shared; a native process gets private page-table structures and physical pages for its user region.

| Address/setting | Purpose |
| --- | --- |
| PML4 slot 0 | Shared kernel identity-map region |
| PML4 slot 1 | Private user region |
| `0x8000000000` | `USER_CODE_BASE`, native program code/data base |
| Code base + 1 GiB | End of the permitted code/data address range |
| 512 × 4 KiB pages | Private 2 MiB user stack |

The code region's virtual allowance is larger than the loader's current **16 MiB ELF/segment budget**. Virtual range size is not a promise that an executable can map the entire region.

Syscall buffer validation walks page tables and checks presence, user accessibility, and write permission as appropriate. `copy_from_user` and `copy_to_user` use those checks rather than merely accepting addresses within a guessed numeric range.

There is no general virtual-memory API for applications: no public `mmap`, demand-paged file mappings, swap, or growable user heap in SDK v1. This is also not a documented W^X/NX hardening implementation.

## Tasks, interrupts, and system calls

### Interrupts and timing

- GDT entries provide kernel/user segments and a TSS descriptor.
- The IDT handles CPU exceptions, remapped PIC IRQs, and the user-callable `int 0x80` gate.
- The PIT runs at **1,000 Hz**, providing millisecond tick accounting.
- IRQ0 advances time and drives scheduler decisions.
- Keyboard and mouse use the legacy PS/2 interrupt paths.
- User-mode faults are routed to process termination; kernel faults remain system-level failures.

### Scheduler

`kernel/scheduler.c` implements preemptive round-robin scheduling with up to **32 task slots**. Tasks have ready/running/blocked/dead states, a saved stack, a CR3 value, tick accounting, and a name.

The default time slice is **50 ms**. Latency-sensitive workers choose shorter slices: the browser fetch worker requests 5 ms and the DOOM task requests 10 ms. Tasks can yield, block, wake, exit, or be killed. Blocking workers avoid spinning when there is no work.

Context switching preserves floating-point/SSE state with `fxsave`/`fxrstor`. Most kernel, driver and GUI objects compile without SSE; the application and web-engine objects use floating-point-enabled flags. The TSS kernel stack is updated for user-to-kernel transitions.

The implementation assumes one active guest CPU. Interrupt masking is a uniprocessor synchronization mechanism here, not a complete multiprocessor locking strategy.

### Native syscall ABI

SDK programs execute `int 0x80`, put the syscall number in **RAX**, and receive a signed result in RAX. The dispatcher convention uses RBX, RCX, RDX, RSI and RDI for arguments; SDK v1 wrappers use the first three as needed.

| Number | SDK operation | Behavior |
| ---: | --- | --- |
| 1 | `care_exit(code)` | Exit with a status |
| 2 | `care_read(fd, buffer, size)` | Read supplied standard input or a permitted VFS file |
| 3 | `care_write(fd, buffer, size)` | Write captured output or append to a permitted VFS file |
| 4 | `care_open(path, flags)` | Open/create according to native path policy |
| 5 | `care_close(fd)` | Release a descriptor |
| 6 | `care_sleep(ms)` | Sleep for a millisecond interval |
| 7 | `care_pid()` | Return process ID |
| 8 | Reserved `brk` dispatcher entry | Returns `-38` (`ENOSYS`); no usable heap-growth API |
| 9 | `care_time()` | Return monotonic milliseconds |
| 10 | `care_yield()` | Yield execution |

Descriptors are per process, with **32 slots**, including standard input/output/error. The SDK is deliberately different from the Linux syscall ABI; copying a Linux executable into CareOS does not make it runnable.

### Pipes and signals

`kernel/pipe.c` contains an eight-entry pool of simple **4 KiB buffered sequential pipes**. These are internal buffers, not a complete asynchronous Unix pipe/descriptor implementation. The kernel also exposes limited interrupt/kill signal hooks. Neither surface should be mistaken for POSIX job control, `fork`, or a full process shell.

## Drivers and hardware support

This table covers the custom kernel's actual driver implementations. Hardware package names in the Arch profile are separate.

| Driver | Source | Implementation and limits |
| --- | --- | --- |
| VGA text/serial | `drivers/vga.c` | 80×25 VGA text output, terminal helpers, formatted logging, COM1 serial output and log-tail support |
| PIT | `drivers/timer.c` | Legacy programmable interval timer, millisecond ticks and waits |
| PS/2 keyboard | `drivers/keyboard.c` | Scan-code processing, character queue, navigation sequences, modifier tracking and Super tap detection |
| PS/2 mouse | `gui/mouse.c` | Relative mouse packets, buttons, wheel support, sensitivity and software cursor integration |
| CMOS RTC | `drivers/rtc.c` | Real-time clock/calendar reads; local-time presentation is layered above it |
| PCI | `drivers/pci.c` | Configuration-space access, bus scanning, device/class lookup, BAR and IRQ information, device listing |
| BGA/VESA | `drivers/vesa.c` | Bochs Graphics Adapter registers at `0x01CE/0x01CF`, runtime mode changes, software framebuffer rendering |
| ATA/IDE | `drivers/storage/ata.c` | Primary-master IDENTIFY, LBA28 PIO sector reads/writes, cache flush, small sector cache |
| Intel e1000 | `drivers/net/e1000.c` | PCI discovery, MMIO registers, bus mastering, transmit/receive descriptor rings, polling receive path and link/MAC information |
| PC speaker | `drivers/speaker.c` | PIT channel 2 tones, timed beeps, startup/error melodies and mute |
| PIC/CPU tables | `kernel/gdt_idt.c`, `boot/boot.asm` | Legacy interrupt controller and processor exception/entry support |
| Power | `kernel/power.c` | Emulator shutdown ports; 8042 reset for reboot; halt fallback |

### Graphics modes

The runtime BGA mode table contains:

```text
800×600      1024×768      1280×720      1280×1024
1366×768     1600×900      1920×1080     2560×1440
```

GRUB initially requests 1920×1080. The framebuffer presentation layer accounts for row pitch, 24/32-bit output, and RGB mask positions. The software backbuffer remains 32-bit.

BGA mode switching requires a compatible virtual graphics adapter. A framebuffer handed over by GRUB is not evidence of native accelerated graphics support for that GPU.

### ATA details

The current storage driver targets the legacy primary IDE master. It reads IDENTIFY information for model/capacity, transfers 512-byte sectors with PIO, splits larger operations into bounded requests, and offers an eight-entry sector cache. SATA hardware in AHCI mode and ATAPI devices are not handled by this driver.

### e1000 details

The recognized Intel device IDs include `100E`, `100F`, `1004`, `10D3`, `1015`, and `1016`. The code allocates **16 transmit descriptors** and **64 receive descriptors**, processes received Ethernet frames through `net_handle_frame`, and tracks byte counters used by NetMon.

QEMU's `-device e1000` is the baseline configuration. Recognizing a PCI ID is not a certification that every physical card or VM model works identically.

### Hardware not implemented in the custom kernel

There is no USB host/device stack, USB keyboard/tablet support, Wi-Fi radio driver, Bluetooth stack, AHCI/NVMe driver, GPU acceleration stack, general PCM audio driver/mixer, or full ACPI table/power-management implementation. The PC speaker provides tones; it is not an audio playback subsystem.

## Filesystems and persistence

### Virtual filesystem

`kernel/vfs.c` implements an in-memory directory/file tree, backed where appropriate by ext2. Nodes hold names, type, parent/children, ownership/permission metadata, file size, data ownership, and optional ext2 inode information.

File contents are allocated on demand. A file can own its heap data or borrow an embedded blob, such as the DOOM WAD. The distinction prevents freeing memory that belongs to the kernel image.

The node pool is **128 total slots**, configured as 64 file slots plus 64 directory slots but allocated from one combined pool. System directories and seeded content share this pool with user-visible files. The runtime file-content limit is **16 MiB per file**. These limits can be reached long before a 4 GiB disk is full.

Available operations include lookup, path resolution, file/directory creation, read/write, deletion, copy, and rename helpers. The generic VFS does not enforce a complete Unix access-control model simply because nodes contain permission bits; the native syscall path applies additional home-directory restrictions.

### Important paths

Paths are case-sensitive: **`/System` and `/system` are different directories.**

| Path | Role | Persistence expectations |
| --- | --- | --- |
| `/home/<username>/` | Personal files and folders | ext2 when mounted; otherwise small fallback or memory-only |
| `/home/<username>/Notes/` | Notes app's Markdown files | Follows home storage |
| `/home/<username>/bin/` | Installed SDK executables | Use ext2 for useful capacity and durable installs |
| `/home/<username>/.bookmarks` | Browser bookmarks | Follows home storage |
| `/home/<username>/rc.care` | Per-login Care startup script | Follows home storage |
| `/home/<username>/.welcomed` | `sys_first_run()` marker | Follows home storage |
| `/home/user/DOOM1.WAD` | Embedded WAD exposed to doomgeneric | Borrowed in-memory overlay recreated at boot |
| `/System/version`, `/System/info` | Generated system information | Recreated at boot |
| `/System/samples/` | Built-in Care Language examples | Recreated at boot |
| `/System/apps/` | Imported native boot modules | Recreated from the ISO's modules |
| `/System/install-native.cl` | Native example installer/demo | Generated by native boot import |
| `/system/icons/`, `/system/wallpapers/` | Resource lookup namespace | Baked archive mounted at boot; entries need not be real VFS nodes |
| `/system/apps.db` | Application registry serialization | VFS representation; not automatically disk-backed |
| `/apps/<package>/` | Installed `.care` package contents | Current system tree is not generally persistent |
| `/var/pkg/installed.db` | CarePackage database | Serialized to VFS, but outside the persisted home subtree |
| `/etc/rc.care` | System startup script | Normally recreated with the in-memory system tree |
| `/proc/`, `/usr/bin/`, `/var/log/` | Seeded compatibility/demo content | Some entries are placeholders, not live services |

### ext2

`kernel/ext2.c` supports superblock/group/inode access, directory lookup/listing, file creation, directory creation, data reads/writes, and unlinking. Block mapping handles direct, single-indirect, double-indirect, and triple-indirect blocks, with sparse-hole reads.

The disk uses an **unpartitioned ext2 filesystem at the start of the image**. The Makefile formats it with 1 KiB blocks, 128-byte inodes, and `resize_inode` disabled, while leaving the final reserved sectors outside the filesystem.

At storage startup, CareOS finds or creates the ext2 `/home` directory, attaches it to the VFS `/home` node, and loads child metadata lazily. The disk is not mounted as a fully persistent root filesystem.

Current ext2 caveats are significant: unlink clears a directory entry without a complete inode/data-block reclamation path, and the VFS copy/rename helpers do not provide full persistent ext2 equivalents. Do not assume every operation has Unix filesystem semantics or that deleting a file returns its disk space. There is no journal.

### Reserved disk tail

The final **108 sectors**, each 512 bytes, are reserved outside ext2:

| Region | Sectors | Bytes | Use |
| --- | ---: | ---: | --- |
| Home fallback | 96 | 49,152 | Legacy serialized `/home` store |
| Settings | 4 | 2,048 | System settings blob |
| Users | 8 | 4,096 | Account/profile database |
| Total | 108 | 55,296 | Reserved space excluded by `make format-disk` |

`DISK_RESERVED_SECTORS` in the Makefile must match `CAREOS_DISK_RESERVED_SECTORS` in `include/kernel.h`. A mismatch risks overlap between ext2 and account/settings data.

The fallback home store has a small shared capacity and a 16-bit per-entry data length; it cannot hold useful collections of large ELF files. When neither ext2 nor the fallback store is available, home files remain in memory for that session.

## Accounts and sessions

### User database

The account system supports up to **16 records**, with UID/GID, login name, home, shell metadata, administrator status, password data, preferences, last-login information, display name, avatar color, and onboarding progress.

Passwords use **PBKDF2-HMAC-SHA256**, a 16-byte salt, a 32-byte result, and **4,096 iterations**. Older FNV-style records can be read and upgraded after successful login. The database has versioned migration code and a checksum; current records use version 7.

New passwords must contain at least eight characters, uppercase and lowercase letters, and a digit. Five failed attempts trigger a 30-second lockout. The account UI includes a strength meter and username validation; new UI usernames start with a lowercase letter, allow lowercase letters/digits/underscore/hyphen thereafter, and have a 24-character limit. `root` and `guest` are reserved in that creation flow.

This is a hobby account implementation, not a production authentication/security boundary. In particular, built-in applications and scripts run in the kernel, and stored Wi-Fi profile fields are not an encrypted secret vault.

### Session screens

The `gui/session/` modules implement:

- A graphical boot-progress screen and fast-boot option.
- Account selection and password login.
- Sign-up with display/profile controls.
- A guest entry path.
- Lock screen and current-user unlock.
- First-run onboarding with saved progress.
- Password replacement for seeded accounts.
- Logout, switch-user, restart and shutdown controls.
- Shared avatar, field, date/time and transition drawing.

Locking preserves the current windows. Logout/switch-user handling clears session-specific desktop state and applies the selected user's preferences. The code includes a Matrix-style idle screensaver and a separate auto-lock threshold; these are GUI-loop mechanisms rather than a general power-management daemon.

### Settings and preferences

System settings are stored separately from the user database. The versioned settings format covers theme, mouse sensitivity, boot mode, clock presentation, wallpaper, display resolution, font choice, accent, Wi-Fi profile, glass opacity/reduced transparency, dock fields, software brightness, DND and time-zone offset.

Per-user preferences cover theme, font, wallpaper, mouse sensitivity, clock format and taskbar preference. Settings are applied at session transitions. Not every saved field has a complete visible implementation: for example, the live dock is currently built at the bottom center even though position fields exist in the settings structure.

Local time uses a configurable offset from the RTC. It is a fixed minute offset, not a full time-zone database with automatic daylight-saving transitions.

## Graphics and desktop

### Software rendering pipeline

Everything is painted in software into a 32-bit backbuffer, then copied to the hardware framebuffer. There is no OpenGL, Vulkan, GPU compositor, X11 or Wayland server in the custom build.

```text
wallpaper / desktop widgets / menu bar
                    |
          windows in z-order
                    |
    dock / launcher / control panels
                    |
       notifications / overlays / cursor
                    |
     dirty-region framebuffer presentation
```

`gui/gfx.c` provides clipped shapes, rounded rectangles, gradients, lines, text, blending, snapshots and presentation. `gui/blit.c` centralizes clipping and pixel conversion. Raw-drawing apps must mark damaged regions themselves so their pixels are presented.

### Rendering optimizations

- **Dirty rectangles:** track changed screen regions for framebuffer copies.
- **Wallpaper cache:** avoid rerendering static backgrounds each frame.
- **Desktop cache:** reuse composed backdrop/chrome where appropriate.
- **Window caches:** capture stable unfocused windows, refresh on invalidation, and draw focused/busy/animated windows live.
- **Image cache:** avoid repeated decoding and resampling; cache misses as well as successes.
- **Borrowed CRI pixels:** baked icons can point directly into kernel-owned archive bytes.
- **Glass cache:** reuse blurred backdrops based on sampled signatures.
- **Slow-frame glass guard:** reduce glass to tint-only after repeated slow frames, then restore blur after a recovery interval.
- **Idle halt/yield:** let the CPU idle or other ready tasks run when the GUI has no work.

These are implementation techniques, not a fixed frame-rate guarantee. Resolution, emulator acceleration, large pages, and app activity affect performance.

### Windows

The window manager supports up to **24 windows**, with app identity, per-window state, client geometry, focus, z-order, workspace membership, minimized/maximized state, and lifecycle callbacks.

Features include title-bar controls, integrated app toolbars, edge resizing, dragging, magnetic edge behavior, snap layouts, workspace switching, window transitions, rounded chrome, shadows, and per-app minimum/default sizes. The geometry helpers in `gui/window_chrome.h` keep drawing and hit testing consistent.

Some older apps still use global state, so a window slot is not equivalent to an independent process instance for every application.

### Launcher and dock

The launcher reads the application registry, offers category filtering and fuzzy search, supports keyboard selection, and includes searchable system actions. Installed script packages can appear without hard-coding a new tile into the launcher.

The dock contains the launcher, pinned apps, and other running apps. The current pinned set is Terminal, Files, Browser, Notes, Editor, Packages and Settings. It shows active/running indicators, hover labels, magnification, minimize/restore behavior, a show-desktop control, and automatic hiding around maximized windows with bottom-edge reveal.

### Desktop widgets and panels

Three movable glass widgets live behind app windows:

- **Clock:** current local time.
- **Calendar:** current month and date layout.
- **System:** runtime system information and meters.

The menu bar and desktop provide shortcuts into system actions. The Control Center exposes implemented controls such as appearance, DND and software brightness. Controls without an actual backing subsystem are omitted or limited rather than providing full device functionality.

### Notifications

One notification store feeds both toasts and history. It supports **24 history entries**, up to **three simultaneous toasts**, sender/app information, title/body and up to two action buttons. Toasts are timed; Notification Center can clear history. DND suppresses toast presentation while retaining notifications in history.

### Appearance and motion

The visual system includes dark and light palettes, automatic switching based on local hour, accent colors, glass/tint surfaces, procedural Care wallpaper, image wallpaper slots, gradient avatars, shadows, pointer ripples, window transitions and spring-based motion helpers.

Automatic theme mode uses light during **07:00–18:59** and dark otherwise. Software brightness draws a dimming overlay; it does not control a physical monitor backlight.

## Application catalog

The built-in registry in [`kernel/appdb.c`](kernel/appdb.c) seeds **18 applications**. This is the definitive built-in list for the current checkout.

| Application | Registry ID | Main source | What it offers |
| --- | --- | --- | --- |
| Terminal | `terminal` | `apps/app_terminal.c` | Commands, history/scrollback, completion, suggestions, themes, diagnostics and script/native execution |
| Files | `files` | `apps/app_files.c` | Directory navigation, grid/list views, breadcrumbs, search, previews and file actions |
| Editor | `editor` | `apps/app_editor.c` | Multi-file editing, Care/C syntax colors, find/replace, script execution and built-in docs |
| Browser | `browser` | `apps/app_browser.c` | HTTP/experimental HTTPS browsing with Weave, tabs, bookmarks and page tools |
| NetMon | `netmon` | `apps/app_netmon.c` | Network status and receive/transmit history from real NIC byte counters |
| Settings | `settings` | `apps/app_settings.c` | Searchable system settings and account/hardware information |
| Monitor | `sysmon` | `apps/app_sysmon.c` | Runtime CPU-busy estimate, kernel heap graphs and task information |
| Users | `users` | `apps/app_users.c` | Live account listing and account/password management |
| Packages | `packages` | `apps/app_pkgmgr.c` | Local package discovery, installed list, updates and manifest-based install/remove |
| Calculator | `calculator` | `apps/app_calc.c` | Double-precision desk calculator |
| Clock | `clock` | `apps/app_clock.c` | Analog clock and calendar |
| Notes | `notes` | `apps/app_notes.c` | Markdown notes, folders, search, pinning and autosave |
| Paint | `paint` | `apps/app_paint.c` | Small pixel-art canvas with pen/fill/erase/line tools |
| About | `about` | `apps/app_about.c` | CareOS identity and project/system presentation |
| Help | `help` | `apps/app_help.c` | Scrollable command and shortcut reference |
| Maze | `maze` | `apps/app_maze.c` | Generated 2D maze and progression |
| Wolf3D | `3d` | `apps/app_3d.c` | Small software raycasting demonstration |
| Doom | `doom` | `apps/app_doom.c` | doomgeneric integration using the embedded WAD |

### Terminal

The Terminal has a rendered prompt, cwd toolbar, grouped help cards, command/path Tab completion, typo suggestions, command history, scrolling, selectable color schemes and adjustable transparency. It uses shared text/layout helpers while keeping rich UI markers separate from ordinary command output.

Its scrollback is capped at 256 KiB, dropping older lines as needed. The seven included color schemes are **Care Dark, Solarized Dark, Nord, Gruvbox Dark, Care Light, Monokai and Dracula**. Theme/opacity state and the working-directory pointer are currently shared by Terminal instances even though scrollback is per window.

Its commands are C dispatch branches, not separate executables. It has a different command set from the older VGA shell. `Ctrl+L` clears the view; `Ctrl+T` cycles terminal themes. See the full reference below for implemented commands and their limitations.

### Files

Files provides favorite/location navigation, back/forward navigation, breadcrumbs, a current-folder search field, grid/list toggles, new file/folder actions, and a preview pane. Text previews include Care syntax coloring; supported images can be previewed as thumbnails. Disk information uses the actual ext2-space API when available.

File actions include opening, renaming, deleting and copy/paste. Their disk behavior depends on the VFS/ext2 operation; see the persistence caveats before relying on copy/rename across reboot.

### Editor

Editor supports **four tabs**, an explorer for the open file's folder, line/caret editing, Care/C syntax colors, find and replace, save/open path handling, a Run action, output panel, and Problems information derived from script errors. Its Care Language docs panel is generated from the interpreter's actual builtin table.

Run executes Care scripts. Syntax coloring for C does not mean GCC runs inside CareOS. Native C compilation happens on the host through `sdk/`.

Editor shortcuts include Ctrl+O to open, Ctrl+S to save, Ctrl+F to find, Ctrl+R for replace, Ctrl+E to run, Ctrl+B for the language docs panel and Ctrl+W to close the current tab. Its Ctrl+C handler copies the whole active text rather than providing a complete selection editor.

### Notes

Notes stores plain `.md` files under the current user's `Notes` directory. Its three-pane layout includes folders/All notes/Pinned, a searchable note list, and a live-preview editor.

The preview styles titles/headings, checkboxes, quotations, bullets, bold and italic text. The active line displays Markdown source for editing. Changes save after a short pause, on note changes, and on close. The current app models up to 64 notes and 12 folders, subject to the much broader VFS pool constraint.

Notes shortcuts include Ctrl+N for a new note, Ctrl+S to save, Ctrl+F to focus search, Ctrl+B to insert bold delimiters, Ctrl+C to copy the note and Ctrl+V to paste.

### Packages

The Store-style interface shows installed packages plus `.care` files found locally in Downloads, the home directory, and `/tmp`. It offers discovery, installed, update and category views, searching, package details and local install/remove/update actions.

An update is based on a locally available manifest version. There is no package server, online repository refresh, or automatic Internet software catalog in the custom kernel.

### Settings

The searchable section index contains:

| Section | Implemented scope |
| --- | --- |
| Network | Ethernet/IP/DNS/link information, diagnostics, existing network/profile controls |
| Display | Compatible BGA resolution selection, software dimming and pointer sensitivity |
| Appearance | Theme, wallpaper, accent, fonts, glass/transparency controls |
| Sound | PC-speaker state and test/mute behavior; no PCM mixer |
| Notifications | DND and notification-related actions |
| Date & Time | Clock presentation and fixed UTC offset |
| Accounts | Profile, password, avatar/display name and account controls |
| Storage | Mounted ext2 capacity/free-space information |
| About CareOS | Version, hardware/runtime information and boot preference |

### Monitor and NetMon

Monitor graphs heap use and the share of wall time the GUI loop spends outside its idle accounting. That is a useful busy estimate for this kernel, not per-core hardware utilization. It also exposes task information.

NetMon samples receive/transmit byte counters, derives rates from elapsed milliseconds, and plots recent activity. This replaces earlier synthetic traffic graphs. Both apps consume actual runtime APIs, although older `/proc` files and some shell summaries still contain canned values.

### Calculator, Clock, Paint, About and Help

- **Calculator:** decimal input, `+ - * /`, percent, sign change, backspace, clear, scientific formatting for extreme values, and error handling for invalid results. The arithmetic lives in a separately tested double-precision engine.
- **Clock:** analog hands and calendar logic with leap-year/month handling, sharing local-time helpers with the widgets.
- **Paint:** a 64×64 pixel canvas, ten-color palette, pen, flood fill, erase, two-point lines, brush-size controls and clear. There is no implemented general file export workflow in this app.
- **About:** project branding and system presentation.
- **Help:** a scrollable in-OS reference. Some text predates the x86-64/v10 changes; source-backed details in this README take precedence over old IA-32, DHCP or package-update claims there.

### Games

**Maze** generates a 21×15 maze with a simple pseudorandom generator, tracks the player and win state, and advances levels. **Wolf3D** is a small raycasting experiment over a fixed 10×10 map; it is not a port of the commercial Wolfenstein game.

Maze uses WASD and Enter for the next level after a win. Wolf3D uses W/S to move and A/D to turn. Paint's keyboard controls are 1–4 for tools, +/− for brush size and C to clear. DOOM translates arrow navigation, Enter, Escape, Space for use, Tab and ordinary character keys alongside its Control/fire state.

**DOOM** is integrated through doomgeneric. Its source is linked into the kernel, while `DOOM1.WAD` is embedded as a blob and exposed through the VFS. A scheduler task runs the engine, publishes a fixed **640×400** frame into its window buffer, and the GUI composites that frame. Keyboard translation feeds a small queue; Control is used for the fire modifier. The port currently synthesizes key-up events for ordinary tap events and depends on PS/2 repeat for held movement.

The port is experimental. A DOOM window is not an isolated ring-3 SDK process, no full game-audio backend is provided by the custom driver set, and the WAD has its own distribution terms. Closing the window guards frame publication but is not evidence of complete engine teardown/restart isolation.

## Browser and Weave engine

### Browser interface

The Browser supports up to **four tabs**, back/forward navigation controls, reload, address entry, a home/new-tab page, bookmarks/speed-dial entries, scrolling, link hit testing, source view and find controls. It persists up to **eight bookmarks** in the current user's `.bookmarks` file.

| Shortcut | Browser action |
| --- | --- |
| Ctrl+L | Focus address entry |
| Ctrl+T | New tab |
| Ctrl+W | Close a tab when more than one exists |
| Ctrl+Tab | Next tab |
| Ctrl+R | Reload |
| Ctrl+D | Toggle bookmark |
| Ctrl+F | Find controls |
| Ctrl+U | Source view |

Not every legacy page-tool path has complete parity with the new rendered document. The presence of a button is not a claim of modern browser conformance.

### Fetching

`apps/browser_fetch.c` owns a background kernel task for top-level HTTP(S) requests. Request tokens include a window instance and tab, so a result for a superseded/closed window can be discarded. The worker has one in-flight request and a **128 KiB response buffer**; a newer submission supersedes older work/results.

HTTP helpers parse status, headers, redirects, relative locations and chunked bodies. The native document fetch is capped at **4 MiB**; subresources (stylesheets, images and external scripts) use a **3 MiB** cap. The worker retains a bounded **128 KiB** copy for legacy/source-view paths.

The worker fetches the document, builds the DOM, runs initial scripts and loads stylesheets before handing the page to the desktop. It then continues loading images. Resource callbacks are synchronous within that worker. Desktop layout, painting and JavaScript events/timers can still delay input. This is not a multiprocess browser.

### Rendering architecture

[`web/engine/web.h`](web/engine/web.h) defines a portable interface that accepts platform callbacks for fetching, font bytes, time and logging. The same engine builds inside CareOS and in a host renderer.

```text
HTML bytes
    -> Lexbor HTML parser and DOM
    -> QuickJS classic scripts and DOM mutations
    -> stylesheet collection / CSS cascade
    -> computed styles
    -> box tree
    -> block / inline / flex / grid / table layout
    -> painting into a caller-owned ARGB canvas
    -> Browser window compositing
```

| Engine module | Responsibility |
| --- | --- |
| `page.c` | Page lifecycle, title/base URL, layout invalidation, image loading, link/anchor hit testing |
| `css.c` | Stylesheet fetching, declaration rewriting, cascade selection, custom-property substitution and computed values |
| `box.c` | DOM-to-box-tree construction, text and replaced elements |
| `layout.c` | Block/inline layout, text fragments, floats and positioned content |
| `flex.c` / `grid.c` | Flexbox and grid layout |
| `table.c` | Simplified automatic table sizing/layout |
| `paint.c` | Backgrounds, borders, text, images, clipping and compositing |
| `font.c` | stb_truetype-backed font metrics/rasterization and caches |
| `image.c` | Image requests, stb_image decoding and scaled-image caching |
| `util.c` | URL resolution, UTF-8 and utility helpers |
| `forms.c` | Editable controls, focus, GET submission and JavaScript form events |
| `js.c` / `prelude.js` | QuickJS runtime, DOM wrappers, events, timers and browser API subset |
| `../third_party/musl-math/` | Freestanding floating-point functions; replaces the old approximate `math.c` in the kernel link |
| `ua_css.h` | Default user-agent styling |

### CSS and content support

The code implements useful subsets of block/inline formatting, lists, margins/padding/borders, text styling/alignment, overflow, relative/absolute/fixed positioning, floats, flex layout, grid tracks, tables, colors, gradients, shadows, opacity, background images, and sizing constraints.

Lexbor supplies parsing/selector machinery; CareOS rewrites declarations into preserved custom properties, then computes winners using importance, origin, specificity and source order. This allows the engine's own value parser to handle features such as `var()` and supported `calc()` expressions that the underlying typed parser would otherwise discard.

These are implemented subsets with explicit limits, not complete CSS standards coverage. For example, grid tracks are capped at 24 and table layout uses a 64-column bound.

The engine embeds IBM Plex Sans and Mono regular/bold TTF faces. It decodes supported raster images through stb_image, including PNG/JPEG/GIF/BMP paths enabled in that compilation. SVG requests are explicitly rejected; animated-media playback is not implemented. Image requests are capped at 160 per page and image dimensions at a 4096×4096 pixel budget.

### JavaScript and forms

Weave now embeds **QuickJS-ng 0.17.0**. Classic inline and external scripts can
query and modify the Lexbor DOM, change attributes/classes/inline styles, handle
click/input/change/submit events, schedule timers and promise callbacks, request
navigation/scrolling, and update the title. A mutation rebuilds layout and
preserves focused text controls by DOM identity. The browser ticks script timers
after loading, so scripted content continues to update.

Inputs and textareas accept typing; checkboxes and radios toggle; selects cycle
through options; forms submit through the existing GET path. JavaScript can
cancel clicks and submissions with `preventDefault()`.

Each runtime has a **64 MiB JavaScript allocation limit**, **1 MiB stack limit**,
**256 timers**, and bounded execution windows: **4 seconds** for initial scripts,
**500 ms** for load callbacks, and **300 ms** for each event/timer batch. At most
48 classic scripts run on initial load. Native DOM/layout/resource allocations
are outside the QuickJS quota. The kernel uses a licensed musl math subset for
JavaScript numeric behavior, kernel heap accounting, RTC time interpreted as UTC,
and PIT-based execution deadlines.

See [Weave JavaScript integration](docs/weave-javascript.md) for the execution
model, supported APIs, limits, host sanitizer tests and QEMU regression runner.

### Browser limitations

JavaScript support remains a subset of the browser platform. Modules, dynamic
script execution, true async/defer scheduling, fetch/XHR networking, persistent
cookies/storage, full event semantics, media playback, extensions and a browser
security/origin sandbox are not implemented. Several prelude APIs are
compatibility placeholders. Geometry reads before the initial layout return
zeros, and changes to style/link elements after load do not reload author CSS.
This is not Chromium/Firefox compatibility; complex web applications may fail.

TLS authentication is incomplete, so the Browser's HTTPS UI must not be interpreted as verified server identity. See the networking section for the exact missing checks.

### Host renderer

The host harness lets you inspect Weave without booting the OS:

```sh
# Run from CareOS_v9 on a Linux/WSL host.
# OUT is optional; the default is the sibling webhost-build directory.
OUT="$PWD/build/webrender" bash web/host/build.sh

# Render the supplied local fixture.
build/webrender/webrender web/host/fixtures/basic.html build/webrender/basic.png 1024 768 4000

# DOM/events/timers regressions with ASan and UBSan, then the kernel runtime.
bash web/host/test.sh
python3 tests/run_web.py
```

Its command format is `webrender <url|file.html> <out.png> [width] [viewport_h] [max_h]`. It uses host `curl` for remote resources and reads local font files. Host-renderer success validates the engine under the host runtime; it does not validate CareOS networking, memory timing or framebuffer behavior.

## Networking and cryptography

### Network layers

`net/net.c` provides Ethernet-frame dispatch, ARP, IPv4, ICMP echo sending/handling, UDP, a small TCP client stack, DNS lookup, socket operations, HTTP GET and chunked decoding. It tracks link/IP state, errors, gateway/DNS configuration and traffic counters.

The stack has **16 socket slots**, each with a **64 KiB receive buffer**. The ARP cache has 32 entries. A shared network lock serializes callers; terminal diagnostics can report that the network is busy while the browser is loading.

### QEMU addressing

The address comes from DHCP. The default QEMU user network gives these, and CareOS falls back to the same ones when the link is up and no DHCP server answers for 8 seconds:

| Value | Default role |
| --- | --- |
| `10.0.2.15` | Guest IPv4 address |
| `255.255.255.0` | Netmask |
| `10.0.2.2` | Gateway/host-facing address in the QEMU user network |
| `10.0.2.3` | QEMU DNS service |

`net/dhcp.c` is the client (discover, offer, request, ack, renewal, rebinding; host test `dhcp`). The task `network` in `net/net.c` runs it, so booting never waits for a server, and it asks again whenever the link comes up. `network --status` in the Terminal and Settings, Network show where the address is from. The Wi-Fi command stores a profile and its scan list is simulated. Actual frame transport in the normal VM uses e1000 Ethernet.

### TLS and crypto

The tree contains custom implementations of SHA-256, HMAC-SHA256, HKDF, AES-128-GCM and X25519. The TLS client implements an experimental TLS 1.3 path with **`TLS_AES_128_GCM_SHA256`** and X25519 key exchange.

| Source | Responsibility |
| --- | --- |
| `net/sha256.c` | SHA-256, HMAC and HKDF primitives |
| `net/aes_gcm.c` | AES-128 and GCM authenticated-encryption operations |
| `net/x25519.c` | Curve25519 key exchange |
| `net/tls.c` | TLS handshake, record protection and HTTPS GET integration |

**Certificate verification is skipped, and server Finished verification is also skipped in the current handshake.** Encryption code is therefore not equivalent to authenticated HTTPS. Use this implementation as an experimental networking component, not for transmitting account credentials or other secrets to Internet services.

The same SHA/HMAC building blocks support password hashing. This README inventories the code; it does not claim an independent cryptographic audit.

### Network diagnostics are not all equivalent

The Browser invokes real HTTP/HTTPS transport for its requested URLs. Some shell commands are much older:

- GUI Terminal `curl <url>` currently ignores the supplied URL and fetches `example.com` over HTTP.
- GUI Terminal `ping <host>` currently sends to the local configured address and prints canned timing lines.
- The VGA shell resolves a ping destination, but still prints canned success/timing text without proving matched replies.
- VGA-shell `curl`/`wget` have a simple HTTP host/path parser; they are not full command-line download tools.
- `netstat`, some `lsblk` output, and seeded `/proc` files contain demonstration data.

Use serial diagnostics, browser behavior, and real link/counter APIs to investigate connectivity. A printed `ping` timing line alone does not prove reachability.

## Terminal and shell reference

### GUI Terminal commands

The command model lives in `apps/term_cmds.c`; execution is in `apps/app_terminal.c`.

| Command | Purpose / syntax |
| --- | --- |
| `help` | Grouped command help |
| `ls` | List the current directory |
| `cd <dir>` | Change the terminal's working directory |
| `pwd` | Print the working path |
| `cat <file>` | Display a file |
| `mkdir <name>` | Create a directory |
| `touch <name>` | Create an empty file |
| `rm <name>` | Delete a node through the VFS |
| `echo <text>` | Print text |
| `ps` | Show scheduler task information |
| `whoami` | Show current user |
| `uname` | Show a fixed CareOS version string |
| `date` | Show date/time |
| `free` | Show kernel heap usage/free space |
| `uptime` | Show time since boot |
| `sysinfo --version` | Version summary |
| `sysinfo --cpu` | Generic CPU summary, not full hardware identification |
| `sysinfo --mem` | Available heap memory |
| `ifconfig` | Current network configuration |
| `network --status` / `network --ip` | Link-state/IP summary |
| `wifi scan/status/connect/disconnect` | Simulated wireless/profile controls; no Wi-Fi hardware driver |
| `ping <host>` | Legacy demonstration command; see networking caveats |
| `curl <url>` | Legacy fixed-target HTTP demonstration; see networking caveats |
| `dmesg` / `dmesg clear` | Show recent serial log text / clear its buffer |
| `settings show` | Print selected saved settings |
| `settings set <key> <value>` | Set `theme`, `mouse`, `boot_fast`, `clock24`, `wallpaper` or runtime `dns` |
| `res` | Resource archives/cache occupancy and asset resolution diagnostics |
| `perf on` / `perf off` | Performance overlay control |
| `perf bench [url]` | Run the bounded compositor benchmark |
| `theme list` / `theme <selection>` | Terminal color schemes; `termtheme` is an alias |
| `opacity <0-100>` | Terminal opacity; `transparency` is an alias |
| `clear` | Clear terminal content |
| `care <file.cl>` | Run a Care script with captured output |
| `carepkg ...` | Dispatch package-manager commands |
| `native install/list/run/remove ...` | Manage and execute SDK programs |

The GUI package command dispatch calls the shared package routines, whose diagnostic output uses the text-console sink. The Packages GUI is the clearer interface when package feedback is not visible in Terminal.

The parser is intentionally small. Do not assume Bash-compatible quoting, environment expansion, pipes, redirection or executable search merely because commands look familiar.

### VGA/text shell

`shell/shell.c` is a separate legacy shell, used by the kernel's fallback path. Its dispatch includes:

| Group | Commands present |
| --- | --- |
| Files | `ls`, `cd`, `pwd`, `cat`, `mkdir`, `touch`, `rm`, `cp`, `mv`, `echo`, `find`, `grep`, `wc`, `write`, `echo>` |
| Tasks | `ps`, `kill`, `sleep` |
| Identity | `whoami`, `id`, `passwd`, `su`, `useradd`, `userdel` |
| System | `uname`, `hostname`, `uptime`, `date`, `free`, `df`, `sysinfo`, `res`, `lspci`, `lsblk`, `dmesg`, `settings` |
| Network | `ifconfig`, `wifi`, `ping`, `curl`, `wget`, `netstat`, `nslookup`, `host` |
| Apps | `carepkg`, `care`, `native` |
| Session/miscellaneous | `history`, `clear`, `alias`, `env`, `exit`, `logout`, `reboot`, `halt`, `poweroff`, `help`, `?` |

Several handlers are demonstrations or fixed summaries (`alias`, `env`, `lsblk`, `netstat`, and parts of system reporting). This table records dispatch coverage, not complete Unix command compatibility. The normal GUI does not expose a command for switching to this shell as a full second terminal environment.

## Care Language

The custom OS includes an interpreter in [`kernel/care_lang.c`](kernel/care_lang.c). Programs conventionally use `.cl`; startup scripts use the filename `rc.care` but run through the same interpreter.

### Language features

- Integer and string values.
- `var` declarations and assignments.
- `print` statements.
- `+`, `-`, `*`, `/` and parenthesized expressions.
- Comparisons: `==`, `!=`, `<`, `>`, `<=`, `>=`.
- `if` / `else` and `while`.
- `func` definitions, calls and `return`.
- `#` and `//` line comments.
- Quoted strings with simple escapes such as `\n` and `\t`.
- String concatenation through `+`.
- Native builtins for desktop actions, settings, identity and external programs.

```text
# Save as a .cl file, then run it with care <path>.
var name = "CareOS";
print "Hello from " + name + "!";

var i = 1;
var total = 0;
while (i <= 5) {
    total = total + i;
    i = i + 1;
}

if (total == 15) {
    print "The loop worked.";
} else {
    print "Unexpected result.";
}
```

The boot-created sample directory includes `hello.cl`, `counter.cl` and `grades.cl`.

### Complete builtin list

| Builtin | Purpose |
| --- | --- |
| `app_install(source_path, name)` | Install an ABI-compatible native executable into the user's `bin` directory |
| `app_run(name_or_path, optional_input)` | Run a native executable with optional text input and capture its output |
| `app_remove(name)` | Remove an installed native executable |
| `sys_alert(text)` | Push a CareLang notification |
| `sys_window(title)` | Open a generic window |
| `sys_beep(hz)` | Play a short PC-speaker tone |
| `sys_exec(app_id)` | Open a built-in app by numeric enum ID |
| `sys_launch(name)` | Open a known built-in app by name |
| `sys_set_theme(0_or_1)` | Select dark (`0`) or light (`1`) |
| `sys_set_wallpaper(index)` | Set the wallpaper selection |
| `sys_get_setting(name)` | Read one of the supported settings |
| `sys_username()` | Return the current login name |
| `sys_is_root()` | Return whether the current user is administrator |
| `sys_first_run()` | Check/create the user's `.welcomed` marker |

`sys_get_setting` currently recognizes `theme`, `wallpaper`, `clock_24h`, `taskbar_centered` and `mouse_sensitivity`.

`sys_launch` accepts `terminal`, `notes`, `files`, `sysmon`, `calc`, `about`, `help`, `browser`, `settings`, `pkgmgr`, `editor`, `paint`, `clock`, `netmon`, `users`, `maze`, `3d` and `doom`. These names are not identical to every registry ID: use `calc` and `pkgmgr` here, while the app registry uses `calculator` and `packages`.

### Startup scripts

`kernel/rc_care.c` handles two script locations in order:

1. `/etc/rc.care` for system-wide startup.
2. `/home/<username>/rc.care` for the signed-in user.

Missing scripts are seeded with a commented template. Existing scripts execute during session startup; failures are logged and shown in a modal so the file can be repaired in Files/Editor. The input buffer is 8 KiB.

```text
# Example personal rc.care
sys_set_theme(0);
sys_launch("notes");

if (sys_first_run()) {
    sys_alert("Welcome to your desktop!");
}
```

Put durable custom startup behavior in the user script when using ext2. `/etc` belongs to the rebuilt system tree in the present storage architecture.

### Interpreter limits

The current implementation has 32 variable slots per environment, 32 function slots shared by builtins and user functions, up to four arguments per call, 63-character string values/tokens, and a 10,000-iteration limit for an individual `while` loop. Output is also bounded by the caller's buffer; GUI Terminal uses a 2 KiB script-output buffer.

This is a compact interpreter, not the proposed CareLang compiler. There is no current `carec`, self-hosting compiler, general typed language toolchain, or full standard library in the custom build. The sibling `CareLang/` tree contains a compiler design document; it does not supply a compiled runtime feature here.

## Native applications and SDK

The native SDK provides a second application path: compile a small C console program on the host and run its independent ELF file in a private user address space.

See [`docs/native-apps.md`](docs/native-apps.md) for the dedicated guide.

### Try the bundled programs

In the GUI Terminal:

```text
care /System/install-native.cl
native list
native run hello
```

The generated script installs `hello` and `wc`, runs a compiled greeting, and passes text from Care Language into the compiled word counter:

```text
print app_install("/System/apps/hello", "hello");
print app_run("hello");
print app_install("/System/apps/wc", "wc");
print app_run("wc", "one two\nthree\n");
```

The word-count input contains two lines, three words and fourteen bytes. Install returns zero on success; run returns the executable's exit status. Re-running installation reports an existing name; remove it first when replacing a version.

### Compile a program

Save this as `sdk/examples/myapp.c`:

```c
#include "care.h"

int main(void) {
    care_puts("Hello from a separate CareOS executable!\n");
    care_print_int(care_pid());
    care_puts("\n");
    return 0;
}
```

Build and stage it on the host:

```sh
make -C sdk APP=myapp
python3 tools/stage-native.py sdk/build/myapp.elf
make careos.iso
```

Boot the new ISO, then:

```text
native install /System/apps/myapp myapp
native run myapp
native remove myapp
```

You can pass `SOURCE=/absolute/path/to/program.c` to the SDK Makefile. `tools/stage-native.py` validates module names and ABI identification, copies files into `iso/boot/native/`, and regenerates a sorted module configuration. Staged modules are separate from the kernel's link inputs.

### File format and ABI

- Static, little-endian x86-64 **ELF64 `ET_EXEC`**.
- `CARE` plus ABI version 1 stamped into ELF identification padding.
- Code linked at `0x8000000000` using the SDK linker script.
- Separate, page-aligned segments.
- Startup calls `int main(void)` and exits with its return value.
- No dynamic loader, shared libraries, Linux ABI translation or PE/Windows support.

`kernel/elf_image.c` validates the image; `kernel/elf.c` maps loadable segments and creates the user task. `kernel/native.c` owns import, install, execution, timeout handling and cleanup.

### SDK services

The SDK exports syscall wrappers plus `care_strlen`, `care_puts`, integer printing and a small allocator. `care_alloc` uses a **64 KiB**, 16-byte-aligned arena in private BSS; `care_alloc_reset` releases the entire arena together. There is no per-allocation free or kernel-backed heap growth.

File paths are absolute. Native reads can access the program's home and `/System`; writes remain inside its home. Native root programs use `/home/root` for this policy, even though the account record's traditional root home is `/root`.

`CARE_READ` opens an existing file for reading. `CARE_WRITE` appends to an existing file; `CARE_WRITE | CARE_CREATE` creates a missing file as well. These flags are not Unix `open` flags and there is no general seek/truncate API in the SDK.

### Runtime bounds

| Limit | Current behavior |
| --- | --- |
| Concurrent native runner | One active runner |
| Invocation style | Synchronous; the calling terminal/script waits |
| Runtime | Five-second timeout |
| Standard input | Supplied text or file contents; absent input means EOF |
| Captured output | 4 KiB buffer at the native command/builtin boundary |
| ELF/mapped segment budget | 16 MiB |
| User stack | 2 MiB |
| Exit status `124` | Timeout |
| Exit status `128 + exception` | CPU-fault termination |
| Negative result | Launch/install/API error |

The outer script buffer and short Care Language strings can impose smaller limits than the native runner. Large output can produce partial writes or `-28` for no space.

Native v1 has no command-line `argv`, interactive terminal input session, full libc, GUI API, network API or audio API. It is suitable for small adapted console tools, not arbitrary desktop software. Its memory and pointer checks improve fault containment but do not make the whole kernel a hardened untrusted-code sandbox.

## Packages and application registry

### Three distinct application mechanisms

| Mechanism | Content | Launch path |
| --- | --- | --- |
| Built-in app | C code compiled into the kernel | Window-manager app dispatch |
| `.care` package | Manifest plus text/base64 files, usually a Care entry script | Registry invokes Care Language |
| Native SDK program | Separate ABI-stamped ELF64 | Native runner and ring-3 loader |

A `.care` bundle can carry binary resources, but packaging an ELF does not automatically change the package launch path into native execution. Use the native runner/builtins explicitly for SDK executables.

### `.care` format

The format is line-oriented text. `.cpk` is retained as a legacy accepted extension in package handling.

```text
CARE 1.0
name=greeting
version=1.0.0
description=A small Care Language application
author=CareOS developer
exec=main.cl
icon=terminal
category=Utilities
permissions=gui
---FILES---
FILE main.cl
print "Hello from a package!";
sys_alert("The package ran.");
---ENDFILE---
---END---
```

`FILE` sections hold line-oriented text. `FILEB64` sections hold base64-encoded bytes for images and other binary content. The host packer chooses base64 for binary files and text that would collide with bundle directive lines.

### Host packaging

```sh
# package-src/ contains main.cl and optional resource files.
python3 tools/care-pack.py package-src --out greeting.care \
    --set name=greeting \
    --set version=1.0.0 \
    --set exec=main.cl \
    --set icon=terminal \
    --set category=Utilities
```

The package must exist in the guest VFS before installing. Creating `greeting.care` on the host alone does not automatically expose it inside the guest.

### Install and registry flow

1. Parse the manifest and file sections.
2. Create `/apps/<name>/` and populate its files.
3. Record package bookkeeping in the CarePackage registry.
4. Publish a launchable app entry through `appdb`.
5. Serialize the package/application databases into VFS files.
6. Let the launcher discover the updated registry.

Removal deletes package files, marks the package record uninstalled, and removes its app entry. Built-in entries cannot be removed or replaced by a non-builtin package under the same ID.

`appdb` records ID, display name, version, exec path, icon, category and permissions. The permissions string is metadata; it is not an enforced package capability sandbox. CarePackage separately retains description, author, dependency metadata and install bookkeeping. The package table has 64 slots and uses tombstones for removed packages.

### Package commands

The actual `carepkg_run` dispatcher supports:

```text
carepkg install <path>
carepkg remove <name>       # also rm / uninstall
carepkg list                # also ls
carepkg info <name>
carepkg create <name>
carepkg help
```

The old Help app mentions `search` and `update`, but those are not implemented in this dispatcher. The Store GUI has its own local search/update model. There is no dependency-solving remote package service.

The kernel also creates a local `hello` demo package during initialization. That scripted package and the SDK's native `hello` executable are different demonstrations.

**Persistence:** database serialization is implemented, but `/apps`, `/var/pkg` and `/system` are outside the current persisted `/home` bridge. Do not assume installed script packages survive a normal reboot merely because the code writes a database. Native installs under `/home/<user>/bin` use a different, ext2-backed persistence path.

## Assets, fonts, and themes

### Native image formats

| Format | Implementation |
| --- | --- |
| `.cri` | CareOS Raster Image: compact header plus raw BGRA32, native RLE or QOI payload; aligned raw pixels can be borrowed without a full decode/copy |
| `.cra` | CareOS Resource Archive: multiple named image entries mounted under a resource prefix |
| `.bmp` | Supported uncompressed 24/32-bit and bitfield variants |
| `.tga` | 24/32-bit raw and RLE true-color variants |
| QOI payload | Decoder used by CRI encoding 2 and host tests; the generic GUI loader does not separately sniff standalone `.qoi` files |

Images normalize to `0xAARRGGBB`. The blitter performs source-over alpha blending, clipping and scaling. GUI image support and browser stb_image support are separate: a format decoded on a web page is not automatically understood by the desktop resource loader.

### Resource archive and cache

`assets/careos-icons.cra` is embedded through `objcopy` into read-only kernel data. `gui/resource_boot.c` mounts it at `/system`. Resource lookups first check VFS overrides, then mounted archives.

An archive entry is a **lookup source**, not necessarily a `fs_node_t`. This avoids exhausting the 128-node VFS pool merely by publishing icons.

The resource cache uses up to **96 entries** and a **32 MiB soft decoded-pixel budget**. It supports sized variants, negative lookup caching, reference-based pinning, eviction and explicit invalidation. Borrowed baked image pixels do not consume the decoded-pixel budget in the same way as allocated images. The active wallpaper is retained while in use.

Missing artwork falls back to vector/glyph rendering. The `res` command helps distinguish a successfully mounted and resolved icon theme from a desktop simply using fallbacks.

### Typography

Desktop fonts are generated offline into C arrays. The tree includes JetBrains Mono, IBM Plex Mono, IBM Plex Sans, a classic face, Figtree and Bricolage Grotesque variants.

The v10 role system uses:

| Role | Family | Size slots in pixels |
| --- | --- | --- |
| UI | Figtree | 11, 13, 15, 17, 20 |
| Display | Bricolage Grotesque | 17, 22, 28, 52, 64 |
| Mono | JetBrains Mono | 11, 13, 14, 16, 20 |

The Browser has its own embedded TTF rasterization path. Generated desktop font tables and runtime browser font rendering serve different needs.

The generated desktop glyph model covers printable ASCII (characters 32–126); it is not a general Unicode shaping/font-fallback system. The web engine has a separate UTF-8 text path. Accent choices are **Care, Calm, Blue, Green, Purple, Red and Auto**; Auto derives a color from the wallpaper and applies suitable dark/light palette variants.

### Asset tools

| Tool | Purpose |
| --- | --- |
| `tools/gen-font.py` | Rasterize font sources into generated desktop C data |
| `tools/gen-classic.py`, `tools/classic_glyphs.py` | Classic font/glyph generation |
| `tools/gen-icons.py` | Bake external SVG themes and optional wallpaper into a CRA archive |
| `tools/gen-careos-icons.py` | Generate CareOS-specific icon artwork |
| `tools/gen-ui-glyphs.py` | Generate shared UI glyph data |
| `tools/gen-wallpaper.py` | Generate wallpaper assets |
| `tools/repack-cra.py` | Repack/adjust a resource archive |
| `tools/gen-sounds.py` | Generate sound assets for the Arch overlay; requires additional NumPy/SciPy/audio-tool dependencies and does not add a kernel PCM driver |
| `tools/care-pack.py` | Build `.care` bundles with text/base64 sections |
| `tools/stage-native.py` | Stage independent SDK ELF modules |

```sh
make icons ICON_SOURCES="/path/to/icon-theme"
make icons ICON_SOURCES="/path/to/icon-theme" ICON_WALLPAPER=/path/to/wallpaper.png
```

These are host/offline operations. Optional Python graphics dependencies are listed in `tools/requirements.txt`; ordinary compilation uses already-generated font data and a baked archive. See [`docs/graphics-assets.md`](docs/graphics-assets.md) for format layouts and asset workflow details.

## Testing, debugging, and performance

### Host unit tests

```sh
make host-test
```

The Makefile registers **29 host test programs**, compiled with warnings, debug information, AddressSanitizer and UndefinedBehaviorSanitizer. They cover pure logic extracted from the freestanding runtime:

| Area | Test subjects |
| --- | --- |
| Memory and loading | Heap, Multiboot2 memory-map filtering, ELF image validation, formatted output |
| Graphics | QOI, clipping/blitting, shadows, window-cache policy, window chrome, Care wallpaper |
| UI system | Font roles, icons, glyph rasterization, glass, springs, key chords |
| Text and apps | Text buffers, terminal layout/commands, calculator, settings search, syntax coloring, Markdown notes, Store model |
| Network helpers | HTTP parsing, fetch ownership tokens, network-rate arithmetic |
| Metrics/accounts | Performance statistics and account/onboarding rules |

Host tests cannot prove hardware interrupt behavior, actual screen appearance, or storage survival across a VM reboot. Use the relevant integration/visual workflow for those changes.

### Native integration tests

```sh
python3 tests/run_native.py
```

This builds independent programs and a dedicated test ISO, uses a fresh temporary disk, boots QEMU, and checks native input/output, file operations, invalid pointers, Care Language installation, repeated launches, fault containment, timeout, removal and reboot persistence. The repeated-launch case runs 48 invocations. Test logs are written under `build/native-smoke/`.

The fixtures are `tests/native/check.c`, `crash.c`, `invalid.c` and `spin.c`, with the kernel-side entry in `tests/native_smoke.c`. The ordinary personal `careos.img` is not the integration suite's test disk.

### Ring-3 fixtures

`tests/ring3_exit.asm`, `ring3_fault.asm`, `ring3_isolate_a.asm` and `ring3_isolate_b.asm` exercise user entry, exit, faults and separate mappings. The isolation pair writes different values to the same virtual address and checks that each process retains a different physical page/value.

Normal builds skip the automatic ring-3 smoke path. `SMOKE=1` enables the boot tests; the Makefile notes that this path can fault/reboot under some TCG conditions.

### Boot and performance QA

```sh
# Existing ISO; snapshot mode protects the disk from these test boots.
bash tools/qa/boot-check.sh 5 2048M

# Builds a QA/autologin benchmark image, then rebuilds the normal ISO.
bash tools/qa/perf-bench.sh 2048M
```

The boot script looks for a desktop-arrival serial marker. A regular image may wait at login, so headless desktop-arrival testing needs the appropriate QA configuration. These scripts are specific to the repository's QEMU workflow.

The performance subsystem records frame timing and GUI idle/busy time. The overlay and benchmark expose useful rendering measurements, including percentile/statistical helpers in `gui/perf_stats.c`. A benchmark result applies to the VM configuration and workload that produced it.

PowerShell helpers `tools/qemu-drive.ps1` and `tools/qemu-shot.ps1` support VM-driving and screenshot workflows; `tools/zoom.ps1` helps inspect captures. The outer workspace's `qa/` folder contains additional local experiments and logs, not a uniform release test suite.

### Debugging

```sh
make debug
```

The full symbols stay in `kernel/kernel.elf`, while the ISO uses a stripped copy. Serial messages identify boot stages, network errors, native-app activity and resource initialization. In the GUI Terminal, `dmesg` shows the tail of the serial log buffer.

For rendering problems, inspect the affected app at both default and minimum dimensions, after moving/resizing, and under both themes. For memory changes, combine the relevant host test with a VM test that actually exercises context switching and allocation.

### Documentation verification scope

This README is based on source/build-path inspection. The commands above describe available verification workflows; they do not assert that every workflow was rerun while writing this document. Existing ISO files, screenshots and historical logs are not proof that the current dirty checkout passes every test.

## Source map

### Repository layout

```text
CareOS_v9/
  boot/                 Multiboot2 entry and low-level assembly
  kernel/               Memory, tasks, filesystems, accounts, loaders, language
  drivers/              VGA/serial, keyboard, timer, RTC, PCI, speaker, BGA
    storage/            ATA/IDE PIO
    net/                e1000
  net/                  IPv4 stack, TLS and cryptographic primitives
  include/              Kernel/shared interfaces and freestanding libc headers
  gui/                  Rendering, windows, desktop, UI kit, resources and fonts
    session/            Boot/login/signup/onboarding/power screens
    fonts/              Generated font tables
  apps/                 Built-in applications and testable app models
  shell/                Legacy VGA shell
  sdk/                  External native C runtime, linker script and examples
  web/
    engine/             Weave renderer
    host/               Host renderer and HTML fixture
    third_party/        Lexbor and stb dependencies used by Weave
  doomgeneric/          Locally supplied/adapted DOOM source
  assets/               Baked resource archive and artwork
  fonts/                Font inputs and associated notices
  examples/             Additional example/reference material
  tests/                Host, ring-3 and native integration fixtures
  tools/                Asset generation, packaging, staging and QA helpers
  docs/                 Architecture/design/progress documents
  iso/boot/             Custom-kernel GRUB ISO staging
  iso/airootfs/         Separate Arch Linux profile root
  Makefile              Main custom-kernel build
  kernel.ld             Kernel link layout
```

### Kernel modules

| Source | Responsibility |
| --- | --- |
| `kernel/kernel.c` | Boot orchestration, generated system content, embedded WAD, framebuffer discovery |
| `kernel/gdt_idt.c` | Descriptor tables, exceptions, IRQ handling and syscall gate |
| `kernel/memory.c` | Heap storage, memory/string primitives and utility routines |
| `kernel/heap.c` | Host-testable heap implementation |
| `kernel/mb2mmap.c`, `.h` | Multiboot2 usable-range parsing and frame eligibility |
| `kernel/paging.c` | Physical bitmap, kernel/user page tables, translation and validation |
| `kernel/scheduler.c` | Task state, preemption, switching, TSS and task cleanup |
| `kernel/syscall.c` | Native syscall dispatch, per-process I/O and user-buffer checks |
| `kernel/elf_image.c` | Pure ELF image validation |
| `kernel/elf.c` | ELF mapping and user-task creation |
| `kernel/native.c` | Native modules, installation, runner, bounds and cleanup |
| `kernel/vfs.c` | Node/file tree and home-storage bridge |
| `kernel/ext2.c`, `.h` | On-disk ext2 operations and data structures |
| `kernel/users.c` | Accounts, password hashing, sessions and database migration |
| `kernel/account_rules.c`, `.h` | Username/password UI rules and onboarding/theme decisions |
| `kernel/settings.c` | Persistent settings, migration and preference application |
| `kernel/appdb.c` | Built-in/package application registry |
| `kernel/carepkg.c` | Manifest parsing, package install/remove and bookkeeping |
| `kernel/care_lang.c` | Care Language lexer/interpreter and builtin registration |
| `kernel/rc_care.c` | Login startup-script seeding/execution |
| `kernel/pipe.c` | Small sequential pipe-buffer pool |
| `kernel/power.c` | Reboot/shutdown primitives |
| `kernel/libc_shim.c` | C runtime adapters for linked third-party code |
| `kernel/kfmt.c`, `.h` | Bounded formatting support |

### GUI modules

| Source/group | Responsibility |
| --- | --- |
| `gui/gui.c`, `gui/gui.h` | GUI lifecycle, central structures, desktop loop and global input |
| `gui/gfx.c` | Drawing, buffers, presentation, damage and backdrop caches |
| `gui/blit.c`, `.h` | Pixel transfer and clipping helpers |
| `gui/wm.c`, `window_chrome.h` | Window lifecycle, focus, geometry, chrome and workspaces |
| `gui/taskbar.c` | Animated dock and running-app controls |
| `gui/launcher.c` | App registry view, search and system actions |
| `gui/mouse.c` | PS/2 mouse and pointer rendering |
| `gui/theme.c` | Palette/accent state and legacy-to-current color tokens |
| `gui/care_wallpaper.c`, `.h` | Procedural Care wallpaper |
| `gui/ui.c`, `.h` | Shared visual/control drawing kit and glass cache |
| `gui/ui_icons.c`, `.h` | UI icon definitions/lookup |
| `gui/ui_glyph.c`, `ui_glyph_raster.c`, `ui_glyph_data.h` | Shared glyph drawing and generated data |
| `gui/glass.c`, `.h` | Blur, backdrop signatures and performance fallback policy |
| `gui/spring.c`, `.h` | Fixed-point spring animation helpers |
| `gui/shadow.c`, `.h` | Shadow geometry/drawing helpers |
| `gui/wcache.c`, `.h` | Stable-window cache policy |
| `gui/textbuf.c`, `.h` | Shared editable text-buffer operations |
| `gui/keychord.h` | Control-key normalization |
| `gui/widget.c` | Basic widget-tree/control infrastructure |
| `gui/widgets.c`, `.h` | Movable clock/calendar/system desktop widgets |
| `gui/notify.c` | Notification store, toasts, history and DND |
| `gui/perf.c`, `perf_stats.c` | Runtime instrumentation, HUD and benchmark statistics |
| `gui/image.c`, `image_bmp.c`, `image_tga.c`, `image_qoi.c` | Image decoding and blitting |
| `gui/resource_cache.c`, `resource_boot.c` | Resource lookup/cache/archive mounting |
| `gui/icon.c`, `.h` | Theme icon and wallpaper resolution |
| `gui/font.c`, `font_roles.c`, `fonts/` | Font selection, metrics, role sizes and generated data |
| `gui/session/common.c` | Shared session-screen elements |
| `gui/session/boot.c` | Graphical startup work/progress |
| `gui/session/login.c` | Login and lock flow |
| `gui/session/signup.c` | New-account flow |
| `gui/session/onboarding.c` | First-run setup |
| `gui/session/power.c` | Session power menu |

### Application support modules

The `app_*.c` files are listed in the application catalog. Their shared logic is split into these smaller units:

| Source/group | Responsibility |
| --- | --- |
| `apps/apps.c` | Shared toolbar dispatch; the old monolithic app body has been split |
| `apps/apps_common.h` | App helpers shared by GUI applications |
| `apps/term_cmds.c`, `.h` | Help/completion command model and typo matching |
| `apps/term_layout.c`, `.h` | Terminal layout/scrollback calculations |
| `apps/calc_engine.c`, `.h` | Calculator arithmetic and formatting |
| `apps/care_syntax.c`, `.h` | Editor/file-preview syntax spans |
| `apps/notes_md.c`, `.h` | Markdown note interpretation |
| `apps/store_model.c`, `.h` | Package manifest/update-state model |
| `apps/settings_index.c`, `.h` | Settings sections and search matching |
| `apps/http_parse.c`, `.h` | HTTP response/header/body/URL helpers |
| `apps/browser_fetch.c`, `.h` | Top-level background network worker |
| `apps/fetch_token.c`, `.h` | Request ownership and stale-result handling |
| `apps/netrate.h` | Counter-delta throughput arithmetic |

### SDK and public headers

`sdk/crt0.S` supplies process startup; `sdk/app.ld` lays out the executable; `sdk/stamp.py` identifies ABI v1; `sdk/care.c` implements small library helpers; `sdk/include/care.h` is the application-facing API. `sdk/examples/` contains `hello.c` and `wc.c`.

`include/kernel.h` collects core subsystem types/APIs; `include/appdb.h`, `native.h`, `elf_image.h` and `heap_types.h` define smaller shared contracts. `include/pure.h` provides host-test adaptations. `include/libc/` is a compatibility header layer for this build, not a promise that all declared facilities have full hosted semantics.

### Outer workspace and historical directories

The supplied workspace has additional material around the main repository:

| Location | How to interpret it |
| --- | --- |
| `../wt/pip/` | Separate Git worktree for Pip work; not part of this checkout's normal source list |
| `../wt-doom/` | Separate DOOM-focused worktree |
| `../CareLang/` | Compiler design material; current custom-kernel interpreter is in `kernel/care_lang.c` |
| `../vendor-src/lexbor/` | Upstream/vendor working source; normal kernel build uses `web/third_party/lexbor/` |
| `web/third_party/quickjs/` | QuickJS-ng JavaScript runtime linked into Weave; see its `CAREOS.md` port notes |
| `web/third_party/musl-math/` | musl 1.2.5 math subset linked into the kernel, with retained copyright notices |
| `../webhost-build/` | Local host-renderer builds and captured pages |
| `../qa/` | Local VM experiments, logs, screenshots and scratch scripts |
| `apps_v9_original/`, `gui_v9_original/`, `gui_backup_v9/` | Historical code backups; not the active Makefile source set |
| `docs/design/careos-v10/*.dc.html` | Design-reference artboards; not built OS screens |

Worktree-only functionality is intentionally not advertised as part of the main custom-kernel image. Inspect that worktree's source/build separately when working on it.

### Pip worktree inventory

The supplied `../wt/pip/` worktree contains actual companion code beyond its design documents. Its own Makefile includes `gui/pip/pip_raster.c`, `pip_art.c`, `pip_brain.c`, `pip_sprite.c`, `pip.c` and `pip_desktop.c`, plus three host-test targets for rasterization, artwork and the pet model.

That worktree contains a per-session pet with a saved `~/.pip` model for signed-in users, an unsaved guest variant, happiness/energy/friendship and time-away accounting, speech bubbles, pat events, perch/roam/nap modes, cursor watching, desktop mouse interaction and session-screen cameos. Its art model defines nine moods: idle, happy, sad, thinking, confused, watching, playing, sleeping and excited. Customization data includes eight colors, nine hats, six outfits, four accessories and six effects.

These are **separate-worktree implementations**, not features compiled by this README's main Makefile. This inventory does not certify that every planned Pip screen, customization control or assistant interaction is complete. The Arch profile's Python `bit-pet` is another distinct implementation.

## Separate Arch Linux profile

The `iso/` directory also contains an **Arch-based CareOS desktop distribution profile**. It shares branding and some language concepts with the custom kernel but is a separate build/runtime.

| Custom-kernel CareOS | Arch profile |
| --- | --- |
| Built with the root Makefile | Built by `iso/build.sh` and `mkarchiso` |
| Own C/assembly kernel | Linux kernel from the package list |
| Own software desktop/window manager | KDE Plasma, SDDM and Linux graphics/input |
| In-kernel Care interpreter | Python `cl` interpreter and REPL |
| Text `.care` package implementation | `carepkg` command backed by pacman |
| PC speaker and limited custom drivers | Linux driver/firmware packages, PipeWire, NetworkManager, BlueZ |
| `careos.iso` at repository root | Archiso output under `out/` |

### Profile contents

The package list includes the Linux/base development environment, GRUB/UEFI tooling, Xorg/KDE Plasma, SDDM, NetworkManager/WPA tools, Firefox, KDE applications, Mesa/Vulkan packages, Linux firmware, libinput, PipeWire/WirePlumber, Bluetooth tools, printing, storage utilities, power tools, Flatpak, Zsh, Python/PyQt6, fonts, Papirus icons, Kvantum, Plymouth and zram configuration.

These are **requested Linux packages**, not custom CareOS kernel drivers. Their presence in a profile is not proof that an Arch ISO has been successfully built or tested on every device.

The overlay also contains:

- `cl`: a Python Care Language interpreter and interactive REPL.
- `carescript-studio`: a separate script-development app.
- `careos-welcome`, `careos-control`, `careos-info`, `careos-help` and `carectl`.
- `careos-update` and a pacman-backed `carepkg` command.
- `careos-install`, plus installer-related configuration.
- `bit-pet`: a PyQt6 transparent desktop pet, separate from the proposed native Pip implementation.
- KDE/SDDM/Plymouth/GRUB branding, wallpaper, icon/sound themes, Konsole appearance, MIME associations and desktop launchers.
- Calamares configuration files and an `archinstall` package entry; configuration files alone do not establish that a complete Calamares install path is available.

### Separate build entry point

The profile is intended for an Arch Linux host with `archiso` installed. Its script expects elevated privileges:

```sh
# Builds the Linux distribution profile, not the freestanding kernel ISO.
sudo bash iso/build.sh
```

The script uses `/tmp/careos-work` as its work directory and removes that work directory before building. The profile specifies x86-64, UEFI GRUB boot mode and a zstd-compressed SquashFS image. This path has different dependencies and validation requirements from `make run`.

## Current limits and unfinished work

CareOS already contains substantial working implementation, but its scope is easier to understand when these boundaries are explicit.

| Area | Current boundary |
| --- | --- |
| CPU architecture | x86-64 only; single-active-CPU scheduler design |
| Physical RAM | Frame bitmap tracks below 4 GiB; kernel heap fixed at 192 MiB |
| Desktop isolation | Built-in apps, renderer and interpreter execute in ring 0 |
| Native ABI | Small bounded console interface; no Linux/Windows binary compatibility |
| Storage | Persisted home subtree, not a fully persistent root; incomplete ext2 reclamation/copy/rename semantics |
| VFS capacity | 128 shared nodes and 16 MiB file-content cap |
| Network | Small IPv4 client stack; QEMU-specific address assignment rather than general DHCP |
| Wi-Fi | Simulated scan/profile UI; no radio driver |
| HTTPS | TLS encryption path with certificate and server Finished verification missing |
| Browser | HTML/CSS plus classic JavaScript, DOM/events/timers and GET forms; incomplete web APIs and no browser sandbox |
| Audio | PC-speaker tones; no PCM/music/media mixer |
| Graphics | CPU rendering; no native GPU acceleration |
| USB/Bluetooth/storage controllers | No custom USB, Bluetooth, AHCI or NVMe stack |
| Power | Emulator ports/reset line; no complete ACPI power/sleep framework |
| Shell utilities | Several legacy commands contain canned data or simplified behavior |
| Packages | Local bundle handling; no online repo/dependency solver or guaranteed system-tree persistence |
| Compiler | Host-built C SDK; Care Language itself remains interpreted |
| Pet/assistant | Native Pip/assistant design material and separate worktree work are not integrated features of this checkout |
| Runtime labels | Some Help/About/`uname`/`/proc` strings lag behind the actual architecture |

Particularly misleading placeholder files are seeded under `/usr/bin`: names such as `gcc`, `python3`, `node`, and `git` can contain the text `ELF binary`. They are not executable implementations of those tools. Similarly, `/proc/meminfo`, `/proc/cpuinfo` and `/proc/version` are seeded text rather than a general live procfs.

The roadmap and design folders describe ambitions beyond these capabilities. Planned hardware abstraction, assistant/Pip work, compiler milestones, and other future platform work should be evaluated against the active Makefile and implementation before being promoted to supported features.

## Troubleshooting

| Symptom | What to inspect |
| --- | --- |
| Make fails immediately in PowerShell | Use a Linux/WSL shell and the expected ELF toolchain; recipes depend on Unix utilities |
| Missing DOOM source/WAD | Verify `doomgeneric/doomgeneric/` and a valid `DOOM1.WAD`; both are excluded from the repository's normal tracked source inventory |
| ISO creation fails | Check GRUB rescue utility/platform modules, xorriso, binutils and Python staging output |
| VM has no graphical framebuffer | Keep `-vga std`, inspect GRUB gfx settings and serial Stage 4 output; missing framebuffer currently halts boot |
| Mouse does not move | Click to capture the relative PS/2 device; avoid USB tablet configurations |
| Hardware acceleration fails | Use the default TCG target; KVM/WHPX requires host support and appropriate configuration |
| Existing disk login differs from README | Credentials are saved on the data disk; bootstrap values apply only to newly seeded records |
| Password rejected during setup | Use at least eight characters with uppercase, lowercase and a digit |
| ext2 mount warning | The default image may be blank; format a new/backed-up image using the matching reserved-tail layout |
| Files disappear after reboot | Check whether they were under `/home`, whether ext2 mounted, and whether the operation has persistent support |
| Native install cannot fit/survive | Prefer ext2; the fallback home store is only about 48 KiB total |
| Native program rejected | Build with the CareOS SDK/stamp, static ELF64 ABI v1; foreign ELF/PE binaries are unsupported |
| Native status 124 | Program exceeded the five-second runner deadline |
| Browser hangs or renders partially | Check serial network diagnostics, fixed response limits, synchronous resources and unsupported web features |
| `ping` prints success but browser fails | Legacy ping output is not reply validation; inspect actual e1000/network errors |
| Missing icons | Run `res`; an absent/empty archive can leave the UI on glyph fallbacks |
| Slow desktop | Use hardware acceleration where available, lower resolution, inspect `perf`, and consider glass/resource cost; extra assigned vCPUs do not add guest SMP |
| File creation fails despite free disk | The shared VFS node pool or kernel heap may be exhausted |
| Help disagrees with behavior | Some in-OS help is historical; compare the actual dispatch/source and this README's caveats |

## Extending CareOS

### Add a built-in GUI application

Use an existing small app as a reference and follow the established dispatch path:

1. Define the app identity/state needed in `gui/gui.h`.
2. Implement the relevant init/draw/key/click/tick/cleanup behavior in `apps/app_<name>.c`.
3. Add the source to the Makefile's compiled source list.
4. Connect lifecycle/input dispatch in the window manager and shared declarations.
5. Add the builtin registry entry in `kernel/appdb.c`.
6. Update launcher mappings, icon lookup, app sizing and any intended dock or `sys_launch` exposure.
7. Use shared UI/font/chrome helpers and keep draw/hit-test geometry consistent.
8. Release owned buffers and avoid holding pointers to windows that can close or be reused.

Built-in apps run in kernel mode. Prefer a native SDK program when the task fits its small console interface and should use user-process isolation.

### Add a native executable

Use `sdk/include/care.h`, compile with `sdk/Makefile`, stage the ELF, rebuild the ISO, and install from `/System/apps`. For new syscalls, update both kernel dispatch and SDK wrappers, validate all user buffers, and exercise the behavior through `tests/run_native.py` or an appropriate integration fixture.

### Add testable logic

Keep deterministic parsing/layout/math/state logic separate from hardware and drawing where practical. Host-testable modules include `include/pure.h`; register their sources through `HT_SRC_<name>` and add the test name to `HOST_TESTS` in the Makefile.

Use host tests for actual behavior rather than merely mirroring implementation. Use VM tests for interrupt/context-switching, persistence and framebuffer effects that a hosted test cannot represent.

### Add a driver or storage feature

Add its source to the build, define a narrow API, initialize it at the appropriate boot stage, and report failures over serial. Preserve device-memory reservations when changing page allocation. Do not reuse disk-tail sectors without updating both the kernel constants and disk-format recipe.

### Change the desktop safely

Prefer theme tokens, font roles, common glyphs and shared geometry over duplicated pixel constants. Invalidate affected image/window/backdrop caches when changing their inputs. A framebuffer write that bypasses `gfx_*` primitives must still report damage. Keep kernel/IRQ code within its no-SSE compilation assumptions unless the save/restore design is updated deliberately.

## Documentation and licensing

### Further reading

| Document | Use |
| --- | --- |
| [`docs/native-apps.md`](docs/native-apps.md) | Native SDK, ABI, examples, limits and integration testing |
| [`docs/graphics-assets.md`](docs/graphics-assets.md) | CRI/CRA formats, icon and wallpaper workflow |
| [`CONTRIBUTING.md`](CONTRIBUTING.md) | Contribution notes; reconcile older instructions with the active build |
| [`CAREOS_OVERVIEW.md`](CAREOS_OVERVIEW.md) | Earlier project overview |
| [`CAREOS_ROADMAP.md`](CAREOS_ROADMAP.md) | Planned work, not a current support matrix |
| [`MIGRATION.md`](MIGRATION.md) | Historical migration guidance |
| [`CHANGES_v5.md`](CHANGES_v5.md), [`CHANGES_v6.md`](CHANGES_v6.md) | Historical change records |
| [`docs/design/careos-v10/README.md`](docs/design/careos-v10/README.md) | Design-reference snapshot and artboards |
| `docs/superpowers/specs/` | Architecture/product design proposals |
| `docs/superpowers/plans/` | Implementation plans and work breakdowns |

Some older documents describe obsolete architecture or intended future capabilities. For exact current behavior, start from the Makefile's source list, public headers and implementation linked above.

### License and third-party components

The project includes a [GPLv3 license file](LICENSE), and many first-party sources identify themselves as GPLv3. The tree also contains separately licensed components and assets, including doomgeneric/DOOM code, Lexbor, stb headers, font files, and icon/theme inputs.

Keep upstream notices with those components and review their individual terms when redistributing builds. **The DOOM WAD is game data, not covered simply by the CareOS source license**, and is explicitly ignored by Git. A bundled font, icon or vendor directory likewise keeps its own applicable license.

CareOS is a system for exploring how an operating system fits together: from a boot header and page tables to a desktop, renderer, files, scripts and independent native programs. The source map and limitations above are intended to make that exploration reproducible and honest about what the current image can do.
