# CareOS VMSVGA graphics driver — design

Date: 2026-11-03. Status: draft for owner approval.

## Intent and why

The owner wants CareOS to use a real GPU path instead of everything being CPU
work, and wants that plumbing done now so later ideas (3D, a compositor, DOOM
on the GPU) can plug into it without another foundation project.

The owner runs CareOS in VirtualBox on Windows with an RTX 5060 Ti. VirtualBox
on a Windows host cannot pass a physical GPU through to a guest, so a driver
for the physical card has nothing to talk to. The reachable GPU path is the
virtual **VMSVGA** adapter (PCI 15AD:0405): the guest talks SVGA commands, the
host renders them on the RTX. A real-NVIDIA bare-metal driver was considered
and set aside (new Blackwell chip, signed GSP firmware, undocumented). It is a
non-goal here.

## Current state (verified in the tree)

- Display: linear framebuffer from GRUB multiboot2 (`kernel/kernel.c`), falling
  back to Bochs VBE ports 0x1CE/0x1CF (`kernel/kernel.c` ~line 443).
- Rendering: everything draws into a CPU backbuffer; `gfx_flip()` in
  `gui/gfx.c` copies dirty rects into the framebuffer via `blit_copy_rows`.
- `drivers/pci.c` enumerates PCI devices (`pci_find_device(vendor, device)`).
- The VM is named `CareOS`: `graphicscontroller=vboxvga`, `vram=32`,
  `accelerate3d=off`, BIOS firmware. Switching to `vmsvga` is a VBoxManage
  setting change.
- Existing QA: QEMU headless harness (`tools/qa/`, `tools/qemu-shot.ps1`,
  `qa/` scripts) and `tools/qa/perf-bench.sh`, plus `gui/perf.c`.
  Known: a pre-existing boot reboot loop under QEMU TCG (see project notes).

## Goals

1. A VMSVGA driver in `drivers/` that detects the device, initialises the
   register interface and command FIFO, sets modes, and reports capabilities.
2. **Phase 1 (2D):** dirty-rect updates (`UPDATE`), GPU rect copy
   (`RECT_COPY`) and fills where they are a measured win, hardware cursor,
   live resolution change when the VM window is resized.
3. Integrate through `gfx_flip()` so the existing desktop benefits without a
   GUI rewrite.
4. A small public API (names are the builder's call; sketch: `gpu_init`,
   `gpu_update_rect`, `gpu_copy_rect`, `gpu_set_cursor`, `gpu_set_mode`,
   `gpu_caps`).
5. **Phase 2 (3D) is out of this build, but Phase 1 must not block it:** the
   FIFO, fence/sync, and guest-memory-region (GMR) plumbing should be shaped so
   the SVGA3D command set can be added on top later.

## Non-goals

- A driver for the physical NVIDIA/AMD/Intel GPU or bare-metal boot support.
- Implementing SVGA3D, shaders, surfaces, or `accelerate3d` in this build.
- Rewriting the GUI, window manager, or any app.
- Replacing the GRUB/VBE framebuffer path.

## Anti-goals (failure even if it technically works)

- Breaking anything that works today (boot, login, desktop, apps, browser,
  DOOM, serial logging).
- Being laggier than the raw CPU path. The owner's words: a failure "if it is
  more laggy than just raw CPU usage".

## Hard constraints

- **Fallback is mandatory.** No VMSVGA device found, init failure, or a
  failed timing gate => the kernel continues on the existing framebuffer
  path, unchanged. A VM left on `vboxvga` must behave exactly as today.
- **Performance gate.** Before the GPU path becomes the default it must be
  measured against the current path with the existing perf tooling
  (`gui/perf.c`, `tools/qa/perf-bench.sh`) at the VM's real resolution. The GPU
  path ships enabled only if frame/flip time and input-to-screen latency are
  no worse than baseline. Otherwise it ships off-by-default behind a switch
  and the finding is reported.
- C, freestanding, 64-bit kernel (`-m64`, `-mno-sse2` for kernel code), matching the style of `drivers/pci.c` and
  `drivers/vesa.c`. No new dependencies.
- Respect the repo's known fragility: heavy scratch work goes on D:, not C: or
  WSL `/tmp`; build via WSL `make` (see project memory notes).

## Decided by the owner

- Target: VirtualBox VMSVGA, not the physical card.
- 2D first, 3D later; both are wanted eventually.
- Must not break existing behaviour and must not be laggier than CPU.
- The builder may change the `CareOS` VM in place: graphics controller to
  `vmsvga` and video memory raised to 64-128 MB. Original values
  (`vboxvga`, `vram=32`, `accelerate3d=off`) are recorded here for a one-line
  revert. (Owner approved, 2026-11-03.)

## Left to the builder (my guesses, reversible)

- **Phase 0 spike:** before committing to the full driver, a throwaway
  measurement of VMSVGA `UPDATE`-based presentation vs. current vboxvga to
  learn whether the win is real. Important honesty note: the guest still
  writes pixels into VRAM with the CPU, so the expected gain is host-side
  update granularity, GPU copies, cursor, and resize, not magic. The spike
  decides whether `RECT_COPY`/fills are worth using.
- Test environment: QEMU `-vga vmware` (same device model) for the headless
  harness, then final confirmation on VirtualBox with the VM set to `vmsvga`.
  I will make the VBoxManage change only after the owner agrees, and will keep
  the ability to revert to `vboxvga`.
- Mode selection, polling vs. interrupts for FIFO sync, file layout, and the
  exact API names.

## Builder-check resolutions (my calls, marked as such)

- **Measuring the gate (my call):** guest-side flip time alone is misleading,
  because `UPDATE` only queues work. The plan must include building a
  trustworthy measurement first: guest `gui/perf.c` numbers plus host-side
  evidence from headless `VBoxManage controlvm screenshotpng` captures taken
  against an on-screen frame counter or marker. "No worse" means the median of
  at least 5 runs per path is within 5% of baseline or better. Phase 0 cannot
  give a verdict without this instrument.
- **Test loop (my call):** VirtualBox runs headless from this machine
  (`VBoxManage` is installed; the VM `CareOS` exists), so the performance
  verdict and cursor/resize checks run on VirtualBox directly. QEMU
  `-vga vmware` is a convenience for fast iteration only and is not the
  verdict, because its VMSVGA differs from VirtualBox's. If QEMU cannot reach
  the desktop (known TCG reboot loop), the QEMU step is skipped, not fixed.
- **Target and features (my call):** VirtualBox VMSVGA is the target. QEMU/VMware
  compatibility is a bonus. Every feature (`RECT_COPY`, cursor, GMR) is gated
  on the capability bits the device reports, with a defined fallback to the
  plain framebuffer path per feature.
- **Live resize (my call):** the plan must first check whether the GUI has a
  runtime-size path. If it does not, resize becomes a stretch goal behind a
  small scoped hook, not a GUI rewrite.
- **Sync and the off switch (my call):** polling for FIFO sync; the off switch
  is a runtime setting with a safe compiled-in default, using whatever config
  mechanism `kernel/settings.c` already provides.

## Verification

- Boots to desktop on `vboxvga` (fallback) and on `vmsvga` (new path); serial
  log states which path was chosen and why.
- Perf comparison table (baseline vs. GPU path) recorded in the repo.
- Resize the VM window => CareOS resolution follows; cursor stays smooth.
- Existing QA scripts still pass.
