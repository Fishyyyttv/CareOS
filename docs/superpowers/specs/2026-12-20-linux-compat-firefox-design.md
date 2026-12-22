# CareOS Linux compatibility layer, with Firefox as the default browser

Date: 2026-12-20. Branch `feat/linux` (worktree `D:\careos_work\linux`), cut from `feat/editing` 0b0e772 (GitHub main + one commit).

## Intent

CareOS is the owner's own operating system. It takes a lot of inspiration from Linux, but it is not and must not become a Linux distribution: the kernel, shell, desktop, Files, Settings and the built-in apps stay CareOS-native.

The owner wants two things that CareOS's own browser engine (Weave: lexbor + QuickJS, `web/`) cannot realistically reach:

1. A browser that renders real web pages across the whole internet and works with every framework.
2. Later, running real desktop apps such as Discord, Spotify, Figma and the Claude desktop app, none of which will ever ship a CareOS build.

All of those ship Linux x86-64 builds. So CareOS will learn to run **unmodified Linux programs as guests**, and the first guest is **Firefox, made the default browser**. Weave stays as the built-in fallback.

## Goals

- The CareOS kernel runs unmodified x86-64 Linux ELF programs (static and dynamically linked against glibc), alongside native CareOS programs.
- Firefox (unmodified Linux build) runs on CareOS, shows as a normal CareOS window (CareOS frame/title bar, Shelf entry, focus, resize), browses real HTTPS sites with keyboard, mouse, scrolling and typing.
- Firefox is **built into the CareOS disk set**: it ships on a second disk, `careos-linux.img`, so it works on first boot, offline, with no download step (see section 3 for why a second disk).
- Opening "the browser" from anywhere in CareOS (Shelf, links from other apps, file associations for .html) opens Firefox. If Firefox is missing or fails to start, Weave opens instead.
- The kernel upgrades this forces (threads, memory-mapped files, disk-backed on-demand files, more processes/fds) are designed as CareOS features, not Linux-only hacks, so native programs can use them later.

## Non-goals (this project)

- Downloading/installing Linux apps from the internet (Discord, Spotify, ...). That is the next project; it reuses this layer. Do not build an installer now.
- GPU acceleration. Firefox renders in software (WebRender software / basic compositor).
- Video/audio playback in Firefox. Sound is a later phase (see Phases); pages work silently until then.
- Running Linux GUI apps through X11. Only Wayland clients are supported. (X11 libraries must still be *present* because libxul links them, but no X server runs.)
- Moving native CareOS programs or the existing in-memory VFS onto the new file layer.
- Running Windows programs.
- Firefox's own security sandbox (seccomp, user namespaces) in the first version. It is turned off via environment/prefs; CareOS-side isolation of the guest is the boundary. Revisit after it works.
- Multicore scheduling of user programs. Firefox runs on one CPU first; spreading tasks across the APs is a later performance phase.

## Anti-goals (would be failure even if it technically works)

- CareOS looking or feeling like a Linux distro: a Linux file tree in the user's Files view, a Linux terminal as the main shell, Linux-style settings files the user must edit, a Linux boot. The Linux guest world lives in its own corner (`/linux`), hidden from normal browsing in Files.
- Embedding a Linux kernel (VM approach) — explicitly rejected, see Approaches.
- Breaking native CareOS programs, the CareOS ABI (`sdk/include/careos_abi.h`, INT 0x80), or the existing apps while adding this.
- Teaching the engine or Firefox to defeat bot checks (Cloudflare etc.). Out of bounds, as before.

## Approaches considered

**A. Linux "personality" in the CareOS kernel (chosen).** Linux programs enter the kernel with the `syscall` instruction; CareOS programs use `int 0x80`. The kernel enables `syscall` (EFER.SCE, STAR/LSTAR/FMASK) and routes it to a new translation layer `kernel/linux/`, which implements Linux system calls on top of CareOS kernel objects (tasks, files, sockets, windows). Same idea as WSL1, FreeBSD's linuxulator, Fuchsia's Starnix. Everything stays CareOS code, no Linux kernel anywhere, near-native speed; the forced kernel upgrades benefit CareOS itself. Cost: the most original kernel work; every Linux behaviour Firefox relies on must be implemented.

