# VMSVGA GMR blit present - results (2026-11-04)

VirtualBox 7.2.0, `vmsvga` controller, 128 MB VRAM, 1920x1080, PERF_BENCH build,
3 runs each (median). Baseline is the CPU path on the SAME controller.

| path | fps | p95 frame ms | mean flip | worst flip | host distinct frames |
|---|---|---|---|---|---|
| cpu-on-vmsvga | 48 | 24 | 16.6 ms | 24.3 ms | 20 |
| gmr-vmsvga | 62 | 6 | 30 us | 0.9 ms | 21 |

fps 62 looks like the benchmark's own ceiling, not the limit of the path.

Checked: real desktop screenshot clean; known x/y gradient reproduces pixel for
pixel; boot at 640x480 then switch to 1920x1080 rebinds the GMR (log shows two
`gmr present on`); QEMU `-vga vmware` (no GMR2) -> `gmr present off (CPU copy)`;
QEMU `-vga std` -> `fallback: no device`; host tests green.

## Findings worth keeping
- `destScreenId` = 0 works for the legacy screen; 0xFFFFFFFF gives a black screen.
- VirtualBox applied only the first of several chunked REMAP_GMR2 commands (the
  top ~6 rows rendered, the rest was garbage). The whole page list must be ONE
  command, so `SVGA_FIFO_MAX_CMD` is now 16 KiB (ring must fit it; commands that
  can never fit return NULL without tripping the wedged-device fallback).
- Pages above ~16 MB (`SVGA_GMR_MAX_PAGES` 4000) are not bound: those modes keep the CPU copy.

## Not done / deferred
- Tearing: the host reads the backbuffer while the next frame renders. Not
  observed in screenshots; unmeasured. A SYNC wait at end of flip would remove it.
- `nogmr` boot param and `GMR_PRESENT=0` untested by boot (CPU path is exercised
  by the cpu/gpu bench ISOs and QEMU).
- Never run on the user's own VM or with a real mouse/keyboard session.
