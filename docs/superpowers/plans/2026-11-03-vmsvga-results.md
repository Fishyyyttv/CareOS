# VMSVGA Phase 0 results (2026-11-03)

Test rig: VirtualBox 7.2.0, dedicated VM `CareOS-gpu-test` (2 vCPU, 4 GB, 1920x1080x32),
Windows host with RTX 5060 Ti. CPU path = `vboxvga` + `bench-cpu.iso`; GPU path = `vmsvga` + `bench-gpu.iso`
(`GPU_PRESENT=1`). 5 runs each of the deterministic 10 s compositor bench; host side sampled by
`VBoxManage controlvm screenshotpng` during the bench. Raw rows: `2026-11-03-vmsvga-bench-raw.csv`.

| path | median fps | median p95 ms | median flip mean us | median flip worst us | median distinct host frames |
|---|---|---|---|---|---|
| cpu | 53 | 20 | 15632 | 20308 | 22 |
| gpu | 53 | 19 | 14437 | 17444 | 22 |

**Verdict: GO.** The gate is "no worse than baseline (within 5%) on flip time and on host-observed
updates": fps equal, p95 1 ms better, mean flip 8% faster, host sees every frame (22/22) on both paths.

**What this does and does not show (honest read):**
- It is not a speedup in any way a user would feel. Mean flip is ~15 ms on BOTH paths because the cost is the
  CPU copying 1920x1080x4 bytes into VRAM, which the UPDATE command does not remove; it only tells the host
  which rectangles changed. Frame pacing is therefore unchanged (~53 fps).
- A real win needs the guest to render into ordinary cached memory and have the host pull it (guest memory
  regions + screen objects, `BLIT_GMRFB_TO_SCREEN`). That is the natural next step and shares this plumbing,
  but it is bigger than Phase 1 as written.
- Input-to-screen latency was not measured directly; host-observed distinct-frame count is the proxy.

**Bug found on the way:** the first run showed 2 of 32 host frames. Cause: VirtualBox reports
`EXTENDED_FIFO`, so FIFO words `[0, SVGA_REG_MEM_REGS)` belong to the device; the driver started commands at
byte 16 and the host overwrote them. Fixed by setting `MIN = MEM_REGS*4` (1164 bytes on VirtualBox 7.2).

## Follow-up findings (Task 9)

- **The host refreshes without us.** CPU-present build on the `vmsvga` controller (driver up, zero UPDATE
  commands sent): 21-22 of 22 distinct host frames, fps 53, flip mean ~14.5 ms. VirtualBox's VMSVGA polls VRAM,
  so the UPDATE path is functionally optional on this host and gives no speedup. A build with no driver at all
  (the owner's existing ISO) also displays correctly on `vmsvga`.
- **Fallbacks verified:** new ISO on `vboxvga` (VirtualBox) and `-vga std` (QEMU) print
  `[gpu] fallback: no device` and reach the desktop; `-vga vmware` (QEMU) and `vmsvga` (VirtualBox) print
  `[gpu] vmsvga ok`. All 34 host unit tests pass.
- **The `CareOS` VM was not modified.** Measurements used a separate `CareOS-gpu-test` VM. Switching your VM is
  `VBoxManage modifyvm CareOS --graphicscontroller vmsvga --vram 128` (revert:
  `--graphicscontroller vboxvga --vram 32`), but it brings no gain until the GMR work below exists.

## Deferred (and why)

- **RECT_COPY for drags** (`gpu_copy_rect` exists, not wired): the compositor redraws the whole scene each
  frame, so there is no verbatim region move to accelerate without a damage-aware compositor.
- **Hardware cursor:** only pays off if the M-08 glide is dropped or redraws are skipped on cursor-only moves.
  That is a visible design decision for the owner.
- **Live resize:** needs the host resize-hint protocol (`SVGA_CAP_DISPLAY_TOPOLOGY` registers) plus changes to
  every consumer of `SCREEN_W`/`SCREEN_H`; not verifiable headlessly.
- **The change that would actually speed things up:** render into ordinary cached guest memory and have the
  host pull it via guest memory regions (GMR) and `BLIT_GMRFB_TO_SCREEN`, removing the ~15 ms CPU copy into VRAM.
  The FIFO, capability and register plumbing from this build is the base for it.