**B. Hidden Linux VM (rejected).** A CareOS hypervisor runs a small real Linux kernel and forwards its windows (WSL2 / ChromeOS Crostini). Rejected: puts an actual Linux kernel inside CareOS (against the owner's wish), doubles memory, needs nested VT-x in VirtualBox (unreliable on the owner's machine) and is untestable under QEMU TCG. Fallback only if A stalls irrecoverably.

**C. User-space Linux runner (rejected).** A native CareOS program loads the Linux ELF and services its syscalls itself (gVisor-style). Every syscall takes a slow detour, and the kernel still needs the same threads/mmap upgrades underneath, so it saves little.

## Where CareOS is today (what the layer has to stand on)

Verified in the tree at 0b0e772:

- **User programs:** `kernel/elf.c` loads static ET_EXEC only, into one fixed window: `USER_CODE_BASE` 0x80_0000_0000, 1 GB code/data, stack right after (`include/kernel.h:454`). Native programs run with a 5 s budget (`kernel/native.c`) — they are short CLI tools. All GUI apps are compiled into the kernel (`apps/`, `gui/`); there is no user-space windowing API.
- **Syscalls:** 28 CareOS calls via `int 0x80` (`kernel/syscall.c`, `sdk/include/careos_abi.h`), plus UI calls 32..38 (`kernel/syscall_ui.c`) and multiplexed IPC (`kernel/ipc.c`: pipes, local sockets, spawn). `syscall`/`sysret` is not enabled.
- **Tasks:** `MAX_TASKS 32`, one address space (`cr3`) per task, no threads sharing an address space, no fork/exec/wait in the Linux sense. FPU state saved with `fxsave` (SSE only; CR4.OSXSAVE is not set, so CPUID tells programs AVX is unavailable — keep it that way for now). FS base is not saved per task.
- **Scheduler:** preemptive on the BSP only; SMP (`make SMP=1`) only offloads kernel jobs to APs.
- **Memory:** physical frame bitmap for 0–4 GiB only (`kernel/paging.c`, identity map with 2 MB pages), minus the PCI hole; kernel heap is a static 768 MB array. In a 4 GB VM that leaves roughly 2 GB of frames for programs. No demand paging, no copy-on-write, no file-backed mappings.
- **Files:** the VFS (`kernel/vfs.c`) holds every file's whole contents on the kernel heap: 448 files + 64 dirs total, 16 MB per file, 32 children per directory, `u32` sizes and offsets. ext2 (`kernel/ext2.c`, 1 KB blocks, journal) is underneath with an inode/block API. Disk image `careos.img` is made by the Makefile (`mkfs.ext2`, Makefile:662).
- **FDs:** 32 per process (`FD_MAX`).
- **Network:** in-kernel TCP/IP + TLS (`net/`); one global network lock; concurrent HTTP exchanges were seen to stall `net/tls.c` (Weave keeps module prefetch off for this reason).

Firefox's minimum needs (Debian `firefox-esr` or Mozilla's build): ~150 Linux syscalls; ~60 threads; several processes (parent + content + socket/utility processes) started with `clone`/`posix_spawn`; `mmap` of 100+ MB shared libraries (libxul ≈ 130 MB); huge virtual reservations (wasm/JS reserve GBs of address space); W^X toggling for the JIT (`mprotect`); signals with alternate stacks (SpiderMonkey uses SIGSEGV handlers); futex; epoll/poll; eventfd; Unix domain sockets with fd passing (SCM_RIGHTS); shared memory (memfd/`/dev/shm`); `/proc/self/*`; TLS via `arch_prctl(ARCH_SET_FS)`; getrandom; clock_gettime; hundreds of files and many symlinks; fontconfig and fonts; a Wayland display. Roughly 1.5–2.5 GB RAM in practice.

