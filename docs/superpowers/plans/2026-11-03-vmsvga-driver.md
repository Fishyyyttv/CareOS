# VMSVGA Graphics Driver Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a VirtualBox-VMSVGA driver to CareOS that accelerates 2D presentation (dirty-rect updates, rect copy, hardware cursor, live resize) behind the existing `gfx_flip()`, with a hard fallback to today's framebuffer path.

**Architecture:** Pure, host-testable FIFO ring and command-encoder code (`drivers/svga_fifo.c`, `drivers/svga_cmd.c`) sits under a thin device layer (`drivers/vmsvga.c`) that does PCI detection, register I/O, mode setting and sync. `gfx_flip()` calls `gpu_update_rect()` only when the device is up and the performance gate passed; otherwise nothing changes. 3D (SVGA3D, GMR, `accelerate3d`) is out of scope but the FIFO and capability plumbing must not preclude it.

**Tech Stack:** C, freestanding 64-bit kernel (`-m64`, built in WSL via `make`), host unit tests in `tests/host/test_*.c` (`make host-test`), QEMU `-vga vmware` for quick iteration, VirtualBox `vmsvga` via `VBoxManage` for the verdict.

**Spec:** `docs/superpowers/specs/2026-11-03-vmsvga-driver-design.md`

## Global Constraints

- Fallback is mandatory: no device, init failure, or failed performance gate => existing GRUB/VBE framebuffer path, behaviour unchanged. A VM on `vboxvga` must act exactly as today.
- Performance gate: GPU path is default-on only if the median of >= 5 runs is within 5% of baseline or better on flip time and on host-observed latency; otherwise it ships off-by-default and the result is reported.
- Do not rewrite the GUI, window manager, or any app. Do not implement SVGA3D / shaders / surfaces.
- Kernel code style matches `drivers/pci.c` and `drivers/vesa.c`; 64-bit freestanding, no SSE in kernel objects, no new dependencies.
- Heavy scratch files go on D:, never C: or WSL `/tmp`. Build with WSL `make`.
- Every feature (`RECT_COPY`, hardware cursor, resize) is gated on the capability bits the device reports, each with its own fallback.
- The `CareOS` VM may be changed in place. Original values for revert: `graphicscontroller=vboxvga`, `vram=32`, `accelerate3d=off`.
- Device constants below are from memory of the VMware SVGA II headers (`svga_reg.h` / Linux `vmwgfx`); verify each against a real source or the QEMU `vmware_vga.c` model before relying on it: PCI 15AD:0405; BAR0 = I/O (index port at base+0, value port at base+1... confirm offsets), BAR1 = framebuffer, BAR2 = FIFO; `SVGA_ID_2 = 0x90000002`; registers ID 0, ENABLE 1, WIDTH 2, HEIGHT 3, MAX_WIDTH 4, MAX_HEIGHT 5, BITS_PER_PIXEL 7, FB_START 13, VRAM_SIZE 15, CAPABILITIES 17, MEM_START 18, MEM_SIZE 19, CONFIG_DONE 20, SYNC 21, BUSY 22; FIFO header MIN 0, MAX 1, NEXT_CMD 2, STOP 3; commands UPDATE 1, RECT_COPY 3, DEFINE_CURSOR 19.

## Review Focus

- Resolution not matching the VRAM size (4K on 32 MB VRAM): must refuse the mode and keep the current one, not corrupt the screen.
- FIFO full or wedged host: reserve must block with a bounded timeout, then trip the fallback instead of hanging the desktop.
- Dirty rects partly or fully off-screen, zero-size, or more than the max-rect count: clamp or collapse to a full update, never emit an invalid command.
- Device vanishes or reports an unknown ID after init: log to serial and fall back; boot must still reach the desktop.
- Fullscreen DOOM and the browser path, which bypass `gfx_flip` rects (`gfx_direct_mode`): must still display correctly with the driver on.

---

## File Structure

- Create `drivers/svga_fifo.c/.h`: ring buffer producer (reserve / commit / wrap), no hardware access, pure.
- Create `drivers/svga_cmd.c/.h`: encoders for UPDATE, RECT_COPY, DEFINE_CURSOR, cap-gated.
- Create `drivers/vmsvga.c/.h`: PCI detect, port I/O, init, mode set, sync, public `gpu_*` API.
- Modify `include/kernel.h` (declare `gpu_*`), `kernel/kernel.c` (init after `vesa_init()` at ~line 527), `gui/gfx.c` (`gfx_flip`), `kernel/settings.c` (`gpu_accel` flag), `Makefile` (driver list at ~line 147, `HOST_TESTS`).
- Create `tests/host/test_svga_fifo.c`, `tests/host/test_svga_cmd.c`, `tools/qa/gpu-bench.ps1`.

### Task 1: FIFO ring buffer

**Files:** Create `drivers/svga_fifo.c`, `drivers/svga_fifo.h`, `tests/host/test_svga_fifo.c`; modify `Makefile` (`HOST_TESTS`).

