# VMSVGA GMR blit present - design and plan

Follow-up to `2026-11-03-vmsvga-driver-design.md`. The user opted out of the
question round; every choice below is my call.

## Why
The VMSVGA bench showed no speedup: each frame spends ~15 ms in `gfx_flip`
copying the dirty backbuffer into VRAM (uncached/WC writes), and `SVGA_CMD_UPDATE`
does not remove that copy. Constraint carried over: must not be slower or
laggier than the CPU path; anything that fails falls back to it.

## Approach
Register the CPU backbuffer (ordinary guest RAM, identity-mapped, so
virt == phys) as a guest memory region (GMR 0) and present each dirty rect with
`DEFINE_GMRFB` + `BLIT_GMRFB_TO_SCREEN`. The host reads guest RAM itself; the
guest CPU only queues ~40-byte commands.

Wire facts (verified against the Linux/QEMU `svga_reg.h` in `wt/scratch`):
`SVGA_CAP_GMR2 = 0x400000`; `DEFINE_GMRFB = 36`, `BLIT_GMRFB_TO_SCREEN = 37`,
`DEFINE_GMR2 = 41`, `REMAP_GMR2 = 42`; REMAP flags `PPN32 = 0`; registers
`GMR_MAX_IDS = 43`, `GMRS_MAX_PAGES = 46`. Command layouts:
- DEFINE_GMR2 `{id, numPages}`; REMAP_GMR2 `{id, flags, offsetPages, numPages, ppn[]}`
- DEFINE_GMRFB `{gmrId, offset, bytesPerLine, format = bpp | depth<<8}`
- BLIT_GMRFB_TO_SCREEN `{srcX, srcY, left, top, right, bottom, destScreenId}`

Producer limit is 64 bytes/command, so REMAP is chunked at 11 PPNs.

## Units
- `drivers/svga_cmd.[ch]`: pure encoders `svga_cmd_define_gmr2`, `_remap_gmr2`,
  `_define_gmrfb`, `_blit_gmrfb` (clamped to screen). Host-tested.
- `drivers/vmsvga.c`: `gpu_gmr_bind(buf, bytes, pitch)` (needs CAP_GMR2, MAX_IDS>=1,
  pages <= GMRS_MAX_PAGES), `gpu_gmr_unbind()`, `gpu_gmr_active()`, `gpu_blit_rect()`.
- `gui/gfx.c`: bind after the backbuffer is allocated, unbind before it is
  freed (mode change reallocates). `gfx_flip`: if bound, queue blits and skip
  `blit_copy_rows`; if a blit fails, that frame uses the CPU copy. Boot param
  `nogmr` and `GMR_PRESENT=0` build flag disable it; bench path reports `gmr`.

## Risks / open (settled empirically on VirtualBox)
- `destScreenId` for the legacy screen: try 0, then 0xFFFFFFFF.
- Tearing: the host reads while the next frame renders. Measure; an optional
  SYNC+BUSY wait at end of flip trades ~host-copy time for no tearing.
- QEMU's vmware card has no GMR: must silently keep the CPU path there.

## Success
VirtualBox bench: `gmr` path flip time well below the 14.5 ms CPU path, fps and
p95 no worse, screenshot identical to the CPU path. QEMU std/vmware unchanged.