## Design

### 1. Entry and personality

- Each task gets a **personality**: `CAREOS` or `LINUX`, set at exec from the ELF (the CareOS SDK stamps its binaries with `CARE\x01` in `e_ident[8..12]`, `sdk/stamp.py`; any other x86-64 ELF is Linux). A Linux task that executes `int 0x80` and a CareOS task that executes `syscall` both get killed with a clear log line.
- `syscall` is enabled; its entry stub switches to the task's kernel stack (needs per-CPU kernel-stack pointer / `swapgs`), saves user registers, and calls `linux_syscall(nr, args...)`. Return via `sysretq` (with the canonical-RIP check) or `iretq` when the frame was changed (signals, exec).
- Errors returned the Linux way (`-errno`, Linux errno numbers). Unimplemented calls return `-ENOSYS` and are logged once per number to serial (`[linux] unimplemented syscall N (name) from <prog>`), which is how phases find their next work.

### 2. Kernel upgrades (CareOS features, used first by Linux)

- **Address spaces (`vm` objects):** a task's user memory becomes a list of regions (start, length, protection, backing: anonymous / file+offset / shared object) over the full lower half (up to 128 TiB). Demand paging from the page-fault handler; zero-fill on first touch; `mmap/munmap/mprotect/mremap/madvise(DONTNEED)/brk`. Copy-on-write for `fork`. The existing fixed 1 GB layout stays valid for CareOS SDK programs (they simply get one region).
- **Threads:** several tasks may share one address space and file table (`clone` flags `CLONE_VM|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SETTLS|CLONE_*TID`). Task = thread; a **process** object groups threads (pid = tgid). Per-thread FS base saved/restored on switch.
- **Limits:** tasks/threads allocated dynamically (target ≥ 1024), fds per process ≥ 1024, both growable.
- **Futex:** wait/wake (+ bitset and requeue variants glibc uses) keyed by (address space, address) or physical page for shared.
- **Files read from disk on demand:** a new disk-backed file layer — inode cache + **page cache** over ext2 — that serves file reads and `mmap` of files from 4 KB pages without loading whole files onto the heap, with 64-bit sizes/offsets, unlimited files, real symlinks and hard links. The Linux personality uses it exclusively. Native CareOS VFS is untouched in this project.
- **Memory beyond 4 GiB:** the frame allocator and kernel mappings should cover all RAM the firmware reports, so a 6–8 GB VM gives Firefox room. Required if testing shows 4 GB VMs cannot fit Firefox; otherwise a later phase (builder's call after measuring).

### 3. The Linux guest world (`/linux`)

- **Where it lives (decided):** a second ext2 disk, `careos-linux.img`, attached next to the existing data disk `careos.img`. Reasons, from the tree: CareOS boots from `careos.iso` with the kernel and apps as GRUB modules (GRUB loads ISO modules into RAM, so 600 MB cannot go there); `careos.img` holds user data (`/home` bridged to ext2 in `kernel/vfs.c`, settings, user database, logs in reserved sectors), and `make all` only `truncate`s it — pre-filling it means `format-disk`, which wipes users. A separate disk never touches user data, existing VMs just get one more disk attached, and updating Firefox later means replacing that one disk. The kernel finds it by ext2 volume label `CareOS-Linux` on any detected storage device (ATA/AHCI/NVMe/virtio) and mounts it read-write at `/linux` (writable so `/linux/etc` changes and Firefox's profile live there). Missing disk = Linux programs unavailable, browser falls back to Weave. The ext2 driver currently assumes a single mounted volume: it must support two.
- The QA scripts (`qa/`, `tools/qemu-*.ps1`, the VirtualBox drive scripts) attach both disks.
- On disk: `/linux` is the guest root, a normal Debian-shaped tree (`/linux/usr/lib/x86_64-linux-gnu`, `/linux/etc`, ...). Linux tasks see `/linux` as `/` (a per-process root, like chroot).
- Mounted into the guest view, synthesized by the kernel:
  - `/home/<user>` → a guest-private home on the Linux disk (`/linux/home/<user>`), holding Firefox's profile (`.mozilla`: thousands of files, sqlite+WAL, files >16 MB — beyond what the native in-memory VFS can hold).
  - `/home/<user>/Downloads` → bridged to the CareOS user's real `~/Downloads` through the native VFS, so downloads appear in Files. Known limitation: the native VFS caps files at 16 MB and 448 files total, so larger downloads are written to the Linux disk instead (`/linux/home/<user>/Downloads/large/`) and a CareOS notification says where. Raising the native VFS limits is a separate follow-up project.
  - `/tmp`, `/dev/shm`, `/run/user/<uid>` (XDG_RUNTIME_DIR) → in-memory.
  - `/dev`: null, zero, full, random, urandom, tty, pts as needed.
  - `/proc`: self (exe, maps, fd/, status, stat, cmdline, environ), cpuinfo, meminfo, stat, uptime, sys/kernel bits glibc/Firefox read. `/sys`: the minimum (cpu count, `devices/system/cpu/online`).
  - `/etc/resolv.conf` generated from CareOS's DHCP DNS; `/etc/passwd`, `/etc/group`, `/etc/hostname`, `/etc/machine-id` generated from CareOS users.
- Files hides `/linux` from normal browsing (shown only with "show system files").
- Built by an **opt-in** step, `make linux-root` → `careos-linux.img` (plain `make` stays fast and offline). Downloads and the built image are cached on D: (`D:\careos_work\linux-root\`), never on C:.
- Contents come from **official Debian packages** (stable, amd64): `firefox-esr` and its full dependency closure, plus `fonts-dejavu-core`/`fonts-noto-core`, `fontconfig`, `ca-certificates`, `libgtk-3-0` and friends. Built on the host (WSL) by a new script `tools/linux-root/build.sh` that resolves dependencies from Debian's package index, extracts the `.deb`s (no maintainer scripts run), applies a small CareOS overlay (prefs, env, fontconfig cache generated on the host) and writes the tree into `careos-linux.img`. Exact Debian release and package list are the builder's call; the script must be reproducible (pinned versions recorded in a lockfile in the repo).
- `careos-linux.img` is formatted with 4 KB blocks (it is a new disk, so the 1 KB choice of `careos.img` does not bind it); size ~1.5 GB to leave room for the profile and updates. The ext2 driver must handle 4 KB blocks (check and fix if it assumes 1 KB).

### 4. Display: a Wayland bridge in the CareOS GUI

- The CareOS GUI (in-kernel, `gui/`) runs a minimal **Wayland compositor** listening on the guest socket `/run/user/<uid>/wayland-0`. Each `xdg_toplevel` becomes a normal CareOS window (`gui/wm.c`): CareOS frame and title, Shelf entry, focus, move, resize (resize sends `xdg_toplevel.configure`), close (sends `close`), minimize/maximize, content scale (CareOS `cscale`) for fractional scaling later.
- Globals for version 1: `wl_compositor`, `wl_subcompositor`, `wl_shm` (buffers in memfd/shm shared memory — the compositor maps the same physical pages), `wl_output`, `xdg_wm_base` (toplevel + popup for menus/dropdowns), `wl_seat` (pointer, keyboard with an xkb keymap file sent by fd, generated from CareOS's keyboard layout `kernel/kbd_layout.c`), `wl_data_device_manager` (clipboard ↔ CareOS clipboard), `zxdg_decoration_manager_v1`/`org_kde_kwin_server_decoration` to request server-side decorations where the toolkit honours them. Firefox draws its tabs in its own title area; CareOS frame stays around it. Builder decides how to look when the client insists on drawing its own decorations (e.g. hide CareOS title text, keep frame).
- Damage-based blit of the client buffer into the window surface, then normal CareOS compositing. Cursor shapes from `wl_pointer.set_cursor` or CareOS cursors.

### 5. Firefox as the default browser

- A launcher (`apps/` side) starts `/usr/lib/firefox-esr/firefox-esr` as a Linux process with environment: `MOZ_ENABLE_WAYLAND=1`, `GDK_BACKEND=wayland`, `XDG_RUNTIME_DIR`, `HOME`, `LANG`, `MOZ_DISABLE_CONTENT_SANDBOX=1` (+ the other sandbox/crash-reporter disables: `MOZ_DISABLE_GMP_SANDBOX`, `MOZ_DISABLE_SOCKET_PROCESS_SANDBOX`, `MOZ_CRASHREPORTER_DISABLE=1`), software rendering prefs. A shipped `policies.json`/prefs file disables update checks, telemetry and default-browser nags, and sets the CareOS start page.
- "Open browser" / "open URL" everywhere in CareOS goes through one function that launches (or messages an already-running) Firefox with the URL; if Firefox is absent or exits within a few seconds of start, it opens the URL in Weave and logs why. A Settings switch lets the user pick Weave as the default.
- One Firefox instance; later URLs are passed to it (Firefox's own remote mechanism over its D-Bus-less fallback, or by launching `firefox-esr <url>` which forwards to the running instance — builder verifies which works without D-Bus).

### 6. Network for guests

- Linux sockets map onto CareOS's TCP/IP stack: `AF_INET`/`AF_INET6` TCP and UDP, `AF_UNIX` stream/datagram/seqpacket with `SCM_RIGHTS` and `SCM_CREDENTIALS`, socketpair, non-blocking + epoll readiness. Firefox does its own TLS (NSS), so only plain TCP is needed from the kernel.
- The stack must carry dozens of concurrent connections without the stalls seen in `net/tls.c` with concurrent Weave requests. Fixing the global network lock / concurrency is in scope when it blocks Firefox.

### 7. Sound (later phase within this project)

Firefox's audio library (cubeb) talks PulseAudio or ALSA. Plan: a small PulseAudio-protocol server inside CareOS (native protocol over the guest Unix socket `/run/user/<uid>/pulse/native`), feeding the CareOS mixer (`kernel/audio.c`, mixer). Builder may choose ALSA instead if simpler. Comes after Firefox browses silently.

## Phases (each ends with something visible)

1. **Linux hello.** `syscall` entry, personality, Linux ELF loading (static + `ET_DYN`/PIE, auxv, AT_RANDOM, initial stack), write/exit/brk/mmap(anon)/arch_prctl. A static musl/glibc "hello" and static busybox `sh` run from the CareOS terminal (`linux /linux/bin/busybox sh`). **Done Dec 20 (branch feat/linux):** glibc static-pie programs and busybox applets (echo, ls, cat, sh -c, wc) run from the terminal as `linux busybox …`; files come read-only from the CareOS VFS until phase 3 adds `/linux`; busybox is built static-pie from Ubuntu source by `tests/linux/get_busybox.sh`.
2. **Real processes.** vm regions + demand paging + COW fork, exec, wait4, threads via clone, futex, signals (rt_sigaction/procmask/return, sigaltstack, SIGSEGV delivery), pipes, poll/epoll/eventfd, dynamic task/fd limits. Dynamic glibc programs run (`ld-linux-x86-64.so.2`); busybox shell pipelines work; a pthreads stress test passes. **Done Dec 21 (branch feat/linux):** demand-paged address spaces with refcounted frames and COW fork; execve, wait4/waitid and zombies; signals with handlers, masks, sigaltstack and sigreturn; threads through clone with futexes and robust lists; 512 tasks, 1024 fds and 8192 mappings per process; pipes, poll/select/epoll, eventfd and sleeps; busybox `sh -c` pipelines; dynamically linked glibc 2.39 programs through `ld-linux`, with WSL's ld-linux/libc/libm in `/System/linux/lib` until phase 3's `/linux` root, and file-backed private mmap. 300 threads and a 1 MiB pipe transfer run in the selftest (`qa/linux/check.sh`).
3. **Disk-backed files + guest root.** Page cache over ext2, mmap of files, symlinks, 64-bit offsets, `/linux` root, synthesized /proc /dev /sys /etc, getdents64, stat family, openat family, fcntl. `tools/linux-root/build.sh` produces a root with coreutils + Python from Debian; `python3 -c "print('hi')"` runs. **Done Dec 21 (branch feat/linux):** a second ext2 disk (`careos-linux.img`, label CareOS-Linux, Debian trixie) is the guest `/`, read through a block cache and a page cache; CareOS's own files appear at `/careos`. A guest VFS with mounts, symlinks and `..`; exec and mmap map page-cache frames (shared, copy-on-write); tmpfs at /tmp, /run, /dev/shm, /home and /root with full write support; synthesized /dev, /proc, /sys and CareOS's /etc files. Debian's bash, coreutils, sha256sum and python3 (json, os, re, hashlib) run unmodified, except python3.13: Debian builds it at a fixed address below CareOS's user space, so the disk carries a small position-independent launcher that runs the same interpreter from Debian's libpython3.13.
4. **Sockets.** AF_UNIX (with fd passing), AF_INET/6 TCP+UDP, DNS via generated resolv.conf. `curl https://example.com` (Debian curl) works. **Done Dec 21 (branch feat/linux):** a TCP/UDP engine of its own (`net/inet.c`: windows, retransmission, reordering, congestion control; tested on the host over a lossy link) beside CareOS's native stack, on the same adapter and address; AF_UNIX stream/datagram/seqpacket with SCM_RIGHTS and SCM_CREDENTIALS; edge-triggered epoll. Debian's curl (HTTP/2) and Python's urllib work over https with the real CA bundle, and a wrong certificate is refused. Not there: IPv6 and netlink answer EAFNOSUPPORT, which programs take as "no IPv6 here".
5. **Wayland bridge.** Compositor in the CareOS GUI; a simple Wayland client (`weston-simple-shm`, then GTK3 `gtk3-demo`) shows as a CareOS window with working mouse/keyboard/resize. **Done Dec 21 (branch feat/linux):** a compositor core of CareOS's own (`gui/wl/`, no libwayland) in the desktop's task; `weston-simple-shm`, `gtk3-demo` and `gtk3-widget-factory` run as CareOS windows with menus, clipboard text, own pointers, resize, snap, fullscreen and close; programs go on in the background and end at log-out; Linux programs with a .desktop file appear in Home, search and the Shelf with their names and icons. Checked in QEMU only (`qa/linux/wl.sh`). Open: drag and drop between programs, Shelf pinning, inotify, sound; the Linux disk is read-only and its page cache never evicts (both needed before Firefox).
6. **Firefox.** Firefox ESR in the image; launches, browses Wikipedia, YouTube page (no sound), GitHub, a Next.js and a Vite site; typing, scrolling, tabs, downloads to ~/Downloads, profile persists across reboot. **Done Dec 21 (branch feat/linux):** home folders on the Linux disk with a journal (power cut, full disk and a failed write tested), downloads shown in CareOS, one message bus per login, a helper process ends when memory runs out. In QEMU with KVM and 4 GB: window after 5-6 s (2.4 s the second time), Wikipedia scrolls at 37-45 pictures a second, YouTube plays at 42-48 without sound. Not tried in VirtualBox yet (the gate of phase 7).
7. **Default browser.** Gate (decided): Firefox becomes the default only when, in VirtualBox with real input and 4 GB RAM, it cold-starts to a usable window in ≤ 15 s and scrolls a long page (Wikipedia article) at ≈ 30 fps. If it misses, phase 9 (performance) runs before phase 7 and Weave stays the default meanwhile; VMs may be given more than 4 GB if that is what it takes. Then: CareOS browser entry points route to Firefox with Weave fallback; Settings switch; Files hides `/linux`. **Done Dec 21 (branch feat/linux):** gate passed in VirtualBox 7.2, 4 GB, 2 processors, with VirtualBox's own mouse and keyboard: window 12 s after the click on the Shelf, 33–37 pictures a second with a real wheel (45–48 injected). `gui/webopen.c` is the one way to open the browser, an address or a page; `gui/weburl.c` makes addresses; fallback to CareOS's browser when Firefox is missing, ends, or shows no window in 90 s; Settings > Default apps. Tests: `qa/linux/desk/br_*.txt`, `py qa/linux/vbox.py real`.
8. **Sound.** Firefox audio plays through the CareOS mixer (YouTube with sound). *Done 2026-12-21: `kernel/linux/pulse.c` speaks PulseAudio (playback only, no microphone yet); light sleepers go first in the scheduler.*
8a. **Apps, files and administrator rights** (asked for by the user on Dec 21, done Dec 22, branch feat/linux):
   - `care <command>` and `sudo <command>` run with administrator rights after the user's password; `care script.care` still runs a script. `care install/remove/search/list/update` (also `apt`, `apt-get`, `dpkg -i`) is the app installer, `/usr/lib/careos/care-apps` on the Linux disk: makers' own packages (Discord, Spotify, Claude, VS Code, Chrome, Signal), Debian trixie, an https address or a `.deb`, which Files opens too. It installs into `/apps`, shown merged over the read-only `/`.
   - "Choose file", "Save" and drag and drop in Linux programs use CareOS's own files; screenshots are PNG.
   - An app's own addresses (`claude://...`) open the app, from Firefox as well.
   - Seen running in QEMU: Discord, Spotify and Claude up to their sign-in pages. Not there: packages other than `.deb`, X11-only programs, the microphone, the programs' own sandboxes.
9. **Performance (if needed).** Multicore scheduling of user threads; RAM beyond 4 GiB; network concurrency.

## Testing

- Host-side unit tests where code is pure (ELF/auxv builder, vm region math, futex table, Wayland wire parser) in the existing host-test setup (`build_host_tests.sh`).
- In-guest: a `tests/linux/` suite of small Linux test programs (built in WSL with gcc, static and dynamic) covering each syscall group, run by a CareOS command and reporting over serial; run under QEMU (`qa/` harness) per phase. Optionally a subset of the Linux Test Project (LTP) syscall tests from phase 2 on.
- Real-speed checks in VirtualBox with real keystrokes (lesson from the ChatGPT work: auto-driven probes hide slowness). VM RAM 4 GB on D:; if VirtualBox cannot allocate it (Windows commit charge, C: full), test under QEMU/KVM in WSL instead.
- Every phase must keep native apps, Weave and the existing QA scenarios working.

## Constraints

- Freestanding C kernel built in WSL (`make`); no Linux kernel code copied in (GPL, and against the intent). Reading Linux/musl/Starnix/FreeBSD documentation and man pages for semantics is fine.
- Decisions in this document marked "decided" were the author's calls, delegated by the owner ("do whatever you think is right for this project").
- Debian packages are redistributed inside the image: keep their copyright files under `/linux/usr/share/doc`, and record sources in the lockfile.
- C: drive is nearly full: all build products, Debian downloads and VM files live on D:.
- Commits on this branch use the owner's GitHub identity, no Claude trailers.

## Left to the builder

- Exact Debian release, package closure and how the extraction tool is written.
- Internal data structures (region tree vs list, page-cache eviction policy, task allocation).
- Which syscalls to add beyond what each phase's test programs and Firefox's `-ENOSYS` log demand.
- How the Wayland compositor is threaded within the GUI, and how client-drawn decorations coexist with the CareOS frame.
- Whether RAM >4 GiB is needed for phase 6.
- PulseAudio vs ALSA for sound.