**Interfaces:**
- Produces: `typedef struct { volatile u32 *mem; u32 min, max; } svga_fifo_t;` `void svga_fifo_init(svga_fifo_t *f, volatile u32 *mem, u32 size_bytes);` `u32 *svga_fifo_reserve(svga_fifo_t *f, u32 nbytes, u32 spin_limit);` (returns NULL on timeout) `void svga_fifo_commit(svga_fifo_t *f, u32 nbytes);`

- [ ] **Step 1:** Write `test_fifo_reserve_commit_advances_next_cmd`, `test_fifo_wraps_at_max`, `test_fifo_full_returns_null_after_spin_limit` (stop pointer pinned just behind next), `test_fifo_command_never_straddles_wrap` asserting a 24-byte command at 8 bytes before max is placed contiguously after wrap.
- [ ] **Step 2:** Run `make host-test`; expect compile/link FAIL (functions undefined).
- [ ] **Step 3:** Implement per the Interfaces block in `drivers/svga_fifo.c`; header region (MIN/MAX/NEXT_CMD/STOP) is the first four u32 of `mem`; commands go in `[min, max)`. Use a bounce buffer for commands that would straddle the wrap, as the SVGA FIFO protocol requires.
- [ ] **Step 4:** Run `make host-test`; expect all four tests PASS.
- [ ] **Step 5:** Commit `feat(gpu): SVGA FIFO ring with wrap and bounded wait`.

### Task 2: Command encoders and capability gating

**Files:** Create `drivers/svga_cmd.c/.h`, `tests/host/test_svga_cmd.c`.

**Interfaces:**
- Consumes: `svga_fifo_reserve/commit` (Task 1).
- Produces: `bool svga_cmd_update(svga_fifo_t *f, i32 x, i32 y, i32 w, i32 h, u32 scr_w, u32 scr_h);` `bool svga_cmd_rect_copy(svga_fifo_t *f, u32 caps, i32 sx, i32 sy, i32 dx, i32 dy, i32 w, i32 h, u32 scr_w, u32 scr_h);` returns false if the cap bit is absent or the rect is empty after clamping.

- [ ] **Step 1:** Write tests: `test_update_clamps_to_screen` (rect `-5,-5,20,20` on 100x100 emits `0,0,15,15`), `test_update_zero_size_emits_nothing` (returns false, FIFO unchanged), `test_update_offscreen_emits_nothing`, `test_rect_copy_requires_cap` (cap bit clear => false, nothing written), `test_rect_copy_clamps_both_rects`.
- [ ] **Step 2:** Run `make host-test`; expect FAIL.
- [ ] **Step 3:** Implement the two encoders; clamp first, then reserve/commit. Command IDs per the Global Constraints list.
- [ ] **Step 4:** Run `make host-test`; expect PASS.
- [ ] **Step 5:** Commit `feat(gpu): UPDATE and RECT_COPY encoders with clamping and cap gating`.

### Task 3: Device layer, init, fallback

**Files:** Create `drivers/vmsvga.c/.h`; modify `include/kernel.h`, `kernel/kernel.c`, `Makefile` (driver list at ~line 147).

**Interfaces:**
- Consumes: Tasks 1-2, `pci_find_device()` from `drivers/pci.c`.
- Produces: `bool gpu_init(void);` `bool gpu_active(void);` `u32 gpu_caps(void);` `bool gpu_set_mode(u32 w, u32 h);` `void gpu_sync(void);` `u32 gpu_vram_bytes(void);`

- [ ] **Step 1:** Implement `gpu_init`: find 15AD:0405; enable PCI I/O + memory (command reg); negotiate `SVGA_ID_2` by writing ID and reading it back; read caps, VRAM size, FIFO region; build the `svga_fifo_t`; set CONFIG_DONE. On any failure log one `[gpu] fallback: <reason>` line to serial and return false.
- [ ] **Step 2:** `gpu_set_mode(w,h)` refuses (returns false, mode unchanged) if `w*h*4 + fifo_size > VRAM size` or w/h exceed MAX_WIDTH/MAX_HEIGHT. This is the Review Focus VRAM case.
- [ ] **Step 3:** Call `gpu_init()` from `kernel/kernel.c` right after `vesa_init()` with `slog_ok("GPU")` on success and a plain serial line otherwise. Must not change behaviour when it returns false.
- [ ] **Step 4:** Build in WSL (`make careos.iso`); boot in QEMU with `-vga vmware`; expect serial `[gpu] vmsvga ok caps=0x...` and desktop reached. Boot again with `-vga std`; expect `[gpu] fallback: no device` and an unchanged desktop.
- [ ] **Step 5:** Commit `feat(gpu): VMSVGA detection, init and mode set with safe fallback`.

### Task 4: Measurement instrument and Phase 0 verdict

**Files:** Create `tools/qa/gpu-bench.ps1`; modify `gui/perf.c` only to print a `[gpu-bench]` serial line (path in use, mean and p95 flip time) next to the existing `[perf-bench] RESULT`.

- [ ] **Step 1:** Write `gpu-bench.ps1`: sets the `CareOS` VM graphics controller (records originals first to `D:\...\qa\vm-original.txt`), runs the existing deterministic benchmark (`make PERF_BENCH=1 QA_AUTOLOGIN=1`) headless via `VBoxManage startvm --type headless`, reads the serial log, and takes timed `VBoxManage controlvm screenshotpng` captures against an on-screen frame marker to estimate host-observed latency. Runs both paths >= 5 times and prints a median table.
- [ ] **Step 2:** Run on baseline (`vboxvga`, GPU path off) and on `vmsvga` with a temporary switch forcing `UPDATE`-based present. Record the table in `docs/superpowers/plans/2026-11-03-vmsvga-results.md`.
- [ ] **Step 3:** Verdict recorded in that file: GO if within 5% or better on both metrics, otherwise NO-GO. A NO-GO stops Tasks 5-7 as default-on and is reported to the owner before continuing.
- [ ] **Step 4:** Commit `test(gpu): host-observed latency bench and Phase 0 results`.

### Task 5: Integrate into gfx_flip

**Files:** Modify `gui/gfx.c` (`gfx_flip`, ~line 84), `kernel/settings.c`.

- [ ] **Step 1:** In `gfx_flip`, after the existing `blit_copy_rows` per rect, call `gpu_update_rect(d->x, d->y, d->w, d->h)` when `gpu_active() && settings.gpu_accel`; call once with the full screen for the `dirty_full` branch. The existing copy stays; the GPU call only adds the host notification. `gfx_direct_mode` (DOOM, browser) must end each frame with one full-screen update.
- [ ] **Step 2:** Add the runtime `gpu_accel` setting in `kernel/settings.c` with compiled-in default taken from the Task 4 verdict.
- [ ] **Step 3:** Verify on VirtualBox `vmsvga`: desktop renders, login works, DOOM and browser frames appear; on `vboxvga`, byte-for-byte unchanged serial log apart from the `[gpu] fallback` line.
- [ ] **Step 4:** Commit `feat(gpu): present through VMSVGA UPDATE from gfx_flip`.

### Task 6: GPU rect copy for drags and scrolling (only if Task 4 shows a win)

**Files:** Modify `gui/wm.c` window-move path and `gui/gfx.c`; expose `bool gpu_copy_rect(i32 sx, i32 sy, i32 dx, i32 dy, i32 w, i32 h);` from `drivers/vmsvga.c`.

- [ ] **Step 1:** Add the call only where an on-screen region is moved verbatim; if `svga_cmd_rect_copy` returns false the existing CPU copy runs.
- [ ] **Step 2:** Re-run the Task 4 bench with window-drag activity; keep the change only if it is no worse; otherwise revert it and note this in the results file.
- [ ] **Step 3:** Commit `feat(gpu): hardware rect copy for window drags`.

### Task 7: Hardware cursor

**Files:** Modify `drivers/svga_cmd.c` (add `svga_cmd_define_cursor`), `drivers/vmsvga.c` (`bool gpu_set_cursor(const u32 *argb, u32 w, u32 h, u32 hot_x, u32 hot_y);` `void gpu_move_cursor(i32 x, i32 y);`), `gui/mouse.c`.

- [ ] **Step 1:** Host test `test_define_cursor_requires_cap_and_size_limit` (no cap or oversize => false).
- [ ] **Step 2:** Implement; `gui/mouse.c` uses it only when the call succeeds, otherwise keeps the software cursor.
- [ ] **Step 3:** Verify on VirtualBox: cursor smooth, no double cursor; with the cap absent the software cursor still works.
- [ ] **Step 4:** Commit `feat(gpu): hardware cursor with software fallback`.

### Task 8: Live resolution change (stretch)

**Files:** Modify `drivers/vmsvga.c`, `gui/gfx.c`.

- [ ] **Step 1:** Check whether the GUI has a runtime-size path (backbuffer realloc, window clamping, consumers of `SCREEN_W`/`SCREEN_H`). If not, stop and record that resize is deferred; do not rewrite the GUI.
- [ ] **Step 2:** If it exists, poll the device's requested size, call `gpu_set_mode`, and re-init the backbuffer through `gfx_init`. Verify resizing the VirtualBox window changes CareOS resolution without a crash and that an oversize request is refused (Review Focus VRAM case).
- [ ] **Step 3:** Commit `feat(gpu): follow VM window resize`.

### Task 9: VM settings and final verification

- [ ] **Step 1:** Apply the VM change with `VBoxManage modifyvm CareOS --graphicscontroller vmsvga --vram 128` (originals saved in Task 4).
- [ ] **Step 2:** Run the full check from the spec: boots on `vboxvga` (fallback line) and `vmsvga`; perf table in `2026-11-03-vmsvga-results.md`; existing QA (`tools/qa/boot-check.sh`, `make host-test`) passes.
- [ ] **Step 3:** Report outcome and the Task 4 verdict to the owner, including any feature left off-by-default.
