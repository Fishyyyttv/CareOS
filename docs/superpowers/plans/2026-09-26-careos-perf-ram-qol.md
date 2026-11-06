# CareOS Performance, Memory & Quality-of-Life Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the CareOS desktop hold at least 30 fps in the worst realistic case, feel responsive to input, use less RAM and disk, fix the browser's freezes and rendering bugs, make every app (the Terminal most of all) adapt to window size, and fix the other bugs found during the survey.

**Architecture:** Measure first. Phase A fixes the timebase (the GUI treats 10 ms PIT ticks as milliseconds everywhere) and adds a frame-time HUD plus a deterministic 10-second benchmark, so every later perf claim is a number. Phase B removes the measured costs in the present path: write-combining framebuffer, input handled before render, frame pacing, and shadows that don't blend underneath opaque windows. Phases C–G each ship on their own: memory and storage, Terminal, responsive layouts, browser, workspaces and meters.

**Tech Stack:** Freestanding C (gcc `-ffreestanding`, nasm, GRUB multiboot2), built in WSL Ubuntu with `make`, run in QEMU (headless, serial) and VirtualBox. Host-side unit tests use the host gcc with ASan/UBSan. The icon repack tool is Python 3 with Pillow.

**Spec:** There is no separate spec document. The requirements are the user's request of 2026-09-26: *"quality of life updates, optimizing for less lag and a base of 30fps at all times, optimize RAM usage and storage and everything in between, some suggestions to fix the browser, make every app responsive (especially the terminal), and other things you can find."* Every finding below was verified in the source during the survey on `fix/stability-qol` @ `04f04fd`. Related prior plans are `2026-07-28-careos-perf-floor.md` (this plan absorbs its Tasks 1–2 and replaces its measurement method) and `2026-07-28-careos-remote-browser.md` (only its Tasks 1–2 have landed; Task 23 here finishes it).

## Survey findings this plan acts on

| # | Finding (file:line at `04f04fd`) | Effect the user sees | Task |
|---|---|---|---|
| F1 | `PIT_HZ` is 100 (`include/kernel.h:123`) but `gui/gui.c`, `gui/wm.c`, `gui/gfx.c`, `net/net.c` use `timer_get_ticks()` as milliseconds | Window open/close animation (`CDL_ANIM_MS 95`) takes **950 ms**; clock heartbeat is 2.5 s instead of 250 ms; TCP connect timeout is **50 s** instead of 5 s; recv timeout is 20 s; `uptime` is wrong | 2 |
| F2 | `paging_map_mmio` maps the framebuffer **uncached** (`PDE_PCD`, `kernel/paging.c:227`) | Every 8 MB flip goes out as uncached writes. On VirtualBox with hardware virtualization this is the dominant frame cost | 5 |
| F3 | Main loop draws **before** it handles the mouse (`gui/gui.c:1768` vs `:1816`) | Every click and drag lands one frame late | 4 |
| F4 | `gfx_flip` indexes the framebuffer with `y*SCREEN_W` and ignores `SCREEN_PITCH` and 24 bpp (`gui/gfx.c:99-116`) | The picture skews on modes whose pitch has padding; 24 bpp modes show garbage | 6 |
| F5 | Each window shadow blends 6 full-size rounded rects, all but the ring then covered by the opaque body (`gui/gfx.c:466`) | About 6× window-area blend work per window per frame | 7 |
| F6 | `wm_open` allocates a full `w*h*4` offscreen buffer for every window (`gui/wm.c:326-333`), but only DOOM uses one. `app_3d_init` NULLs it and leaks it (`apps/app_3d.c:40`) | 4–8 MB of heap per open window; leaks on every 3D launch | 9 |
| F7 | `window_t.text_buf` is a fixed 4096 bytes. `win_append` silently drops text once it's full (`apps/apps_common.h:12`) | Terminal output **stops appearing** after about 4 KB. The Editor loads only the first 4095 bytes and **Save writes the truncated file back, losing data** | 11, 17 |
| F8 | Terminal autoscroll uses `lh = FONT_H+2` and `input_h = FONT_H+16`, but draw uses `lh = FONT_H+3` and `input_h = lh+16` (`apps/app_terminal.c:533` vs `:652`) | After Enter, the newest lines and prompt can sit below the visible area | 17 |
| F9 | The Terminal has no line wrapping (160-char cap per line, clipped), re-counts every line each frame, has no PgUp/PgDn, and colours the prompt only for `user@`/`root@` | Long output is cut off and the Terminal doesn't adapt to width | 16, 17 |
| F10 | Browser fetches run synchronously on the GUI thread (`apps/app_browser.c:602,679`). `browser_loading` is set and cleared inside the same call | The desktop freezes for the whole fetch (up to 50 s, see F1) and the "Loading…" state never shows | 20 |
| F11 | The HTTPS path never decodes `Transfer-Encoding: chunked` and header lookup is case-sensitive (`apps/app_browser.c:595-647`) | Most HTTPS pages show hex chunk sizes in the text; redirects with a lowercase `location:` header are sometimes missed | 19 |
| F12 | `render_html` re-parses and lays out up to 64 KB of HTML **every frame** (`apps/app_browser.c:1156`). Link hit-boxes are a single global array | Browser windows cost the most per frame; clicking a link in a second browser window follows the first window's links | 21 |
| F13 | Tab switch re-fetches the page (`apps/app_browser.c:804-807`) | Every tab switch triggers a network load | 22 |
| F14 | The PMM assumes 4 GB of RAM (`kernel/paging.c:8`) and never reads the multiboot2 memory map | On a 1–2 GB VM it hands out frames that don't exist or that sit on the PCI hole (framebuffer, e1000 BARs) | 12 |
| F15 | The 512 MB kernel heap is `.bss` (`include/kernel.h:140`). `kmem_used()` walks the whole list, `kfree` has no double-free guard, and alloc/free aren't safe under preemption | The VM needs over 600 MB; boot zeroes 512 MB; heap corruption is possible once a second task allocates | 10, 13 |
| F16 | The ISO carries a kernel with debug info (`kernel.elf` 41 MB, ISO 47 MB). GRUB timeout is 3 s. `out/` holds 11 GB of old distro ISOs and `.claude/worktrees` holds 1.2 GB | Slow boot, wasted disk | 14 |
| F17 | Boot always runs the ring-3 smoke tests, which intermittently page-fault under QEMU TCG and reboot (see qa notes: 12–45 boots to reach the desktop) | Unreliable boot and QA | 1 |
| F18 | Workspaces: new windows always get `desktop = 0`, and hit-testing, Alt+Tab and focus ignore the current desktop (`gui/wm.c:821,920,462`) | On Desktop 2, new windows are invisible yet still clickable | 24 |
| F19 | The System Monitor CPU graph is `ticks % 70` and the Network Monitor graph is `ticks % 80` (`apps/app_sysmon.c:6`, `apps/app_netmon.c:6`) | Fake meters | 25 |
| F20 | Settings/Files/Editor lay out fixed-width sidebars inside `MIN_WIN_W = 280` (`apps/app_settings.c:66` gives a 44 px content column at minimum width) | Apps break when resized small | 18 |

## Global Constraints

- Language: C only (freestanding), except `tools/` scripts (Python 3 / bash). No C++.
- Performance target: **≥30 fps sustained (p95 render ≤ 33 ms)** at 1920×1080 in the worst case: Terminal, Files, Settings and Browser open with one window moving every frame. Measured with the benchmark from Task 3. Frame cap is 60 fps (`GUI_FRAME_MIN_MS = 16`).
- Timebase: after Task 2, `PIT_HZ = 1000` and all GUI/net timing uses `timer_ms()`. Never use raw tick counts as durations.
- Heap safety: `kmalloc`/`kfree` must be interrupt-safe (Task 10) before any code allocates from a second task (Task 20).
- Build and run through WSL: `wsl.exe -d Ubuntu -- bash -lc "cd /mnt/d/Users/mhetm/Downloads/CareOS_v9_full/CareOS_v9 && make"`. Keep multi-hundred-MB scratch files on `D:`, never in WSL `/tmp` or on `C:` (C: is full; WSL breaks when its VHD grows). QEMU boot tests use `snapshot=on` on `careos.img`.
- Host unit tests: `make host-test`, built into `build/host/` with `-Wall -Wextra -fsanitize=address,undefined`. Any failure fails the target.
- Pure logic that needs a unit test goes in a small module that compiles for both kernel and host through `include/pure.h` (Task 1).
- Branch: create `perf/qol-30fps` from `fix/stability-qol`. Commit after each task. Commit messages end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Never delete files outside the repo (Task 14 host cleanup) without the user confirming each path.

## Review Focus

1. **Leftover 10 ms-tick assumptions.** Any site still dividing ticks for a blink or timeout will run 10× fast after Task 2 (cursors strobe, toasts vanish in 0.5 s, DOOM runs fast). Expected: blinks ~2 Hz, toasts ~5 s, DOOM at normal speed. *Pinned by* Task 2 Step 5 (grep audit that must return zero unconverted sites) and Task 2 Step 7 (visual QA list).
2. **Browser state changes while a fetch is in flight.** The user navigates again, switches tab, presses Esc, or closes the window mid-load. Expected: a stale result never lands in the wrong window or tab and never touches a freed window. *Pinned by* Task 20 Step 1 (host test of the generation/owner-token logic) and Step 8 (QA script: close the browser mid-load).
3. **Terminal extremes.** More than 256 KB of output, one line longer than the whole scrollback, a resize while scrolled up, or a zero-width window. Expected: no hang, no overflow, scroll position clamped, follow-mode resumes at the bottom. *Pinned by* Task 16 tests `test_trim_single_giant_line` and `test_wrap_zero_width`, and Task 17 Step 8.
4. **Small-RAM VMs.** A 1 GB VM after the memory-map PMM (Task 12) and the smaller heap (Task 13). Expected: boots, DOOM runs, and the free-frame count matches the real RAM. *Pinned by* Task 12 Step 4 (boot at `-m 1024M` and assert the `[pmm] map applied` line) and Task 13 Step 4.
5. **Unusual framebuffers.** Pitch ≠ width×4, 24 bpp, or BGR channel order (VirtualBox at odd resolutions). Expected: an undistorted picture. *Pinned by* Task 6 host tests `test_copy_rows_padded_pitch`, `test_copy_rows_24bpp` and `test_copy_rows_bgr`.

---

# Phase A — Foundations (reliable boot, correct time, measurement)

### Task 1: Reliable default boot, QA build flags, host-test runner

**Files:**
- Modify: `Makefile` (build-def flags, stamp, `host-test` rewrite, `.gitignore` entries)
- Modify: `iso/boot/grub/grub.cfg` (timeout)
- Modify: `gui/gui.c` (`run_login_flow` QA autologin hook)
- Create: `include/pure.h`
- Create: `tools/qa/boot-check.sh`
- Modify: `.gitignore`

**Interfaces:**
- Produces: make variables `SMOKE` (default 0), `QA_AUTOLOGIN` (0), `PERF_BENCH` (0), `QA_LAYOUT` (0), mapped to `-DCAREOS_SKIP_SMOKE_TESTS`, `-DCAREOS_QA_AUTOLOGIN`, `-DCAREOS_PERF_BENCH_AT_BOOT`, `-DCAREOS_QA_LAYOUT`. Also `include/pure.h`, which gives host+kernel portable `u8..u64`, `i8..i64`, `bool`, `size_t`, and `kmemcpy/kmemset/kstrlen/kstrncpy/kstrncmp/ksprintf/kmalloc/kfree`. And the `host-test` target, where later tasks register a test by adding `HT_SRC_<name> := <sources>` and appending `<name>` to `HOST_TESTS`.

- [ ] **Step 1: Create the branch**

```bash
git checkout fix/stability-qol && git checkout -b perf/qol-30fps
```

- [ ] **Step 2: Add `include/pure.h`**

```c
/* include/pure.h -- lets small pure-logic modules compile both in the
 * freestanding kernel and in host unit tests (make host-test, -DHOST_TEST). */
#ifndef CAREOS_PURE_H
#define CAREOS_PURE_H
#ifdef HOST_TEST
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
typedef uint8_t  u8;  typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t   i8;  typedef int16_t  i16; typedef int32_t  i32; typedef int64_t  i64;
#define kmemcpy  memcpy
#define kmemset  memset
#define kstrlen  strlen
#define kstrncpy strncpy
#define kstrncmp strncmp
#define ksprintf sprintf
#define kmalloc  malloc
#define kfree    free
static inline void serial_write(const char *s) { (void)s; }
#else
#include "kernel.h"
#endif
#endif
```

- [ ] **Step 3: Makefile build-def flags and stamp**

Insert **above** the `KERN_CFLAGS := ...` line:

```make
# Build-time switches. Defaults give a normal desktop build.
#   SMOKE=1         run the ring-3 smoke tests at boot (they can page-fault
#                   and reboot under QEMU TCG, so they are opt-in)
#   QA_AUTOLOGIN=1  skip the login gate (headless QA only -- never ship)
#   PERF_BENCH=1    run the 10 s compositor benchmark 3 s after the desktop
#   QA_LAYOUT=1     cycle every app at its minimum size for screenshots
SMOKE        ?= 0
QA_AUTOLOGIN ?= 0
PERF_BENCH   ?= 0
QA_LAYOUT    ?= 0
BUILD_DEFS :=
ifeq ($(SMOKE),0)
BUILD_DEFS += -DCAREOS_SKIP_SMOKE_TESTS
endif
ifeq ($(QA_AUTOLOGIN),1)
BUILD_DEFS += -DCAREOS_QA_AUTOLOGIN
endif
ifeq ($(PERF_BENCH),1)
BUILD_DEFS += -DCAREOS_PERF_BENCH_AT_BOOT
endif
ifeq ($(QA_LAYOUT),1)
BUILD_DEFS += -DCAREOS_QA_LAYOUT
endif
```

Append ` $(BUILD_DEFS)` to the end of the `KERN_CFLAGS := ...` definition (on its last continuation line, after `-mno-sse2`).

After the `%.o: %.c` rule, add a stamp. It forces the objects that read these flags to rebuild whenever the flag set changes:

```make
# Rebuild the objects that read BUILD_DEFS whenever the flag set changes.
.build-defs: FORCE
	@echo '$(BUILD_DEFS)' | cmp -s - $@ || echo '$(BUILD_DEFS)' > $@
kernel/kernel.o gui/gui.o gui/perf.o: .build-defs
.PHONY: FORCE
FORCE:
```

- [ ] **Step 4: Rewrite `host-test`**

Replace the existing `host-test:` rule (which writes to `/tmp` and swallows compile errors with `|| true`) with:

```make
# Host unit tests (host gcc, not the kernel toolchain). Register a test by
# adding HT_SRC_<name> := <sources under test> and appending <name> to
# HOST_TESTS; the test file is tests/host/test_<name>.c.
HOST_TEST_DIR := build/host
HOST_CFLAGS   := -O1 -g -Wall -Wextra -Iinclude -Igui -Iapps -DHOST_TEST \
                 -fsanitize=address,undefined -fno-omit-frame-pointer
HT_SRC_qoi    := gui/image_qoi.c
HOST_TESTS    := qoi

.SECONDEXPANSION:
$(HOST_TEST_DIR)/test_%: tests/host/test_%.c $$(HT_SRC_$$*) include/pure.h
	@mkdir -p $(HOST_TEST_DIR)
	gcc $(HOST_CFLAGS) -o $@ $< $(HT_SRC_$*)

.PHONY: host-test
host-test: $(addprefix $(HOST_TEST_DIR)/test_,$(HOST_TESTS))
	@set -e; for t in $^; do echo "  HOST  $$t"; ./$$t; done
```

- [ ] **Step 5: Run the host tests to prove the runner works**

Run: `wsl.exe -d Ubuntu -- bash -lc "cd /mnt/d/Users/mhetm/Downloads/CareOS_v9_full/CareOS_v9 && make host-test"`
Expected: `HOST  build/host/test_qoi` then `qoi_decode OK`, exit 0. If `image_qoi.c` warns under `-Wextra`, fix the warning in `image_qoi.c` rather than loosening the flags.

- [ ] **Step 6: QA autologin hook**

At the very top of the `run_login_flow` function body in `gui/gui.c`, add:

```c
#ifdef CAREOS_QA_AUTOLOGIN
    /* Headless QA build: the login gate needs a mouse/keyboard that the
     * harness cannot reliably drive. Built only with make QA_AUTOLOGIN=1. */
    (void)m; (void)lock_only;
    return true;
#endif
```

Use the function's real parameter names (read its signature first; the `(void)` casts must name them).

- [ ] **Step 7: GRUB timeout and .gitignore**

In `iso/boot/grub/grub.cfg`, change `set timeout=3` to `set timeout=1`.
Append to `.gitignore`:

```
build/
.build-defs
```

- [ ] **Step 8: Add `tools/qa/boot-check.sh`**

```bash
#!/usr/bin/env bash
# tools/qa/boot-check.sh -- boot the current careos.iso headless N times and
# report how many reached the desktop main loop. Run in WSL from repo root.
#   bash tools/qa/boot-check.sh [runs=5] [mem=2048M]
set -uo pipefail
RUNS=${1:-5}; MEM=${2:-2048M}
OUT=${QA_OUT:-../qa}; mkdir -p "$OUT"
ok=0
for i in $(seq 1 "$RUNS"); do
  LOG="$OUT/boot-$i.log"; : > "$LOG"
  timeout 240 qemu-system-x86_64 -m "$MEM" -smp 2 -cpu max -accel tcg,thread=multi \
    -cdrom careos.iso -vga std -display none -serial file:"$LOG" -no-reboot \
    -machine pc,usb=off -drive file=careos.img,format=raw,if=ide,index=0,snapshot=on \
    -netdev user,id=net0 -device e1000,netdev=net0 &
  Q=$!
  for _ in $(seq 1 48); do
    grep -q 'entering main loop' "$LOG" && break
    kill -0 $Q 2>/dev/null || break
    sleep 5
  done
  if grep -q 'entering main loop' "$LOG"; then ok=$((ok+1)); echo "run $i: desktop"; else echo "run $i: FAILED"; tail -5 "$LOG"; fi
  kill $Q 2>/dev/null; wait $Q 2>/dev/null
done
echo "boot-check: $ok/$RUNS reached the desktop"
[ "$ok" -eq "$RUNS" ]
```

`-no-reboot` turns a triple-fault into a visible failure instead of a silent reboot loop.

- [ ] **Step 9: Build with QA autologin and verify reliable boot**

Run (WSL): `make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 5`
Expected: `boot-check: 5/5 reached the desktop`. Previously 12–45 boots were needed. If any run fails, stop and debug with superpowers:systematic-debugging before continuing: every later measurement depends on this.

- [ ] **Step 10: Rebuild normal and commit**

```bash
make
git add Makefile iso/boot/grub/grub.cfg gui/gui.c include/pure.h tools/qa/boot-check.sh .gitignore
git commit -m "build: opt-in smoke tests, QA flags, fail-fast host tests, 1s GRUB timeout"
```

---

### Task 2: Millisecond timebase (PIT 1 kHz, `timer_ms()`)

**Files:**
- Modify: `include/kernel.h` (`PIT_HZ`, `timer_ms` decl)
- Modify: `drivers/timer.c`
- Modify: `kernel/scheduler.c` (`TIMESLICE_DEFAULT`)
- Modify: `gui/gui.c`, `gui/gui.h`, `gui/gfx.c`, `gui/wm.c`, `gui/launcher.c`, `gui/taskbar.c`, `gui/widgets.c`
- Modify: `apps/app_terminal.c`, `apps/app_editor.c`, `apps/app_files.c`, `apps/app_notes.c`, `apps/app_pkgmgr.c`, `apps/app_sysmon.c`, `apps/app_clock.c`, `apps/app_doom.c`
- Modify: `kernel/libc_shim.c`, `shell/shell.c`, `net/net.c`

**Interfaces:**
- Produces: `u32 timer_ms(void);` — milliseconds since the PIT started (wraps after 49 days). `PIT_HZ == 1000`. Constants `GUI_SCREENSAVER_MS`, `GUI_AUTOLOCK_MS`, `NOTIFY_LIFE_MS`.
- Consumes: nothing new.

- [ ] **Step 1: Switch the PIT to 1 kHz and add `timer_ms`**

`include/kernel.h`: change the define to

```c
#define PIT_HZ          1000  /* 1 kHz = 1 ms tick. Use timer_ms() for time. */
```

and next to `timer_get_ticks`'s declaration add `u32 timer_ms(void);`.

`drivers/timer.c`, after `timer_get_ticks`:

```c
/* Milliseconds since boot. The one clock GUI/net code should use -- raw
 * ticks were once mistaken for ms throughout the GUI while PIT_HZ was 100. */
u32 timer_ms(void) { return ticks * (1000u / PIT_HZ); }
```

- [ ] **Step 2: Keep the scheduler quantum at 50 ms**

`kernel/scheduler.c:45`:

```c
#define TIMESLICE_DEFAULT (50 * PIT_HZ / 1000)   /* 50 ms, whatever PIT_HZ is */
```

- [ ] **Step 3: Convert every site that assumed 10 ms ticks**

With 1 kHz ticks, sites that *meant* milliseconds become correct on their own. Sites that assumed 10 ms ticks would now run 10× fast. Change each one exactly as listed. Every remaining `timer_get_ticks()` use in `gui/` and `apps/` becomes `timer_ms()`.

| Site | Before | After |
|---|---|---|
| `apps/app_terminal.c` cursor (≈611) | `u32 tick = timer_get_ticks(); u32 phase = tick % 50;` then `phase < 25`, `phase*205/25`, `(50-phase)*205/25` | `u32 phase = (timer_ms() / 10) % 50;` (rest unchanged: `/10` restores the 10 ms unit) |
| `apps/app_terminal.c` `uptime` (≈366) | `u32 ticks = timer_get_ticks(); u32 sec = ticks / 100;` | `u32 sec = timer_ms() / 1000;` |
| `apps/app_editor.c:330` | `(timer_get_ticks()/40)%2` | `(timer_ms()/400)%2` |
| `apps/app_notes.c:115` | `(timer_get_ticks()/40)%2` | `(timer_ms()/400)%2` |
| `gui/launcher.c:340` | `(timer_get_ticks() / 40) % 2` | `(timer_ms() / 400) % 2` |
| `apps/app_files.c:254` | `(timer_get_ticks()/30)%2` | `(timer_ms()/300)%2` |
| `apps/app_pkgmgr.c:182` | `(timer_get_ticks() / 30) % 2` | `(timer_ms() / 300) % 2` |
| `apps/app_pkgmgr.c:245` | `(timer_get_ticks() / 20) % 4` | `(timer_ms() / 200) % 4` |
| `gui/gui.c:1311` matrix glyph | `timer_get_ticks() / 10` | `timer_ms() / 100` |
| `gui/wm.c:932` snap flyout | `timer_get_ticks() - hit->hover_start_tick > 50` | `timer_ms() - hit->hover_start_tick > 500` (and `hover_start_tick = timer_ms()` at :931) |
| `gui/gui.c:1763` clock redraw | `now - last_clock >= 4` | `now - last_clock >= 40` |
| `gui/gui.c:1744` monitors | `now - last_sysmon >= 20` | `now - last_sysmon >= 200` |
| `gui/gui.c:1753` notify tick | `now - last_notify >= 10` | `now - last_notify >= 100` |
| `gui/gfx.c:972,993` toast life | literal `500` (was 5 s) | `NOTIFY_LIFE_MS` |
| `gui/gui.h:175` | `#define CDL_ANIM_MS 95` (really 950 ms before) | `#define CDL_ANIM_MS 160` |
| `apps/app_doom.c:39` | `timer_get_ticks() * (1000 / PIT_HZ)` | `timer_ms()` |
| `apps/app_clock.c:33-36` | `now = timer_get_ticks()` … `(now - sec_tick) * (1000 / PIT_HZ)` | `now = timer_ms()` … `(now - sec_tick)` |
| `apps/app_sysmon.c:74`, `gui/widgets.c:270`, `kernel/libc_shim.c:113`, `shell/shell.c:359` | `timer_get_ticks()/1000` | `timer_ms()/1000` |

Add to `gui/gui.h` next to `CDL_ANIM_MS`:

```c
#define NOTIFY_LIFE_MS      5000u               /* toast on screen */
#define GUI_SCREENSAVER_MS  (5u * 60u * 1000u)  /* matches the old observed 5 min */
#define GUI_AUTOLOCK_MS     (10u * 60u * 1000u) /* was really 100 min before */
```

In `gui/gui.c` main loop, replace `600000` with `GUI_AUTOLOCK_MS` and `30000` with `GUI_SCREENSAVER_MS`. All the `g_last_activity_tick = timer_get_ticks()` assignments become `timer_ms()`, and so does `u32 now = timer_get_ticks();` at :1716.

`net/net.c` needs no numeric change: `5000`, `600`, `2000` and `700` were always meant as ms and now are. Replace `timer_get_ticks()` with `timer_ms()` there for clarity.

Login lockout: `kernel/users.c:821-827` sets `lock_until_tick = now + 30u * PIT_HZ` in ticks, and `gui/gui.c:1137` compares against it. At 1 kHz, ticks equal ms, so change `gui/gui.c:1137` to `u32 now = timer_ms();` (identical value, and it keeps the Step 5 audit clean). Leave `kernel/users.c` on `timer_get_ticks()`.

`gui/resource_cache.c` and `kernel/carepkg.c` use ticks only for LRU ordering and stamps, and `kernel/syscall.c:221` returns ticks. With 1 kHz ticks all of these are ms, so no change is needed.

- [ ] **Step 4: Build**

Run: `make` → Expected: clean build, no new warnings.

- [ ] **Step 5: Audit that nothing unconverted remains**

Run: `grep -rn "timer_get_ticks" --include=*.c gui apps net`
Expected: **no output**. Every GUI/app/net site now uses `timer_ms()`.
Run: `grep -rnE "timer_ms\(\) *[/%] *(10|20|30|40|50)\b" --include=*.c gui apps`
Expected: only the Terminal cursor `timer_ms() / 10` line. Anything else is a missed 10 ms assumption.

- [ ] **Step 6: Boot and check the clock against the RTC**

Build `make QA_AUTOLOGIN=1`, boot headless (`bash tools/qa/boot-check.sh 1`) and read `../qa/boot-1.log`. Then boot the same way again (`make run-nowindow` is serial-only), open the Terminal (it opens by default), and 60 s later type `uptime`. Expected: `Uptime:` reads within ±5 s of wall time since boot. (Under TCG the virtual clock tracks real time closely.)

- [ ] **Step 7: Visual QA list (VirtualBox or `make run`)**

Confirm by eye:
- window open/close animation ≈ 0.16 s
- Terminal/Editor/Notes cursors blink at about 1–2 Hz
- toasts stay about 5 s
- the Clock second hand sweeps smoothly
- DOOM runs at normal game speed
- the launcher caret blinks at about 1 Hz

- [ ] **Step 8: Commit**

```bash
make
git add include/kernel.h drivers/timer.c kernel/scheduler.c gui apps kernel/libc_shim.c shell/shell.c net/net.c
git commit -m "fix(time): 1 kHz PIT + timer_ms(); fix 10x-slow animations and 50 s net timeouts"
```

---

### Task 3: Frame-time HUD, CPU accounting, and the 10 s compositor benchmark

**Files:**
- Create: `gui/perf_stats.c`, `gui/perf_stats.h` (pure, host-tested)
- Create: `gui/perf.c`, `gui/perf.h`
- Create: `tests/host/test_perf_stats.c`
- Create: `tools/qa/perf-bench.sh`
- Modify: `Makefile` (`C_SRC += gui/perf_stats.c gui/perf.c`, host test registration)
- Modify: `gui/gui.c` (main-loop hooks, hotkey), `apps/app_terminal.c` (`perf` command)

**Interfaces:**
- Consumes: `timer_ms()` (Task 2), `wm_open`, `wm_close`, `app_default_size`, `kmem_used`, `notify_push`, `gfx_rect_blend`, `gfx_str`.
- Produces (`gui/perf_stats.h`):
  - `#define PERF_WIN 128`
  - `typedef struct { u32 v[PERF_WIN]; u32 n; u32 head; } perf_ring_t;`
  - `void perf_ring_push(perf_ring_t *r, u32 v);`
  - `u32 perf_ring_avg(const perf_ring_t *r);`
  - `u32 perf_ring_max(const perf_ring_t *r);`
  - `u32 perf_ring_pct(const perf_ring_t *r, u32 pct);`, the pct-th percentile, 0 if empty
- Produces (`gui/perf.h`):
  - `void perf_init(void);`
  - `u64 perf_now_us(void);`
  - `void perf_frame_begin(void); void perf_frame_end(void);`
  - `void perf_idle_begin(void); void perf_idle_end(void);`
  - `void perf_tick(void);`
  - `u32 perf_cpu_busy_pct(void);`
  - `bool perf_hud_enabled(void); void perf_hud_set(bool on); void perf_hud_draw(void);`
  - `void perf_bench_start(const char *url);` (url may be NULL)
  - `bool perf_bench_active(void); void perf_bench_step(void);`

- [ ] **Step 1: Write the failing host test**

`tests/host/test_perf_stats.c`:

```c
#include "pure.h"
#include "perf_stats.h"
#include <assert.h>

static void test_empty(void){
    perf_ring_t r = {0};
    assert(perf_ring_avg(&r) == 0 && perf_ring_max(&r) == 0 && perf_ring_pct(&r, 95) == 0);
}
static void test_avg_max(void){
    perf_ring_t r = {0};
    for (u32 i = 1; i <= 10; i++) perf_ring_push(&r, i * 1000);
    assert(perf_ring_avg(&r) == 5500);
    assert(perf_ring_max(&r) == 10000);
}
static void test_wraps_keeps_latest(void){
    perf_ring_t r = {0};
    for (u32 i = 0; i < PERF_WIN; i++) perf_ring_push(&r, 99999);
    for (u32 i = 0; i < PERF_WIN; i++) perf_ring_push(&r, 10);
    assert(r.n == PERF_WIN);
    assert(perf_ring_max(&r) == 10);
}
static void test_p95(void){
    perf_ring_t r = {0};
    for (u32 i = 1; i <= 100; i++) perf_ring_push(&r, i);
    assert(perf_ring_pct(&r, 95) == 95);
    assert(perf_ring_pct(&r, 100) == 100);
    assert(perf_ring_pct(&r, 0) == 1);
}
int main(void){
    test_empty(); test_avg_max(); test_wraps_keeps_latest(); test_p95();
    puts("perf_stats OK"); return 0;
}
```

Register it in the Makefile: `HT_SRC_perf_stats := gui/perf_stats.c` and `HOST_TESTS := qoi perf_stats`.

- [ ] **Step 2: Run it to verify it fails**

Run: `make host-test` → Expected: compile error, `perf_stats.h: No such file`.

- [ ] **Step 3: Implement `gui/perf_stats.{h,c}`**

`gui/perf_stats.h`:

```c
#ifndef CAREOS_PERF_STATS_H
#define CAREOS_PERF_STATS_H
#include "pure.h"
#define PERF_WIN 128
typedef struct { u32 v[PERF_WIN]; u32 n; u32 head; } perf_ring_t;
void perf_ring_push(perf_ring_t *r, u32 v);
u32  perf_ring_avg(const perf_ring_t *r);
u32  perf_ring_max(const perf_ring_t *r);
u32  perf_ring_pct(const perf_ring_t *r, u32 pct);
#endif
```

`gui/perf_stats.c`:

```c
/* gui/perf_stats.c -- rolling frame-time statistics (pure; host-tested). */
#include "perf_stats.h"

void perf_ring_push(perf_ring_t *r, u32 v) {
    r->v[r->head] = v;
    r->head = (r->head + 1) % PERF_WIN;
    if (r->n < PERF_WIN) r->n++;
}

u32 perf_ring_avg(const perf_ring_t *r) {
    if (!r->n) return 0;
    u64 s = 0;
    for (u32 i = 0; i < r->n; i++) s += r->v[i];
    return (u32)(s / r->n);
}

u32 perf_ring_max(const perf_ring_t *r) {
    u32 m = 0;
    for (u32 i = 0; i < r->n; i++) if (r->v[i] > m) m = r->v[i];
    return m;
}

/* Nearest-rank percentile over the window (insertion sort of <=128 values). */
u32 perf_ring_pct(const perf_ring_t *r, u32 pct) {
    if (!r->n) return 0;
    u32 s[PERF_WIN];
    for (u32 i = 0; i < r->n; i++) {
        u32 x = r->v[i], j = i;
        while (j > 0 && s[j - 1] > x) { s[j] = s[j - 1]; j--; }
        s[j] = x;
    }
    if (pct > 100) pct = 100;
    u32 rank = (pct * r->n + 99) / 100;      /* ceil(pct/100 * n) */
    if (rank == 0) rank = 1;
    return s[rank - 1];
}
```

(Only the first `n` slots are ever filled before `n` reaches `PERF_WIN`, so averaging `v[0..n)` is correct in both phases.)

- [ ] **Step 4: Run the test to verify it passes**

Run: `make host-test` → Expected: `perf_stats OK`.

- [ ] **Step 5: Implement `gui/perf.{h,c}`**

`gui/perf.h` declares the interface listed above (include `"gui.h"`).

`gui/perf.c`:

```c
/* gui/perf.c -- frame-time HUD (Ctrl+Alt+P / `perf on`), CPU busy % from
 * time spent halted in the GUI loop, and a deterministic 10 s benchmark
 * (`perf bench`) that is the acceptance test for the 30 fps floor. */
#include "gui.h"
#include "perf.h"
#include "perf_stats.h"

static u64 s_tsc_per_us = 1;
static inline u64 rdtsc(void) {
    u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

void perf_init(void) {
    u32 t0 = timer_ms();
    while (timer_ms() == t0) __asm__ volatile("sti; hlt");   /* align to a tick */
    u64 c0 = rdtsc(); u32 start = timer_ms();
    while (timer_ms() - start < 50) __asm__ volatile("sti; hlt");
    u64 c1 = rdtsc();
    s_tsc_per_us = (c1 - c0) / 50000u;
    if (!s_tsc_per_us) s_tsc_per_us = 1;
    char b[64]; ksprintf(b, "[perf] tsc %d MHz\n", (int)s_tsc_per_us);
    serial_write(b);
}

u64 perf_now_us(void) { return rdtsc() / s_tsc_per_us; }

/* -- frame cost + fps --------------------------------------------------- */
static perf_ring_t s_frames;
static u64 s_frame_t0;
static u32 s_frames_this_sec, s_fps;
static void bench_record(u32 us);   /* below */
void perf_frame_begin(void) { s_frame_t0 = perf_now_us(); }
void perf_frame_end(void) {
    u32 us = (u32)(perf_now_us() - s_frame_t0);
    perf_ring_push(&s_frames, us);
    s_frames_this_sec++;
    bench_record(us);   /* counts PRESENTED frames only, not loop iterations */
}

/* -- CPU busy % (fraction of wall time NOT spent in the loop's hlt) ------ */
static u64 s_idle_us, s_idle_t0, s_win_t0;
static u32 s_cpu_pct;
void perf_idle_begin(void) { s_idle_t0 = perf_now_us(); }
void perf_idle_end(void)   { s_idle_us += perf_now_us() - s_idle_t0; }
u32  perf_cpu_busy_pct(void) { return s_cpu_pct; }

/* -- HUD ---------------------------------------------------------------- */
static bool s_hud;
bool perf_hud_enabled(void) { return s_hud; }
void perf_hud_set(bool on)  { s_hud = on; }

void perf_hud_draw(void) {
    if (!s_hud) return;
    char b[96];
    ksprintf(b, "%d fps  avg %d.%d ms  p95 %d ms  cpu %d%%  heap %d MB",
             (int)s_fps,
             (int)(perf_ring_avg(&s_frames) / 1000), (int)(perf_ring_avg(&s_frames) / 100 % 10),
             (int)(perf_ring_pct(&s_frames, 95) / 1000),
             (int)s_cpu_pct, (int)(kmem_used() / (1024u * 1024u)));
    i32 w = gfx_str_width(b) + 16;
    i32 x = (i32)SCREEN_W - w - 12, y = TOPBAR_H + 8;
    gfx_rect_blend(x, y, w, 22, COL_BLACK, 170);
    gfx_str(x + 8, y + 4, b, COL_WHITE, COL_TRANSPARENT);
}

void perf_tick(void) {
    u64 now = perf_now_us();
    if (!s_win_t0) { s_win_t0 = now; return; }
    u64 span = now - s_win_t0;
    if (span < 1000000u) return;
    u64 idle = s_idle_us > span ? span : s_idle_us;
    s_cpu_pct = (u32)(100u - (idle * 100u / span));
    s_fps = s_frames_this_sec;
    s_frames_this_sec = 0; s_idle_us = 0; s_win_t0 = now;
    if (s_hud) {
        char b[128];
        ksprintf(b, "[perf] fps=%d avg_us=%d p95_us=%d worst_us=%d cpu=%d heap_kb=%d\n",
                 (int)s_fps, (int)perf_ring_avg(&s_frames), (int)perf_ring_pct(&s_frames, 95),
                 (int)perf_ring_max(&s_frames), (int)s_cpu_pct, (int)(kmem_used() / 1024u));
        serial_write(b);
    }
}

/* -- 10 s benchmark ------------------------------------------------------ */
#define BENCH_MS 10000u
static const i8 k_circle[16][2] = {
    {40,0},{37,15},{28,28},{15,37},{0,40},{-15,37},{-28,28},{-37,15},
    {-40,0},{-37,-15},{-28,-28},{-15,-37},{0,-40},{15,-37},{28,-28},{37,-15}};
static bool s_bench;
static u32  s_bench_t0, s_bench_i, s_bench_frames, s_bench_over, s_heap0;
static u64  s_bench_worst;
static perf_ring_t s_bench_ring;
static window_t *s_bw[4];
static i32 s_bx, s_by;

static window_t *bench_open(app_id_t a, const char *t) {
    i32 ww, wh; app_default_size(a, (i32)SCREEN_W, (i32)SCREEN_H, &ww, &wh);
    return wm_open(a, t, ((i32)SCREEN_W - ww) / 2, ((i32)SCREEN_H - wh) / 2, ww, wh);
}

void perf_bench_start(const char *url) {
    (void)url;   /* Task 20 makes the browser navigate to it */
    s_heap0 = kmem_used();
    s_bw[0] = bench_open(APP_TERMINAL, "Terminal");
    s_bw[1] = bench_open(APP_FILES,    "Files");
    s_bw[2] = bench_open(APP_SETTINGS, "Settings");
    s_bw[3] = bench_open(APP_BROWSER,  "Browser");
    if (s_bw[3]) { s_bx = s_bw[3]->rect.x; s_by = s_bw[3]->rect.y; }
    kmemset(&s_bench_ring, 0, sizeof(s_bench_ring));
    s_bench_frames = s_bench_over = 0; s_bench_worst = 0; s_bench_i = 0;
    s_bench_t0 = timer_ms(); s_bench = true;
    serial_write("[perf-bench] START\n");
}

bool perf_bench_active(void) { return s_bench; }

static void bench_record(u32 us) {
    if (!s_bench) return;
    perf_ring_push(&s_bench_ring, us);
    if (us > s_bench_worst) s_bench_worst = us;
    if (us > 33000u) s_bench_over++;
    s_bench_frames++;
}

/* Called once per loop iteration while active: moves the top window one step
 * around a circle (forcing a full recomposite). Frame stats are recorded by
 * perf_frame_end() -> bench_record(), so paced (skipped) iterations and
 * presented frames are never confused. */
void perf_bench_step(void) {
    if (!s_bench) return;
    if (s_bw[3] && s_bw[3]->active) {
        s_bw[3]->rect.x = s_bx + k_circle[s_bench_i % 16][0];
        s_bw[3]->rect.y = s_by + k_circle[s_bench_i % 16][1];
    }
    s_bench_i++;
    u32 el = timer_ms() - s_bench_t0;
    if (el < BENCH_MS) return;

    s_bench = false;
    u32 fps = s_bench_frames * 1000u / (el ? el : 1);
    u32 p95 = perf_ring_pct(&s_bench_ring, 95);
    bool pass = fps >= 30 && p95 <= 33000u;
    char b[200];
    ksprintf(b, "[perf-bench] RESULT fps=%d p95_ms=%d worst_ms=%d frames_over_33ms=%d "
                "heap_delta_kb=%d %s\n",
             (int)fps, (int)(p95 / 1000), (int)(s_bench_worst / 1000), (int)s_bench_over,
             (int)((i32)(kmem_used() - s_heap0) / 1024), pass ? "PASS" : "FAIL");
    serial_write(b);
    notify_push("Benchmark", pass ? "PASS (>=30 fps)" : "FAIL (<30 fps)",
                pass ? COL_GREEN : COL_RED);
    for (int i = 0; i < 4; i++) if (s_bw[i] && s_bw[i]->active) wm_close(s_bw[i]);
}
```

If `COL_GREEN`, `COL_RED`, `COL_BLACK`, `COL_WHITE` or `TOPBAR_H` are named differently in `gui/gui.h`, use the existing names (`grep -n "define COL_\|TOPBAR_H" gui/gui.h`).

Add `gui/perf_stats.c` and `gui/perf.c` to `C_SRC` in the Makefile, next to `gui/gfx.c`.

- [ ] **Step 6: Hook the main loop**

In `gui/gui.c` add `#include "perf.h"`. In `gui_run`:
- after `widgets_init();` add `perf_init();`
- in the key loop, next to the other Ctrl+Alt hotkeys, add

  ```c
  if (keyboard_alt_held() && keyboard_ctrl_held() && (kl == 'p' || c == 0x10)) {
      perf_hud_set(!perf_hud_enabled()); continue;
  }
  ```

- before `if (activity) needs_redraw = true;` add

  ```c
  #ifdef CAREOS_PERF_BENCH_AT_BOOT
  { static bool started = false; static u32 t_desk = 0;
    if (!t_desk) t_desk = timer_ms();
    if (!started && timer_ms() - t_desk > 3000) { started = true; perf_bench_start(NULL); } }
  #endif
  if (perf_bench_active()) { perf_bench_step(); activity = true; }
  ```

  (The HUD needs no extra redraws: it refreshes with the existing 250 ms heartbeat.)
- first statement inside `if (needs_redraw) {`: `perf_frame_begin();`
- after `gfx_ripples_draw();` add `perf_hud_draw();`
- right after `gfx_flip();` add `perf_frame_end();`
- replace the loop's final `__asm__ volatile("sti; hlt");` with

  ```c
  perf_idle_begin();
  __asm__ volatile("sti; hlt");
  perf_idle_end();
  perf_tick();
  ```

- [ ] **Step 7: Terminal `perf` command**

In `apps/app_terminal.c` `term_exec`, before the final unknown-command branch, add:

```c
    else if(!kstrcmp(cmd,"perf")){
        if(argc>=2 && !kstrcmp(argv[1],"on"))  { perf_hud_set(true);  win_append(w,"perf HUD on (Ctrl+Alt+P toggles)\n"); }
        else if(argc>=2 && !kstrcmp(argv[1],"off")) { perf_hud_set(false); win_append(w,"perf HUD off\n"); }
        else if(argc>=2 && !kstrcmp(argv[1],"bench")) {
            win_append(w,"running 10 s benchmark... result in a notification and on serial\n");
            perf_bench_start(argc>=3 ? argv[2] : NULL);
        } else win_append(w,"usage: perf on|off|bench [url]\n");
    }
```

and `#include "perf.h"` at the top.

- [ ] **Step 8: Add `tools/qa/perf-bench.sh`**

```bash
#!/usr/bin/env bash
# tools/qa/perf-bench.sh -- build a QA ISO that auto-logs-in and runs the 10 s
# compositor benchmark, boot it headless, print the result. Run in WSL from
# the repo root:  bash tools/qa/perf-bench.sh [MEM=2048M]
set -euo pipefail
MEM=${1:-2048M}
OUT=${QA_OUT:-../qa}; mkdir -p "$OUT"
make PERF_BENCH=1 QA_AUTOLOGIN=1 careos.iso
cp careos.iso "$OUT/careos-bench.iso"
make careos.iso                                   # restore the normal ISO
LOG="$OUT/perf-bench.log"; : > "$LOG"
timeout 900 qemu-system-x86_64 -m "$MEM" -smp 2 -cpu max -accel tcg,thread=multi \
  -cdrom "$OUT/careos-bench.iso" -vga std -display none -serial file:"$LOG" -no-reboot \
  -machine pc,usb=off -drive file=careos.img,format=raw,if=ide,index=0,snapshot=on \
  -netdev user,id=net0 -device e1000,netdev=net0 &
Q=$!
until grep -q '\[perf-bench\] RESULT' "$LOG" 2>/dev/null; do
  kill -0 $Q 2>/dev/null || { echo "QEMU exited early"; tail -40 "$LOG"; exit 1; }
  sleep 5
done
grep '\[perf-bench\]' "$LOG"
kill $Q 2>/dev/null || true
```

- [ ] **Step 9: Record the baseline**

Run (WSL): `bash tools/qa/perf-bench.sh`
Expected: a `[perf-bench] RESULT fps=… p95_ms=… … PASS|FAIL` line. **Write the numbers into the commit message.** This is the baseline every Phase B task is measured against. If you can, also run the bench in VirtualBox (`perf bench` in the Terminal) and record that number too: VirtualBox is where F2 matters.

- [ ] **Step 10: Commit**

```bash
git add gui/perf.c gui/perf.h gui/perf_stats.c gui/perf_stats.h tests/host/test_perf_stats.c \
        tools/qa/perf-bench.sh Makefile gui/gui.c apps/app_terminal.c
git commit -m "perf: frame-time HUD, CPU accounting, 10 s compositor benchmark (baseline: <numbers>)"
```

---

# Phase B — The 30 fps floor

### Task 4: Handle input before rendering; pace frames at 60 fps

**Files:**
- Modify: `gui/gui.c` (main loop order + pacing)
- Modify: `gui/gui.h` (`GUI_FRAME_MIN_MS`)

**Interfaces:**
- Consumes: `timer_ms()`, the `perf_*` hooks from Task 3.
- Produces: `#define GUI_FRAME_MIN_MS 16`. Mouse and keyboard are applied in the same iteration that presents their result.

- [ ] **Step 1: Move the mouse-routing block above the draw block**

In `gui_run`'s loop, cut the whole block that starts with the comment `/* Default the pointer to the arrow each frame; ...` and runs through the end of the `if (!notify_handle_mouse(&mouse)) { ... }` chain (currently after `gfx_flip()`). Paste it **immediately before** `if (activity) needs_redraw = true;`. The loop order is now: session/keys → `mouse_update` → idle checks/animations/ticks → **mouse routing** → `needs_redraw` decision → draw → idle `hlt`.

Inside that moved block the `launcher_open` and `taskbar_handle_mouse / desktop_handle_mouse / wm_handle_mouse` branches do not set `needs_redraw`. That's fine: `activity` is already true whenever the mouse moved or clicked (set right after `mouse_update`).

- [ ] **Step 2: Pace frames**

Add to `gui/gui.h`: `#define GUI_FRAME_MIN_MS 16   /* ~60 fps ceiling; input is still drained every iteration */`.

Wrap the draw block:

```c
            static u32 s_last_present = 0;
            if (needs_redraw && (timer_ms() - s_last_present) >= GUI_FRAME_MIN_MS) {
                ... existing draw block (perf_frame_begin .. perf_frame_end) ...
                s_last_present = timer_ms();
                needs_redraw = false;
            }
```

(`needs_redraw = false;` moves from inside the old block to after the timestamp. When a redraw is requested inside the 16 ms window it stays pending, and the `hlt` wakes on the next 1 ms tick to present it.)

- [ ] **Step 3: Build and boot**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1` → Expected `1/1`.

- [ ] **Step 4: Measure**

`bash tools/qa/perf-bench.sh` → Expected: fps ≤ 60 (the cap) and p95 no worse than the Task 3 baseline. Record it.

- [ ] **Step 5: Manual feel check (VirtualBox or `make run`)**

Drag a window quickly. It must track the pointer with no visible one-frame lag at the start of the drag. Clicking a titlebar button must react on press.

- [ ] **Step 6: Commit**

```bash
make
git add gui/gui.c gui/gui.h
git commit -m "perf(gui): route input before render; pace presents at 60 fps (bench: <numbers>)"
```

---

### Task 5: Write-combining framebuffer (PAT)

**Files:**
- Modify: `kernel/paging.c` (new `paging_map_framebuffer`)
- Modify: `include/kernel.h` (declaration)
- Modify: `kernel/kernel.c:490,510` (call it for the framebuffer)

**Interfaces:**
- Produces: `void paging_map_framebuffer(u32 phys_start, u32 size);` Maps the framebuffer's 2 MB pages write-combining through PAT entry 1. Falls back to `paging_map_mmio` (uncached) on CPUs without PAT.

- [ ] **Step 1: Implement**

In `kernel/paging.c`, after `paging_map_mmio`:

```c
#define MSR_IA32_PAT 0x277
static inline u64 rdmsr(u32 msr) {
    u32 lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
static inline void wrmsr(u32 msr, u64 v) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}
static bool cpu_has_pat(void) {
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    return (d >> 16) & 1u;
}

/* Map the linear framebuffer write-combining. Uncached (paging_map_mmio)
 * makes every flip 8 MB of serialised UC writes -- the dominant frame cost on
 * VirtualBox. PAT entry 1 is selected by PWT=1,PCD=0,PAT=0 and defaults to
 * write-through; CareOS sets PWT alone nowhere else, so repurpose it as WC.
 * Only the BSP runs, so one PAT write covers every CPU that executes. */
void paging_map_framebuffer(u32 phys_start, u32 size) {
    if (!cpu_has_pat()) { paging_map_mmio(phys_start, size); return; }
    u64 pat = rdmsr(MSR_IA32_PAT);
    pat = (pat & ~(0xFFULL << 8)) | (0x01ULL << 8);          /* PA1 = WC */
    __asm__ volatile("wbinvd" ::: "memory");
    wrmsr(MSR_IA32_PAT, pat);

    pde_t *pds[4] = { kernel_pd1, kernel_pd2, kernel_pd3, kernel_pd4 };
    u64 start = (u64)phys_start & ~0x1FFFFFULL;
    u64 end   = ((u64)phys_start + size + 0x1FFFFFULL) & ~0x1FFFFFULL;
    for (u64 p = start; p < end && p < 0x100000000ULL; p += 0x200000ULL) {
        u32 gb = (u32)(p >> 30), idx = (u32)((p >> 21) & 0x1FF);
        pds[gb][idx] = (pds[gb][idx] & ~(u64)PDE_PCD) | PDE_PWT;
        __asm__ volatile("invlpg (%0)" : : "r"(p) : "memory");
    }
    __asm__ volatile("wbinvd" ::: "memory");
    serial_write("[paging] framebuffer mapped write-combining (PAT1=WC)\n");
}
```

Declare it in `include/kernel.h` beside `paging_map_mmio`.

- [ ] **Step 2: Use it with the exact framebuffer size**

`kernel/kernel.c:510`: replace `paging_map_mmio((u32)fb_addr, fb_h * fb_pitch + 0x400000u);` with `paging_map_framebuffer((u32)fb_addr, fb_h * fb_pitch);`.
`kernel/kernel.c:490` (BGA path): replace `paging_map_mmio(bar0, (u32)got_h * fb_pitch + 0x400000u);` with `paging_map_framebuffer(bar0, (u32)got_h * fb_pitch);`.

Drop the extra `+ 0x400000u`. That padding reached 4 MB past the framebuffer and could have covered another device's registers, which must never be write-combined.

- [ ] **Step 3: Build and boot in QEMU**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1` → Expected `1/1`, and the log contains `framebuffer mapped write-combining`. QEMU TCG ignores cache attributes, so its bench numbers won't move. That's expected.

- [ ] **Step 4: Measure in VirtualBox**

Boot `careos.iso` in the VirtualBox VM (see the build/test workflow memory; `VBoxManage startvm --type headless`, serial to file). In the Terminal run `perf bench`. Expected: fps at least as high as the Task 3 VirtualBox baseline, normally much higher. Screenshot (`VBoxManage controlvm <vm> screenshotpng`) and confirm the desktop looks identical, with no tearing or colour garbage.

- [ ] **Step 5: Commit**

```bash
make
git add kernel/paging.c kernel/kernel.c include/kernel.h
git commit -m "perf(paging): map framebuffer write-combining via PAT (VBox bench: <before> -> <after>)"
```

---

### Task 6: Correct, pitch-aware present path + fast image blit

**Files:**
- Create: `gui/blit.c`, `gui/blit.h` (pure, host-tested)
- Create: `tests/host/test_blit.c`
- Modify: `gui/gfx.c` (`gfx_flip` uses `blit_copy_rows`; new `gfx_blit_argb`, `gfx_snapshot_rect`)
- Modify: `gui/gui.h` (declarations), `Makefile` (C_SRC, host test)

**Interfaces:**
- Produces (`gui/blit.h`):
  - `typedef struct { i32 x0, y0, x1, y1; } blit_box_t;`
  - `bool blit_clip(i32 dx, i32 dy, i32 sw, i32 sh, i32 cx, i32 cy, i32 cw, i32 ch, i32 tw, i32 th, blit_box_t *out);` — intersection of the dest rect, clip rect, and target bounds; false if empty.
  - `void blit_copy_rows(u8 *dst, u32 dst_pitch, u32 dst_bpp, const u32 *src, u32 src_w, i32 x, i32 y, i32 w, i32 h, u8 rs, u8 gs, u8 bs);` — copies a rect from a 0x00RRGGBB backbuffer to a framebuffer of any pitch, 24 or 32 bpp, and any channel shifts. `memcpy` rows when 32 bpp and shifts are 16/8/0.
- Produces (`gui/gui.h`):
  - `void gfx_blit_argb(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh, i32 clip_x, i32 clip_y, i32 clip_w, i32 clip_h);`
  - `void gfx_snapshot_rect(i32 x, i32 y, i32 w, i32 h, u32 *dst);` — copies target pixels into `dst` (w*h); out-of-bounds pixels become 0.

- [ ] **Step 1: Write the failing host tests**

`tests/host/test_blit.c`:

```c
#include "pure.h"
#include "blit.h"
#include <assert.h>

static void test_clip_inside(void){
    blit_box_t b; assert(blit_clip(10,10,5,5, 0,0,100,100, 100,100, &b));
    assert(b.x0==10 && b.y0==10 && b.x1==15 && b.y1==15);
}
static void test_clip_partial_and_empty(void){
    blit_box_t b;
    assert(blit_clip(-3,-3,10,10, 0,0,100,100, 100,100, &b));
    assert(b.x0==0 && b.y0==0 && b.x1==7 && b.y1==7);
    assert(blit_clip(0,0,50,50, 10,10,5,5, 100,100, &b));
    assert(b.x0==10 && b.x1==15);
    assert(!blit_clip(200,0,10,10, 0,0,100,100, 100,100, &b));
}
static void test_copy_rows_padded_pitch(void){
    u32 src[4*2] = {1,2,3,4, 5,6,7,8};
    u8 fb[2*32]; memset(fb, 0xEE, sizeof fb);             /* pitch 32 > 4*4 */
    blit_copy_rows(fb, 32, 32, src, 4, 0,0,4,2, 16,8,0);
    u32 *r0=(u32*)fb, *r1=(u32*)(fb+32);
    assert(r0[0]==1 && r0[3]==4 && r1[0]==5 && r1[3]==8);
    assert(fb[16]==0xEE);                                  /* padding untouched */
}
static void test_copy_rows_24bpp(void){
    u32 src[2] = {0x00112233, 0x00445566};
    u8 fb[6] = {0};
    blit_copy_rows(fb, 6, 24, src, 2, 0,0,2,1, 16,8,0);
    assert(fb[0]==0x33 && fb[1]==0x22 && fb[2]==0x11);
    assert(fb[3]==0x66 && fb[4]==0x55 && fb[5]==0x44);
}
static void test_copy_rows_bgr(void){
    u32 src[1] = {0x00AABBCC};
    u32 fb[1] = {0};
    blit_copy_rows((u8*)fb, 4, 32, src, 1, 0,0,1,1, 0,8,16);
    assert(fb[0] == 0x00CCBBAA);
}
int main(void){
    test_clip_inside(); test_clip_partial_and_empty();
    test_copy_rows_padded_pitch(); test_copy_rows_24bpp(); test_copy_rows_bgr();
    puts("blit OK"); return 0;
}
```

Makefile: `HT_SRC_blit := gui/blit.c`; append `blit` to `HOST_TESTS`.

- [ ] **Step 2: Run to verify it fails**

`make host-test` → Expected: fails, `blit.h` missing.

- [ ] **Step 3: Implement `gui/blit.{h,c}`**

`gui/blit.h` declares the interface above (include `"pure.h"`).

`gui/blit.c`:

```c
/* gui/blit.c -- clip math and backbuffer->framebuffer row copies (pure). */
#include "blit.h"

bool blit_clip(i32 dx, i32 dy, i32 sw, i32 sh, i32 cx, i32 cy, i32 cw, i32 ch,
               i32 tw, i32 th, blit_box_t *o) {
    i32 x0 = dx, y0 = dy, x1 = dx + sw, y1 = dy + sh;
    if (x0 < cx) x0 = cx;
    if (y0 < cy) y0 = cy;
    if (x1 > cx + cw) x1 = cx + cw;
    if (y1 > cy + ch) y1 = cy + ch;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > tw) x1 = tw;
    if (y1 > th) y1 = th;
    if (x1 <= x0 || y1 <= y0) return false;
    o->x0 = x0; o->y0 = y0; o->x1 = x1; o->y1 = y1;
    return true;
}

void blit_copy_rows(u8 *dst, u32 dst_pitch, u32 dst_bpp, const u32 *src, u32 src_w,
                    i32 x, i32 y, i32 w, i32 h, u8 rs, u8 gs, u8 bs) {
    bool native = (dst_bpp == 32 && rs == 16 && gs == 8 && bs == 0);
    for (i32 r = y; r < y + h; r++) {
        const u32 *s = src + (u32)r * src_w + (u32)x;
        if (native) {
            kmemcpy(dst + (u32)r * dst_pitch + (u32)x * 4u, s, (size_t)w * 4u);
            continue;
        }
        u32 bpp = dst_bpp / 8u;
        u8 *d = dst + (u32)r * dst_pitch + (u32)x * bpp;
        for (i32 i = 0; i < w; i++) {
            u32 c = s[i];
            u32 p = (((c >> 16) & 0xFF) << rs) | (((c >> 8) & 0xFF) << gs) | ((c & 0xFF) << bs);
            d[0] = (u8)p; d[1] = (u8)(p >> 8); d[2] = (u8)(p >> 16);
            if (bpp == 4) d[3] = 0;
            d += bpp;
        }
    }
}
```

- [ ] **Step 4: Run to verify the tests pass**

`make host-test` → Expected: `blit OK`.

- [ ] **Step 5: Use it in `gfx_flip`; add `gfx_blit_argb` and `gfx_snapshot_rect`**

In `gui/gfx.c` add `#include "blit.h"`. Replace the body of `gfx_flip` (and delete the unused `#ifdef __SSE2__` `gfx_flip_sse2`: it's dead under `-mno-sse2` and drops up to 3 pixels per dirty row) with:

```c
void gfx_flip(void) {
    if (!FRAMEBUFFER || !BACKBUFFER || gfx_direct_mode) { dirty_reset(); return; }
    u8 *fb = (u8 *)FRAMEBUFFER;
    if (dirty_full || dirty_count == 0) {
        blit_copy_rows(fb, SCREEN_PITCH, FB_BPP, BACKBUFFER, SCREEN_W,
                       0, 0, (i32)SCREEN_W, (i32)SCREEN_H, FB_R_SHIFT, FB_G_SHIFT, FB_B_SHIFT);
    } else {
        for (u32 i = 0; i < dirty_count; i++) {
            dirty_rect_t *d = &dirty_rects[i];
            blit_copy_rows(fb, SCREEN_PITCH, FB_BPP, BACKBUFFER, SCREEN_W,
                           d->x, d->y, d->w, d->h, FB_R_SHIFT, FB_G_SHIFT, FB_B_SHIFT);
        }
    }
    dirty_reset();
}
```

Add after it:

```c
/* Parameters are cx/cy/cw/ch so the file-scope gfx clip (clip_x..clip_h,
 * clip_active) stays visible and is honoured too. */
void gfx_blit_argb(i32 dx, i32 dy, const u32 *src, i32 sw, i32 sh,
                   i32 cx, i32 cy, i32 cw, i32 ch) {
    if (!g_target || !g_target->pixels || !src) return;
    if (clip_active) {
        blit_box_t c;
        if (!blit_clip(cx, cy, cw, ch, clip_x, clip_y, clip_w, clip_h,
                       (i32)g_target->w, (i32)g_target->h, &c)) return;
        cx = c.x0; cy = c.y0; cw = c.x1 - c.x0; ch = c.y1 - c.y0;
    }
    blit_box_t b;
    if (!blit_clip(dx, dy, sw, sh, cx, cy, cw, ch,
                   (i32)g_target->w, (i32)g_target->h, &b)) return;
    u32 st = g_target->pitch / 4u;
    for (i32 y = b.y0; y < b.y1; y++)
        kmemcpy(&g_target->pixels[(u32)y * st + (u32)b.x0],
                &src[(u32)(y - dy) * (u32)sw + (u32)(b.x0 - dx)], (size_t)(b.x1 - b.x0) * 4u);
    gfx_dirty(b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
}

void gfx_snapshot_rect(i32 x, i32 y, i32 w, i32 h, u32 *dst) {
    if (!dst || w <= 0 || h <= 0) return;
    kmemset(dst, 0, (size_t)w * (size_t)h * 4u);
    if (!g_target || !g_target->pixels) return;
    blit_box_t b;
    if (!blit_clip(x, y, w, h, x, y, w, h, (i32)g_target->w, (i32)g_target->h, &b)) return;
    u32 st = g_target->pitch / 4u;
    for (i32 r = b.y0; r < b.y1; r++)
        kmemcpy(&dst[(u32)(r - y) * (u32)w + (u32)(b.x0 - x)],
                &g_target->pixels[(u32)r * st + (u32)b.x0], (size_t)(b.x1 - b.x0) * 4u);
}
```

Declare both functions in `gui/gui.h` near the other `gfx_*` blits (the header may keep the descriptive `clip_x…clip_h` parameter names). Add `gui/blit.c` to `C_SRC`.

- [ ] **Step 6: Build, boot, screenshot**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1` → `1/1`. Take a QEMU screendump through the qa monitor scripts (see qa notes: socket in WSL `/tmp`, absolute screendump path) and confirm the desktop renders identically to before.

- [ ] **Step 7: Commit**

```bash
make
git add gui/blit.c gui/blit.h tests/host/test_blit.c gui/gfx.c gui/gui.h Makefile
git commit -m "fix(gfx): pitch/24bpp/BGR-correct flip; add gfx_blit_argb + gfx_snapshot_rect"
```

---

### Task 7: Hollow window shadows (don't blend under opaque bodies)

**Files:**
- Create: `gui/span.c`, `gui/span.h` (pure), `tests/host/test_span.c`
- Modify: `gui/gfx.c` (`gfx_rect_rounded_blend_hollow`, `gfx_shadow_soft_ex_hollow`)
- Modify: `gui/wm.c:689-693` (use hollow shadows), `gui/gui.h`, `Makefile`

**Interfaces:**
- Produces (`gui/span.h`): `u32 span_minus(i32 x, i32 len, i32 hx0, i32 hx1, i32 out_x[2], i32 out_len[2]);` — the parts of `[x, x+len)` outside `[hx0, hx1)`; returns 0, 1 or 2.
- Produces (`gui/gui.h`): `void gfx_shadow_soft_hollow(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy);` — same look as `gfx_shadow_soft_ex`, but it skips pixels the opaque rounded window body `(x,y,w,h,r)` will cover.

- [ ] **Step 1: Failing host test**

`tests/host/test_span.c`:

```c
#include "pure.h"
#include "span.h"
#include <assert.h>
int main(void){
    i32 ox[2], ol[2];
    assert(span_minus(0,10, 20,30, ox,ol)==1 && ox[0]==0 && ol[0]==10);   /* no overlap */
    assert(span_minus(0,100, 20,30, ox,ol)==2 && ox[0]==0 && ol[0]==20 && ox[1]==30 && ol[1]==70);
    assert(span_minus(25,3, 20,30, ox,ol)==0);                           /* fully hidden */
    assert(span_minus(10,15, 20,30, ox,ol)==1 && ox[0]==10 && ol[0]==10); /* left part */
    assert(span_minus(25,15, 20,30, ox,ol)==1 && ox[0]==30 && ol[0]==10); /* right part */
    assert(span_minus(0,10, 5,5, ox,ol)==1 && ol[0]==10);                /* empty hole */
    puts("span OK"); return 0;
}
```

Makefile: `HT_SRC_span := gui/span.c`; append `span`.

- [ ] **Step 2: Run to verify it fails**

`make host-test` → Expected: fails (missing header).

- [ ] **Step 3: Implement `gui/span.{h,c}`**

```c
/* gui/span.c -- subtract a hole from a horizontal span (pure). */
#include "span.h"
u32 span_minus(i32 x, i32 len, i32 hx0, i32 hx1, i32 ox[2], i32 ol[2]) {
    i32 x1 = x + len;
    if (len <= 0) return 0;
    if (hx1 <= hx0 || hx1 <= x || hx0 >= x1) { ox[0] = x; ol[0] = len; return 1; }
    u32 n = 0;
    if (hx0 > x)  { ox[n] = x;   ol[n] = hx0 - x;  n++; }
    if (hx1 < x1) { ox[n] = hx1; ol[n] = x1 - hx1; n++; }
    return n;
}
```

`gui/span.h` declares it (include `"pure.h"`).

- [ ] **Step 4: Run the tests to verify they pass**

`make host-test` → Expected: `span OK`.

- [ ] **Step 5: Hollow shadow in gfx.c**

```c
#include "span.h"

/* Rounded blend that skips the region an opaque rounded body (bx,by,bw,bh,br)
 * will paint over. Rows inside the body's straight section skip the full body
 * width; rows in its corner bands skip only the part between the corners, so
 * the shadow still shows through the transparent rounded corners. */
static void rounded_blend_hollow(i32 x, i32 y, i32 w, i32 h, i32 r, u32 color, u8 alpha,
                                 i32 bx, i32 by, i32 bw, i32 bh, i32 br) {
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (i32 row = 0; row < h; row++) {
        i32 dy = -1;
        if (row < r) dy = (r - 1) - row;
        else if (row >= h - r) dy = row - (h - r);
        i32 inset = 0;
        if (r > 0 && dy >= 0) inset = r - (i32)gfx_isqrt((u32)(r * r - dy * dy));
        i32 yy = y + row, hx0 = 0, hx1 = 0;
        if (yy >= by + br && yy < by + bh - br) { hx0 = bx; hx1 = bx + bw; }
        else if (yy >= by && yy < by + bh)     { hx0 = bx + br; hx1 = bx + bw - br; }
        i32 ox[2], ol[2];
        u32 n = span_minus(x + inset, w - 2 * inset, hx0, hx1, ox, ol);
        for (u32 k = 0; k < n; k++) blend_span(ox[k], yy, ol[k], color, alpha);
    }
    gfx_dirty(x, y, w, h);
}

void gfx_shadow_soft_hollow(i32 x, i32 y, i32 w, i32 h, i32 r, i32 blur, u8 alpha, i32 dy) {
    if (w <= 0 || h <= 0 || blur <= 0) return;
    const i32 L = 6;
    u32 denom = (u32)(L * (L + 1) / 2);
    for (i32 i = L; i >= 1; i--) {
        i32 s = blur * i / L;
        u32 a = (u32)alpha * (u32)(L - i + 1) / denom;
        if (a == 0) a = 1;
        rounded_blend_hollow(x - s, y - s + dy, w + 2 * s, h + 2 * s, r + s,
                             COL_SHADOW, (u8)a, x, y, w, h, r);
    }
}
```

Declare `gfx_shadow_soft_hollow` in `gui/gui.h`; add `gui/span.c` to `C_SRC`.

- [ ] **Step 6: Use it in `draw_window`**

`gui/wm.c` (≈689–693):

```c
    if (w->focused)
        gfx_shadow_soft_hollow(wx, wy, wd, ht, CDL_R_WINDOW,
                               CDL_SHADOW_BLUR, CDL_SHADOW_ALPHA, CDL_SHADOW_DY);
    else
        gfx_shadow_soft_hollow(wx, wy, wd, ht, CDL_R_WINDOW,
                               CDL_SHADOW_BLUR * 3 / 4, CDL_SHADOW_ALPHA / 2,
                               CDL_SHADOW_DY / 2);
```

**Exception:** while `w->opacity < 255` (fade animations) the body is faded, so the shadow under it would show. Keep the old full `gfx_shadow_soft`/`gfx_shadow_soft_ex` calls under `if (w->opacity < 255)` and use hollow only for settled windows.

- [ ] **Step 7: Build, screenshot compare, bench**

`make QA_AUTOLOGIN=1`, boot, screendump with two overlapping windows (the Terminal opens by default; open Files through Super → "files" → Enter). Compare to the Task 6 screenshot. Shadows must look the same, including at rounded corners. Then run `bash tools/qa/perf-bench.sh` and record p95. Expected: lower than Task 4.

- [ ] **Step 8: Commit**

```bash
make
git add gui/span.c gui/span.h tests/host/test_span.c gui/gfx.c gui/gui.h gui/wm.c Makefile
git commit -m "perf(wm): hollow window shadows skip pixels under opaque bodies (bench: <numbers>)"
```

---

### Task 8: Acceptance measurement, and the contingency per-window content cache

**Files:**
- (Measurement only) — none, unless the contingency runs.
- Contingency: Modify `gui/gui.h` (`window_t` fields), `gui/wm.c` (`draw_window`, open/close/resize), `apps/*.c` (dirty marks)

**Interfaces:**
- Contingency produces: `void wm_mark_content_dirty(window_t *w);` and window fields `u32 *content_px; i32 content_w, content_h; bool content_dirty; bool content_cacheable;`.

- [ ] **Step 1: Measure in both environments**

Run `bash tools/qa/perf-bench.sh` (QEMU) and `perf bench` in VirtualBox.
**Acceptance: `RESULT … PASS` (fps ≥ 30 and p95 ≤ 33 ms) in both.**

- [ ] **Step 2: Decide**

- Both PASS: record the numbers in `docs/superpowers/plans/2026-09-26-careos-perf-ram-qol.md` under this task ("Measured: QEMU … / VBox …"), commit, and **skip Steps 3–7**.
- Any FAIL: turn on the HUD (`perf on`), open each app alone, and note which one's frames exceed 33 ms. If it's the Browser, do Task 21 (browser snapshot cache) now and re-measure before continuing here. Otherwise continue.

- [ ] **Step 3 (contingency): Window fields**

Add to `window_t` in `gui/gui.h`:

```c
    /* Per-window content cache (Task 8 contingency): opaque apps render their
     * client area here only when content_dirty; otherwise it is blitted. */
    u32  *content_px;
    i32   content_w, content_h;
    bool  content_dirty;
    bool  content_cacheable;   /* false for translucent apps (Terminal <100% opacity) */
```

- [ ] **Step 4 (contingency): Snapshot-after-draw in `draw_window`**

In `gui/wm.c`, where `draw_window` dispatches the app draw (`switch (w->app) { case APP_TERMINAL: app_terminal_draw(w); ... }`), wrap it:

```c
    rect_t cr = wm_client_rect(w);
    bool cache_ok = w->content_cacheable && !transition && w->opacity == 255;
    if (cache_ok && (!w->content_px || w->content_w != cr.w || w->content_h != cr.h)) {
        if (w->content_px) kfree(w->content_px);
        w->content_px = (u32 *)kmalloc((size_t)cr.w * (size_t)cr.h * 4u);
        w->content_w = cr.w; w->content_h = cr.h; w->content_dirty = true;
    }
    if (cache_ok && w->content_px && !w->content_dirty) {
        gfx_blit_argb(cr.x, cr.y, w->content_px, cr.w, cr.h, cr.x, cr.y, cr.w, cr.h);
    } else {
        /* existing switch (w->app) { ... } draw dispatch, unchanged */
        if (cache_ok && w->content_px) {
            gfx_snapshot_rect(cr.x, cr.y, cr.w, cr.h, w->content_px);
            w->content_dirty = false;
        }
    }
```

(The snapshot is taken right after this window's own draw, before any higher window is composited. Because the body is opaque, the snapshot holds exactly the window's pixels.)
Free `content_px` in `wm_finish_close`. Add `void wm_mark_content_dirty(window_t *w){ if (w) w->content_dirty = true; }`.

- [ ] **Step 5 (contingency): Opt-in and dirty marks**

Set `content_cacheable = true` in `wm_open` for `APP_FILES, APP_SETTINGS, APP_EDITOR, APP_NOTES, APP_CALC, APP_USERS, APP_PKGMGR, APP_HELP, APP_ABOUT`. Leave the others false: animated apps (Clock, SysMon, NetMon, Maze, 3D, DOOM) redraw continuously, the Terminal is translucent, and the Browser has its own cache (Task 21).
Call `wm_mark_content_dirty(w)`:
- at the top of `wm_handle_key` for the target window
- in `wm_handle_mouse` whenever it dispatches a click or scroll to an app
- when the pointer moves over a cacheable window (hover effects)
- every 500 ms for the focused window (caret blink): in `gui.c` next to the 250 ms heartbeat, `if (now - last_slow >= 250) { ...; wm_mark_content_dirty(wm_focused()); }`

- [ ] **Step 6 (contingency): Re-measure**

Both benches must PASS. Also do the manual check: type in Notes and the Editor, click around Settings. Everything updates immediately.

- [ ] **Step 7: Commit**

```bash
make
git add -A gui apps docs/superpowers/plans/2026-09-26-careos-perf-ram-qol.md
git commit -m "perf: 30 fps floor verified (QEMU <n> fps, VBox <n> fps)"
```

---

# Phase C — RAM and storage

### Task 9: Stop allocating a screen-sized buffer per window

**Files:**
- Modify: `gui/wm.c:326-333` (remove the allocation)
- Modify: `apps/app_doom.c` (`app_doom_init` allocates its own)
- Modify: `apps/app_3d.c:40` (remove the leaking NULL assignment)

**Interfaces:**
- Consumes: `window_t.win_buffer` (`gfx_buffer_t`).
- Produces: `win_buffer.pixels` stays NULL for every app except DOOM.

- [ ] **Step 1: Measure the before**

With the HUD on (`perf on`), note the `heap` value. Then run `perf bench` and note `heap_delta_kb` in the serial RESULT line. The bench opens 4 windows and closes them, so a non-zero delta also exposes leaks.

- [ ] **Step 2: Remove the per-window allocation**

In `gui/wm.c` `wm_open`, delete the block from the `/* Allocate offscreen buffer */` comment through the closing `}` of `if (win->win_buffer.pixels) { kmemset(...) }`.

- [ ] **Step 3: DOOM allocates its own frame**

In `apps/app_doom.c` `app_doom_init(window_t *w)`, at the start:

```c
    /* Only DOOM needs an offscreen frame; wm_open no longer allocates one per
     * window (it cost w*h*4 bytes -- MBs -- for every app). */
    w->win_buffer.w = DOOMGENERIC_RESX;
    w->win_buffer.h = DOOMGENERIC_RESY;
    w->win_buffer.pitch = DOOMGENERIC_RESX * 4;
    w->win_buffer.pixels = (u32 *)kmalloc((size_t)DOOMGENERIC_RESX * DOOMGENERIC_RESY * 4);
    if (w->win_buffer.pixels)
        kmemset(w->win_buffer.pixels, 0, (size_t)DOOMGENERIC_RESX * DOOMGENERIC_RESY * 4);
```

`wm_finish_close` already frees `win_buffer.pixels`.

- [ ] **Step 4: Remove the 3D leak**

`apps/app_3d.c:40`: delete `w->win_buffer.pixels = NULL;` (the buffer is never allocated now, and the line was what leaked it before).

- [ ] **Step 5: Build, measure after, check DOOM**

`make`, boot (VirtualBox or `make run`), `perf on`. The idle heap is several MB lower with the default Terminal open. `perf bench` shows `heap_delta_kb` ≈ 0. Launch DOOM from the sidebar: it renders and plays. Launch and close 3D five times; the heap returns to the same value.

- [ ] **Step 6: Commit**

```bash
git add gui/wm.c apps/app_doom.c apps/app_3d.c
git commit -m "mem(wm): drop per-window screen-size buffer (DOOM-only); fix 3D leak (-<N> MB/window)"
```

---

### Task 10: Heap — O(1) stats, peak tracking, double-free guard, preemption-safe

**Files:**
- Create: `kernel/heap.c` (moved from `kernel/memory.c`), `include/heap_types.h`
- Create: `tests/host/test_heap.c`
- Modify: `kernel/memory.c` (remove heap code; `pmm_init` calls `kheap_init`), `include/kernel.h`, `Makefile`

**Interfaces:**
- Produces (`include/heap_types.h`): `block_hdr_t`, `HEAP_MAGIC` (moved verbatim from `kernel.h`; `kernel.h` includes this header).
- Produces (`kernel/heap.c`):
  - `void kheap_init(void *base, size_t size);`
  - `void *kmalloc(size_t);`
  - `void kfree(void *);`
  - `u32 kmem_used(void);`, O(1)
  - `u32 kmem_free_bytes(void);`, O(1)
  - `u32 kmem_peak(void);`
  - `u32 kmem_largest_free(void);`, O(n), diagnostics only
  - `size_t kheap_size(void);`
- Every `kmalloc`/`kfree` runs with interrupts disabled, and the caller's IF flag is restored afterwards.

- [ ] **Step 1: Failing host test**

`tests/host/test_heap.c`:

```c
#include "pure.h"
#include <assert.h>
#undef kmalloc   /* pure.h maps these to libc for OTHER tests; here we test ours */
#undef kfree
void  kheap_init(void *base, size_t size);
void *kmalloc(size_t); void kfree(void *);
u32 kmem_used(void); u32 kmem_free_bytes(void); u32 kmem_peak(void); u32 kmem_largest_free(void);

static unsigned char arena[1 << 20] __attribute__((aligned(16)));

int main(void){
    kheap_init(arena, sizeof arena);
    u32 free0 = kmem_free_bytes();
    assert(kmem_used() == 0);
    void *a = kmalloc(100), *b = kmalloc(1000), *c = kmalloc(10);
    assert(a && b && c && ((uintptr_t)a & 15) == 0);
    assert(kmem_used() == 112 + 1008 + 16);          /* 16-byte rounding */
    u32 peak = kmem_peak();
    kfree(b);
    assert(kmem_used() == 112 + 16);
    kfree(b);                                         /* double free: ignored */
    assert(kmem_used() == 112 + 16);
    kfree(a); kfree(c);
    assert(kmem_used() == 0);
    assert(kmem_peak() == peak);
    assert(kmem_free_bytes() == free0);               /* fully coalesced */
    assert(kmem_largest_free() == free0);
    assert(kmalloc(sizeof arena) == NULL);            /* too big */
    puts("heap OK"); return 0;
}
```

Makefile: `HT_SRC_heap := kernel/heap.c`; append `heap`.

- [ ] **Step 2: Run to verify it fails**

`make host-test` → Expected: link errors (`kheap_init` undefined).

- [ ] **Step 3: Create `include/heap_types.h`**

Move `block_hdr_t` and `HEAP_MAGIC` out of `include/kernel.h` into:

```c
#ifndef CAREOS_HEAP_TYPES_H
#define CAREOS_HEAP_TYPES_H
typedef struct block_hdr {
    u64              magic;
    u64              size;
    bool             free;
    u8               reserved[15];
    struct block_hdr *next;
    struct block_hdr *prev;
} block_hdr_t;
#define HEAP_MAGIC  0xC4E05AFE
#endif
```

and put `#include "heap_types.h"` where the struct was in `kernel.h`. (`kernel/libc_shim.c`'s `realloc` still sees it.)

- [ ] **Step 4: Implement `kernel/heap.c`**

Move `kmalloc`, `kfree`, `kmem_used`, `kmem_free_bytes` and the `heap_mem`/`heap_head` statics out of `kernel/memory.c` into `kernel/heap.c`, rewritten as:

```c
/* kernel/heap.c -- first-fit free-list heap with O(1) accounting.
 * Interrupts are masked around every operation: the scheduler preempts on
 * the timer IRQ, and the browser fetch worker (a second task) allocates. */
#include "pure.h"
#include "heap_types.h"
#ifdef HOST_TEST
#undef kmalloc   /* pure.h aliases these to libc; this file DEFINES them */
#undef kfree
#endif

#define HDR_SIZE  sizeof(block_hdr_t)
#define MIN_SPLIT (HDR_SIZE + 16)

static block_hdr_t *heap_head;
static size_t s_heap_size;
static u32 s_used, s_free, s_peak;

#ifdef HOST_TEST
static inline u64 irq_save(void) { return 0; }
static inline void irq_restore(u64 f) { (void)f; }
#else
static inline u64 irq_save(void) {
    u64 f; __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f;
}
static inline void irq_restore(u64 f) {
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}
#endif

void kheap_init(void *base, size_t size) {
    heap_head = (block_hdr_t *)base;
    heap_head->magic = HEAP_MAGIC;
    heap_head->size  = size - HDR_SIZE;
    heap_head->free  = true;
    heap_head->next  = heap_head->prev = NULL;
    s_heap_size = size;
    s_used = 0; s_peak = 0; s_free = (u32)heap_head->size;
}

size_t kheap_size(void) { return s_heap_size; }

void *kmalloc(size_t sz) {
    if (!sz) return NULL;
    sz = (sz + 15) & ~(size_t)15;
    u64 fl = irq_save();
    for (block_hdr_t *b = heap_head; b; b = b->next) {
        if (!b->free || b->size < sz) continue;
        if (b->size >= sz + MIN_SPLIT) {
            block_hdr_t *nb = (block_hdr_t *)((u8 *)b + HDR_SIZE + sz);
            nb->magic = HEAP_MAGIC; nb->size = b->size - sz - HDR_SIZE; nb->free = true;
            nb->next = b->next; nb->prev = b;
            if (b->next) b->next->prev = nb;
            b->next = nb; b->size = sz;
            s_free -= (u32)HDR_SIZE;            /* the new header came out of free space */
        }
        b->free = false;
        s_used += (u32)b->size; s_free -= (u32)b->size;
        if (s_used > s_peak) s_peak = s_used;
        irq_restore(fl);
        return (u8 *)b + HDR_SIZE;
    }
    irq_restore(fl);
    return NULL;
}

void kfree(void *ptr) {
    if (!ptr) return;
    u64 fl = irq_save();
    block_hdr_t *b = (block_hdr_t *)((u8 *)ptr - HDR_SIZE);
    if (b->magic != HEAP_MAGIC || b->free) {
        irq_restore(fl);
        serial_write("[heap] WARN: bad or double kfree ignored\n");
        return;
    }
    b->free = true;
    s_used -= (u32)b->size; s_free += (u32)b->size;
    if (b->next && b->next->free) {
        b->size += HDR_SIZE + b->next->size;
        b->next = b->next->next;
        if (b->next) b->next->prev = b;
        s_free += (u32)HDR_SIZE;
    }
    if (b->prev && b->prev->free) {
        b->prev->size += HDR_SIZE + b->size;
        b->prev->next = b->next;
        if (b->next) b->next->prev = b->prev;
        s_free += (u32)HDR_SIZE;
    }
    irq_restore(fl);
}

u32 kmem_used(void)       { return s_used; }
u32 kmem_free_bytes(void) { return s_free; }
u32 kmem_peak(void)       { return s_peak; }

u32 kmem_largest_free(void) {
    u32 m = 0;
    u64 fl = irq_save();
    for (block_hdr_t *b = heap_head; b; b = b->next)
        if (b->free && b->size > m) m = (u32)b->size;
    irq_restore(fl);
    return m;
}
```

In `kernel/memory.c`, keep `static u8 heap_mem[KERNEL_HEAP_SIZE] __attribute__((aligned(16)));`, and make `pmm_init` become `void pmm_init(void) { kheap_init(heap_mem, KERNEL_HEAP_SIZE); }`. Declare the new functions in `include/kernel.h` beside `kmem_used`. Add `kernel/heap.c` to `C_SRC`.

In the kernel build `pure.h` includes `kernel.h`, which provides `serial_write` and `bool`. For the host build, `pure.h` stubs `serial_write`.

- [ ] **Step 5: Run the tests**

`make host-test` → Expected: `heap OK` (ASan clean).

- [ ] **Step 6: Surface peak and fragmentation**

In `apps/app_terminal.c`'s `free` command, add a line after the `Mem:` row:

```c
        kutoa(kmem_peak()/1024,b,10); win_append(w,"Peak: "); win_append(w,b); win_append(w,"K  largest free: ");
        kutoa(kmem_largest_free()/1024,b,10); win_append(w,b); win_append(w,"K\n");
```

- [ ] **Step 7: Build, boot, run DOOM + bench**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1` → `1/1`. `bash tools/qa/perf-bench.sh` still PASSes (the O(1) `kmem_used` removes a list walk per HUD refresh). In VirtualBox, run DOOM for 30 s, then run `free` in the Terminal; no `[heap] WARN` appears on serial.

- [ ] **Step 8: Commit**

```bash
make
git add kernel/heap.c kernel/memory.c include/heap_types.h include/kernel.h tests/host/test_heap.c apps/app_terminal.c Makefile
git commit -m "mem(heap): O(1) stats, peak/largest-free, double-free guard, IRQ-safe alloc"
```

---

### Task 11: Growable window text buffer; the Editor never truncates files

**Files:**
- Create: `gui/textbuf.c`, `gui/textbuf.h` (pure), `tests/host/test_textbuf.c`
- Modify: `gui/gui.h` (`window_t.text_buf` becomes a pointer, plus `text_cap`; `WIN_TEXT_MAX`)
- Modify: `gui/wm.c` (allocate on open, free on close)
- Modify: `apps/apps_common.h` (`win_append`, `win_reserve`)
- Modify: `apps/app_editor.c:118,425,474,523,567`, `apps/app_notes.c:153,158`
- Modify: `Makefile`

**Interfaces:**
- Produces (`gui/textbuf.h`): `bool tb_reserve(char **buf, u32 *cap, u32 need, u32 max);` — grows `*buf` (keeping its contents) so that `*cap >= need`; false if `need > max` or allocation failed (buffer unchanged).
- Produces (`apps/apps_common.h`): `static inline bool win_reserve(window_t *w, u32 need);`
- Produces (`gui/gui.h`): `#define WIN_TEXT_BUF 4096` (initial capacity), `#define WIN_TEXT_MAX (1024u*1024u)` (hard ceiling per window).

- [ ] **Step 1: Failing host test**

`tests/host/test_textbuf.c`:

```c
#include "pure.h"
#include "textbuf.h"
#include <assert.h>
int main(void){
    char *b = NULL; u32 cap = 0;
    assert(tb_reserve(&b, &cap, 10, 1000) && cap >= 10);
    strcpy(b, "hello");
    assert(tb_reserve(&b, &cap, 600, 1000) && cap >= 600);
    assert(strcmp(b, "hello") == 0);                 /* contents preserved */
    u32 before = cap;
    assert(tb_reserve(&b, &cap, 5, 1000) && cap == before);   /* no shrink */
    assert(!tb_reserve(&b, &cap, 1001, 1000));       /* over max */
    assert(strcmp(b, "hello") == 0 && cap == before);
    assert(tb_reserve(&b, &cap, 1000, 1000) && cap == 1000);  /* exactly max */
    free(b);
    puts("textbuf OK"); return 0;
}
```

Makefile: `HT_SRC_textbuf := gui/textbuf.c`; append `textbuf`.

- [ ] **Step 2: Run to verify it fails**

`make host-test` → fails (missing header).

- [ ] **Step 3: Implement**

```c
/* gui/textbuf.c -- geometric growth for heap text buffers (pure). */
#include "textbuf.h"
bool tb_reserve(char **buf, u32 *cap, u32 need, u32 max) {
    if (need <= *cap) return true;
    if (need > max) return false;
    u32 nc = *cap ? *cap : 256;
    while (nc < need) nc = (nc > max / 2) ? max : nc * 2;
    char *nb = (char *)kmalloc(nc);
    if (!nb) return false;
    if (*buf) { kmemcpy(nb, *buf, *cap); kfree(*buf); }
    else nb[0] = '\0';
    *buf = nb; *cap = nc;
    return true;
}
```

`gui/textbuf.h` declares it (include `"pure.h"`). Add `gui/textbuf.c` to `C_SRC`.

- [ ] **Step 4: Run to verify it passes**

`make host-test` → `textbuf OK`.

- [ ] **Step 5: `window_t` field change**

In `gui/gui.h`, replace `char      text_buf[4096];` with

```c
    char     *text_buf;        /* heap; grows via win_reserve() up to WIN_TEXT_MAX */
    u32       text_cap;
```

and next to `#define WIN_TEXT_BUF 4096` add `#define WIN_TEXT_MAX (1024u * 1024u)`.
Add `#include "textbuf.h"` to `gui/gui.h`.

In `gui/wm.c` `wm_open`, right after `kmemset(win, 0, sizeof(window_t));`:

```c
        win->text_buf = (char *)kmalloc(WIN_TEXT_BUF);
        win->text_cap = win->text_buf ? WIN_TEXT_BUF : 0;
        if (win->text_buf) kmemset(win->text_buf, 0, WIN_TEXT_BUF);
```

(Zero-filled, because Paint uses `text_buf` as a 64×64 canvas and NetMon uses it as history bytes, and both relied on the old zeroed struct.) In `wm_finish_close` add `if (w->text_buf) { kfree(w->text_buf); w->text_buf = NULL; w->text_cap = 0; }`.

`wm_open` failing to allocate leaves `text_buf` NULL. Guard in `win_append` (next step). Apps that index `text_buf` directly (Paint, NetMon) must check `if (!w->text_buf) return;` at the top of their draw/click functions: add that line to `app_paint_draw`, `app_paint_click`, `app_netmon_draw` and `app_netmon_tick`.

- [ ] **Step 6: `win_append`/`win_reserve`**

Replace `win_append` in `apps/apps_common.h`:

```c
static inline bool win_reserve(window_t *w, u32 need) {
    return tb_reserve(&w->text_buf, &w->text_cap, need, WIN_TEXT_MAX);
}
static inline void win_append(window_t *w, const char *s) {
    if (!w->text_buf) return;
    u32 n = (u32)kstrlen(s);
    if (!win_reserve(w, w->text_len + n + 1))
        n = (w->text_cap > w->text_len + 1) ? w->text_cap - w->text_len - 1 : 0;
    kmemcpy(w->text_buf + w->text_len, s, n);
    w->text_len += n;
    w->text_buf[w->text_len] = '\0';
}
```

`win_clear` gains `if (!w->text_buf) return;` before writing `text_buf[0]`.

- [ ] **Step 7: Editor and Notes use the growable buffer**

Replace each fixed-limit check:
- `apps/app_editor.c:118` `if (new_len >= WIN_TEXT_BUF - 1) return;` → `if (!win_reserve(w, new_len + 1)) return;`
- `apps/app_editor.c:474` and `:523` `if (w->text_len + l < WIN_TEXT_BUF - 1) {` → `if (win_reserve(w, w->text_len + l + 1)) {`
- `apps/app_notes.c:153` same replacement. `apps/app_notes.c:158` `if(w->text_len<WIN_TEXT_BUF-1){` → `if(win_reserve(w, w->text_len + 2)){`
- `apps/app_editor.c:425` and `:567` (file load):

  ```c
  if (f->size + 1 > WIN_TEXT_MAX || !win_reserve(w, f->size + 1)) {
      notify_push("Editor", "File too large to edit (limit 1 MB)", g_theme->warning);
      return;   /* do NOT open a truncated copy that Save would write back */
  }
  u32 load_len = f->size;
  ```

  At `:567` the variable is `ch`, not `f`; keep the surrounding `if (!ch->data) load_len = 0;` logic after it. Read both sites before editing: the `return` must leave the Editor on its previous document, so if the load code sets `editor_path` before copying, move the size check above that assignment.

- [ ] **Step 8: Build and test with a big file**

`make`, boot (VirtualBox or `make run`), then:
1. In the Terminal, run `help` about 20 times. Output keeps appearing past 4 KB, which proves `win_append` grows.
2. With the input line empty, press Ctrl+C to copy the whole Terminal buffer. (The clipboard is `CLIPBOARD_SIZE` bytes; if that's under 8 KB, press Enter on `help` fewer times, but keep it above 4 KB.)
3. Open the Editor, paste with Ctrl+V, save as `/root/big.txt`, and close the Editor.
4. Reopen `/root/big.txt` from Files. Expected: the whole text is present, the last line matches the last `help` line, and the Files size column shows more than 4 KB.
5. Open a file larger than 1 MB, if one exists (e.g. write one with the Care-language `print` loop). Expected: the "File too large to edit" toast, and the Editor keeps its previous document.

- [ ] **Step 9: Commit**

```bash
git add gui/textbuf.c gui/textbuf.h tests/host/test_textbuf.c gui/gui.h gui/wm.c apps Makefile
git commit -m "fix(apps): heap-growable window text; Editor refuses truncated opens (no silent data loss)"
```

---

### Task 12: PMM honours the multiboot2 memory map

**Files:**
- Modify: `kernel/paging.c` (usable/reserved range tables, `pmm_add_usable`, `pmm_reserve_range`, `pmm_apply_map`)
- Modify: `kernel/kernel.c` (parse MB2 tag 6 right after `paging_init()`; reserve the MBI)
- Modify: `include/kernel.h`

**Interfaces:**
- Produces:
  - `void pmm_add_usable(u64 base, u64 len);`
  - `void pmm_reserve_range(u64 base, u64 len);`
  - `void pmm_apply_map(void);` — called once, after `paging_init()` and the map parse and before anything allocates a frame. Marks every free frame that's outside usable RAM, or inside a reserved range, as used, and logs how much was withdrawn. With no map it only applies the reserved ranges.

- [ ] **Step 1: Record the before**

Boot with `-m 1024M`: `bash tools/qa/boot-check.sh 1 1024M`, then `grep "\[pmm\]" ../qa/boot-1.log`. Note the free-frame MiB. It will claim close to 4096 − reserved: **wrong** on a 1 GB VM.

- [ ] **Step 2: Range tables and `pmm_apply_map` in paging.c**

After the `frame_set`/`frame_clear` helpers:

```c
#define PMM_MAX_RANGES 32
static struct { u64 base, end; } s_usable[PMM_MAX_RANGES], s_resv[8];
static u32 s_nusable, s_nresv;

void pmm_add_usable(u64 base, u64 len) {
    if (s_nusable < PMM_MAX_RANGES) { s_usable[s_nusable].base = base; s_usable[s_nusable].end = base + len; s_nusable++; }
}
void pmm_reserve_range(u64 base, u64 len) {
    if (s_nresv < 8) { s_resv[s_nresv].base = base; s_resv[s_nresv].end = base + len; s_nresv++; }
}
/* No map at all (legacy loader): keep the old whole-4GB assumption. */
static bool frame_usable(u32 f) {
    u64 a = (u64)f * PAGE_SIZE, e = a + PAGE_SIZE;
    for (u32 i = 0; i < s_nresv; i++) if (a < s_resv[i].end && e > s_resv[i].base) return false;
    if (!s_nusable) return true;
    for (u32 i = 0; i < s_nusable; i++) if (a >= s_usable[i].base && e <= s_usable[i].end) return true;
    return false;
}

/* Withdraw every free frame the firmware map says is not RAM (or that we
 * reserved). Runs once, before the first pmm_alloc_frame(). */
void pmm_apply_map(void) {
    u32 withdrawn = 0;
    for (u32 f = 0; f < FRAME_COUNT; f++) {
        if (phys_bitmap[f / 32] & (1u << (f % 32))) continue;   /* already used */
        if (frame_usable(f)) continue;
        frame_set(f); phys_free_frames--; withdrawn++;
    }
    char b[96];
    ksprintf(b, "[pmm] map applied: withdrew %d MiB, %d MiB free\n",
             (int)(withdrawn / 256u), (int)(phys_free_frames / 256u));
    serial_write(b);
}
```

Declare the three public functions in `include/kernel.h` next to `paging_init`. `paging_init` itself is unchanged.

- [ ] **Step 3: Parse tag 6 right after `paging_init()` in kernel.c**

Immediately after `paging_init();       slog_ok("Paging");` (≈ line 228), insert the block below. It runs *after* `paging_init`, which identity-maps all of 0–4 GB, so the MBI is readable wherever GRUB put it. Nothing allocates a frame between `paging_init` and this block.

```c
    /* Memory map (MB2 tag 6) -> PMM, so frames that do not exist or that sit
     * on the PCI hole (framebuffer, NIC BARs) are never handed out. Also keep
     * the MBI itself out of circulation; it is parsed again for the FB later. */
    if (mbi_addr) {
        u32 total = *(u32 *)(uintptr_t)mbi_addr;
        pmm_reserve_range(mbi_addr, total);
        u64 off = 8, usable = 0;
        while (off < total) {
            u32 *tag = (u32 *)(uintptr_t)(mbi_addr + off);
            u32 type = tag[0], size = tag[1];
            if (type == 0) break;
            if (type == 6) {
                u32 esz = tag[2];
                for (u64 e = 16; e + esz <= size; e += esz) {
                    u64 *ent = (u64 *)(uintptr_t)(mbi_addr + off + e);
                    u32 etype = *(u32 *)(ent + 2);
                    if (etype == 1) { pmm_add_usable(ent[0], ent[1]); usable += ent[1]; }
                }
            }
            off += (size + 7u) & ~7u;
        }
        slog_u32("  RAM usable (MiB) = ", (u32)(usable >> 20));
    }
    pmm_apply_map();
```

(`slog_u32` is the existing boot logger used for FB fields.)

- [ ] **Step 4: Build and boot at 1 GB and 2 GB**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1 1024M && grep -E "RAM usable|\[pmm\]" ../qa/boot-1.log`
Expected: `RAM usable` ≈ 1023, and the `[pmm] map applied` line reports a free count below 1024 − (reserved MiB). Repeat with `2048M`; that must also reach the desktop.

- [ ] **Step 5: Isolation still works (smoke)**

`make SMOKE=1 QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 3 1024M` then `grep isolation-test ../qa/boot-*.log`.
Expected: `[isolation-test] PASS` in each run that completed. Then rebuild normally with `make`.

- [ ] **Step 6: Commit**

```bash
make
git add kernel/paging.c kernel/kernel.c include/kernel.h
git commit -m "fix(pmm): honour the multiboot2 memory map; never hand out PCI-hole/nonexistent frames"
```

---

### Task 13: Right-size the kernel heap from measured peak

**Files:**
- Modify: `include/kernel.h` (`KERNEL_HEAP_SIZE`, stale comments)
- Modify: `apps/app_sysmon.c`, `gui/widgets.c`, `apps/app_terminal.c` (use `kheap_size()`)

**Interfaces:**
- Consumes: `kmem_peak()`, `kheap_size()` (Task 10).

- [ ] **Step 1: Measure peak under the heaviest load**

In VirtualBox (or `make run`): open Terminal, Files, Settings, Browser (load a page), Paint, Editor, then DOOM; play 60 s; run `perf bench`. Then run `free` in the Terminal and read `Peak:`. Record it.

- [ ] **Step 2: Choose the size**

Set `KERNEL_HEAP_SIZE` to the smallest of 128/192/256/384 MB that is ≥ **2 × measured peak** (the headroom covers editor files up to 1 MB each and the image cache budget, 32 MB). Example: a measured peak of 70 MB gives `(192*1024*1024)`.
Edit `include/kernel.h:140`, and fix the stale comments: `:137` ("512 MB against the 4 GB") and `:249` (which claims 192 MiB) must state the new number and cite this measurement.

- [ ] **Step 3: Use the runtime size in meters**

Replace `KERNEL_HEAP_SIZE` with `kheap_size()` in `apps/app_sysmon.c:7,65`, `gui/widgets.c:257` and `apps/app_terminal.c:358`, keeping the existing u64 math in widgets.c.

- [ ] **Step 4: Verify on a 1 GB VM**

`make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 3 1024M` → `3/3`. Boot time to `entering main loop` should be shorter than the Task 12 log, since there is less `.bss` to zero. Compare the serial timestamps, or wall time between runs.

- [ ] **Step 5: Commit**

```bash
make
git add include/kernel.h apps/app_sysmon.c gui/widgets.c apps/app_terminal.c
git commit -m "mem: kernel heap 512 MB -> <N> MB (2x measured peak <P> MB); meters use kheap_size()"
```

---

### Task 14: Slimmer ISO and host disk cleanup

**Files:**
- Modify: `Makefile` (`careos.iso` rule)

**Interfaces:** none.

- [ ] **Step 1: Strip debug info from the ISO copy only**

In the `careos.iso:` rule, replace `@cp kernel/kernel.elf iso/boot/kernel.elf` with:

```make
	@objcopy --strip-debug kernel/kernel.elf iso/boot/kernel.elf
	@echo "  ELF   $$(du -h kernel/kernel.elf | cut -f1) -> $$(du -h iso/boot/kernel.elf | cut -f1) (debug kept in kernel/kernel.elf for gdb)"
```

`make debug` keeps using `kernel/kernel.elf` for symbols.

- [ ] **Step 2: Build and compare sizes**

`make` → Expected: the ISO is smaller than 47 MB (it was 47,190,016 bytes). Record both numbers. Boot check: `make QA_AUTOLOGIN=1 && bash tools/qa/boot-check.sh 1` → `1/1`, then run `make` again.

- [ ] **Step 3: Host cleanup: list, ask, then delete**

Run and show the user:

```bash
du -sh out/* .claude/worktrees/* 2>/dev/null
git worktree list
git branch --merged fix/stability-qol
```

Ask the user, path by path, whether to delete:
- `out/CareOS-2026.05.05-x86_64.iso` through `out/CareOS-2026.06.11-x86_64.iso` (≈ 11 GB of old KDE-distro ISOs)
- merged worktrees (`git worktree remove <path>` only for branches listed as merged)

Delete **only** the paths the user approves. This task never deletes anything by default.

- [ ] **Step 4: Commit**

```bash
git add Makefile
git commit -m "build: strip debug info from the ISO kernel (<old> -> <new> MB)"
```

---

### Task 15 (gated): QOI-compressed icon archive

**Files:**
- Create: `tools/repack-cra.py`, `tools/test_repack_cra.py`
- Modify: `gui/image_qoi.c`, `gui/image_qoi.h` (`qoi_decode_argb`), `gui/image.h` (`CRI_ENC_QOI`), `gui/image.c` (decode branch), `tests/host/test_qoi.c`

**Interfaces:**
- Produces:
  - `#define CRI_ENC_QOI 2u`
  - `int qoi_decode_argb(const u8 *in, u32 in_len, u32 *out_px, u32 out_cap, u32 *w, u32 *h);`, same as `qoi_decode` but keeps alpha (`0xAARRGGBB`)
  - `python3 tools/repack-cra.py IN.cra OUT.cra [--measure]`

- [ ] **Step 1: Measure first (the gate)**

Write `tools/repack-cra.py` (Step 3), then run `python3 tools/repack-cra.py assets/careos-icons.cra /mnt/d/.../qa/icons-qoi.cra --measure`. It prints `raw=<bytes> qoi=<bytes> saving=<pct>%`.
**If the saving is below 25 %, stop this task**: revert the tool, and note "QOI repack measured <pct>%, not worth it" in the plan. Otherwise continue.

- [ ] **Step 2: Host test for alpha-preserving QOI decode**

Append to `tests/host/test_qoi.c` `main()`, before the final `printf`:

```c
  {
    /* 1x1 half-transparent green via QOI_OP_RGBA */
    u8 s2[] = {'q','o','i','f', 0,0,0,1, 0,0,0,1, 4,0, 0xff,0,255,0,128, 0,0,0,0,0,0,0,1};
    u32 px2[1]={0}, w2=0, h2=0;
    extern int qoi_decode_argb(const u8*,u32,u32*,u32,u32*,u32*);
    if (qoi_decode_argb(s2,sizeof(s2),px2,sizeof(px2),&w2,&h2)!=0 || px2[0]!=0x8000FF00u)
      { printf("FAIL argb px=0x%08x\n",px2[0]); return 1; }
  }
```

Run `make host-test` → Expected FAIL (undefined `qoi_decode_argb`).

- [ ] **Step 3: Implement decoder variant + repack tool**

In `gui/image_qoi.c`, rename the body of `qoi_decode` to `static int qoi_decode_impl(const u8 *in, u32 in_len, u32 *out_px, u32 out_cap, u32 *out_w, u32 *out_h, bool keep_alpha)` and change the store to

```c
        out_px[out_i++] = (keep_alpha ? ((u32)a << 24) : 0u) | ((u32)r<<16) | ((u32)g<<8) | b;
```

then

```c
int qoi_decode(const u8 *in, u32 in_len, u32 *o, u32 cap, u32 *w, u32 *h)      { return qoi_decode_impl(in, in_len, o, cap, w, h, false); }
int qoi_decode_argb(const u8 *in, u32 in_len, u32 *o, u32 cap, u32 *w, u32 *h) { return qoi_decode_impl(in, in_len, o, cap, w, h, true); }
```

Declare it in `gui/image_qoi.h`. If `bool` isn't available under `HOST_TEST` in that file, add `#include <stdbool.h>` inside its `HOST_TEST` block.

`tools/repack-cra.py`:

```python
#!/usr/bin/env python3
"""Re-encode every .cri entry of a .cra icon archive as QOI (CRI_ENC_QOI=2)
when that is smaller than its current payload. No SVG sources needed.
Usage: repack-cra.py IN.cra OUT.cra [--measure]"""
import struct, sys

CRI_HDR, CRA_HDR, CRA_ENT, NAME_MAX = 16, 16, 60, 48
ENC_RAW, ENC_RLE, ENC_QOI = 0, 1, 2

def decode_cri(blob):
    w, h, enc, fl, _r, plen = struct.unpack_from("<HHBBHI", blob, 4)
    p = blob[CRI_HDR:CRI_HDR + plen]
    if enc == ENC_RAW:
        raw = p[:w * h * 4]
    elif enc == ENC_RLE:
        out, i = bytearray(), 0
        while len(out) < w * h * 4 and i < len(p):
            ctl = p[i]; i += 1; run = (ctl & 0x7F) + 1
            if ctl & 0x80: out += p[i:i + 4] * run; i += 4
            else: out += p[i:i + run * 4]; i += run * 4
        raw = bytes(out[:w * h * 4])
    else:
        return None
    return w, h, fl, raw                       # raw is B,G,R,A per pixel

def qoi_encode(w, h, bgra):
    out = bytearray(b"qoif" + struct.pack(">II", w, h) + bytes([4, 0]))
    idx = [(0, 0, 0, 0)] * 64
    pr, pg, pb, pa = 0, 0, 0, 255
    run = 0
    n = w * h
    for k in range(n):
        b, g, r, a = bgra[k * 4:k * 4 + 4]
        if (r, g, b, a) == (pr, pg, pb, pa):
            run += 1
            if run == 62 or k == n - 1: out.append(0xC0 | (run - 1)); run = 0
            continue
        if run: out.append(0xC0 | (run - 1)); run = 0
        h6 = (r * 3 + g * 5 + b * 7 + a * 11) % 64
        if idx[h6] == (r, g, b, a):
            out.append(h6)
        else:
            idx[h6] = (r, g, b, a)
            if a == pa:
                dr, dg, db = (r - pr + 128) % 256 - 128, (g - pg + 128) % 256 - 128, (b - pb + 128) % 256 - 128
                dr_dg, db_dg = dr - dg, db - dg
                if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                    out.append(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2))
                elif -32 <= dg <= 31 and -8 <= dr_dg <= 7 and -8 <= db_dg <= 7:
                    out += bytes([0x80 | (dg + 32), (dr_dg + 8) << 4 | (db_dg + 8)])
                else:
                    out += bytes([0xFE, r, g, b])
            else:
                out += bytes([0xFF, r, g, b, a])
        pr, pg, pb, pa = r, g, b, a
    out += b"\0" * 7 + b"\1"
    return bytes(out)

def main(argv):
    src, dst = argv[1], argv[2]
    measure = "--measure" in argv
    data = open(src, "rb").read()
    count, total, _ = struct.unpack_from("<III", data, 4)
    entries, raw_sum, new_sum = [], 0, 0
    for i in range(count):
        e = CRA_HDR + i * CRA_ENT
        name = data[e:e + NAME_MAX].rstrip(b"\0").decode()
        off, ln, w, h = struct.unpack_from("<IIHH", data, e + NAME_MAX)
        blob = data[off:off + ln]
        dec = decode_cri(blob)
        payload = blob
        if dec:
            cw, ch, fl, raw = dec
            q = qoi_encode(cw, ch, raw)
            if len(q) + CRI_HDR < len(blob):
                payload = b"CRI1" + struct.pack("<HHBBHI", cw, ch, ENC_QOI, fl, 0, len(q)) + q
        raw_sum += len(blob); new_sum += len(payload)
        entries.append((name, payload, w, h))
    print(f"raw={raw_sum} qoi={new_sum} saving={100 - new_sum * 100 // max(raw_sum, 1)}%")
    if measure:
        return 0
    open(dst, "wb").write(build_cra(entries))
    return 0

def build_cra(entries):
    table_bytes = CRA_HDR + len(entries) * CRA_ENT
    offset = (table_bytes + 3) & ~3
    table, blob = bytearray(), bytearray()
    for name, payload, w, h in entries:
        blob += b"\0" * ((-len(blob)) & 3)
        table += name.encode().ljust(NAME_MAX, b"\0") + struct.pack("<IIHH", offset + len(blob), len(payload), w, h)
        blob += payload
    return bytes(b"CRA1" + struct.pack("<III", len(entries), offset + len(blob), 0)
                 + table + b"\0" * (offset - table_bytes) + blob)

if __name__ == "__main__":
    sys.exit(main(sys.argv))
```

(`build_cra` here mirrors `tools/gen-icons.py:build_cra`, whose layout must match `gui/resource_cache.h`. It's duplicated rather than imported because `gen-icons.py` has a hyphenated name and imports Pillow at module load.)

`tools/test_repack_cra.py`:

```python
import struct, importlib.util, pathlib
spec = importlib.util.spec_from_file_location("rp", pathlib.Path(__file__).with_name("repack-cra.py"))
rp = importlib.util.module_from_spec(spec); spec.loader.exec_module(rp)

def test_roundtrip_header_and_size():
    w, h = 8, 8
    raw = bytes([10, 20, 30, 255]) * (w * h)            # flat colour: QOI -> tiny
    cri = b"CRI1" + struct.pack("<HHBBHI", w, h, 0, 0, 0, len(raw)) + raw
    cra = rp.build_cra([("x", cri, w, h)])
    count, total, _ = struct.unpack_from("<III", cra, 4)
    assert count == 1 and total == len(cra)
    q = rp.qoi_encode(w, h, raw)
    assert q[:4] == b"qoif" and len(q) < len(raw)

if __name__ == "__main__":
    test_roundtrip_header_and_size(); print("repack OK")
```

Run: `python3 tools/test_repack_cra.py` → `repack OK`.

- [ ] **Step 4: C decode branch**

In `gui/image.h` add `#define CRI_ENC_QOI 2u` beside the other encodings. In `gui/image.c` `image_decode_cri`, before `return NULL; /* unknown encoding */`:

```c
    if (enc == CRI_ENC_QOI) {
        image_t *img = image_alloc_header(w, h, fmt);
        if (!img) return NULL;
        if (fl & CRI_FLAG_HAS_ALPHA) img->flags |= IMG_HAS_ALPHA;
        img->pixels = (u32 *)kmalloc((size_t)npx * 4u);
        if (!img->pixels) { kfree(img); return NULL; }
        img->flags |= IMG_OWNS_PIXELS;
        u32 qw = 0, qh = 0;
        if (qoi_decode_argb(payload, plen, img->pixels, npx * 4u, &qw, &qh) != 0 || qw != w || qh != h) {
            kfree(img->pixels); kfree(img); return NULL;
        }
        return img;
    }
```

Add `#include "image_qoi.h"`.

- [ ] **Step 5: Repack, build, verify icons**

`python3 tools/repack-cra.py assets/careos-icons.cra assets/careos-icons.cra.new && mv assets/careos-icons.cra.new assets/careos-icons.cra && rm -f assets/careos-icons.cra.o && make host-test && make`.
Boot and screenshot the desktop (`make QA_AUTOLOGIN=1`, qa screendump). Icons and the wallpaper look identical to the Task 6 screenshot. Record the kernel ELF and ISO sizes. Run `make` again for a normal build.

- [ ] **Step 6: Commit**

```bash
git add tools/repack-cra.py tools/test_repack_cra.py gui/image_qoi.c gui/image_qoi.h gui/image.h gui/image.c tests/host/test_qoi.c assets/careos-icons.cra
git commit -m "storage: QOI-encode icon archive entries (<old> -> <new> MB kernel image)"
```

---

# Phase D — Terminal

### Task 16: Terminal text engine: wrap and scrollback trim (pure)

**Files:**
- Create: `apps/term_layout.c`, `apps/term_layout.h`, `tests/host/test_term_layout.c`
- Modify: `Makefile`

**Interfaces:**
- Produces (`apps/term_layout.h`):
  - `typedef i32 (*term_char_w_fn)(char c);`
  - `typedef struct { u32 off; u32 len; } term_vline_t;`
  - `u32 term_wrap(const char *buf, u32 len, i32 max_w, term_char_w_fn cw, term_vline_t *out, u32 max_out);` — splits into visual lines: hard breaks at `\n`, soft breaks after the last space that fits, else mid-word, and always at least one char per line. Writes up to `max_out`; returns the **total** count (≥ 1; an empty buffer is one empty line; a trailing `\n` yields a final empty line).
  - `u32 term_trim(char *buf, u32 len, u32 max, u32 keep);` — if `len > max`, drops whole lines from the front until at most `keep` bytes remain (a hard cut if one line is longer than `keep`); returns the new length and NUL-terminates. `buf` must have `len+1` bytes.

- [ ] **Step 1: Failing tests**

`tests/host/test_term_layout.c`:

```c
#include "pure.h"
#include "term_layout.h"
#include <assert.h>

static i32 mono10(char c){ (void)c; return 10; }
static term_vline_t L[64];
#define S(i) (buf + L[i].off)

static void test_word_wrap(void){
    const char *buf = "hello world";
    u32 n = term_wrap(buf, 11, 60, mono10, L, 64);
    assert(n == 2);
    assert(L[0].len == 6 && !strncmp(S(0), "hello ", 6));
    assert(L[1].len == 5 && !strncmp(S(1), "world", 5));
}
static void test_hard_wrap_long_word(void){
    const char *buf = "abcdefghij";
    assert(term_wrap(buf, 10, 30, mono10, L, 64) == 4);
    assert(L[3].len == 1 && buf[L[3].off] == 'j');
}
static void test_newlines(void){
    const char *buf = "a\nb\n";
    assert(term_wrap(buf, 4, 100, mono10, L, 64) == 3);
    assert(L[2].len == 0);
}
static void test_empty(void){
    assert(term_wrap("", 0, 100, mono10, L, 64) == 1 && L[0].len == 0);
}
static void test_wrap_zero_width(void){
    const char *buf = "abc";
    assert(term_wrap(buf, 3, 0, mono10, L, 64) == 3);   /* one char per line, no hang */
}
static void test_max_out_counts_all(void){
    const char *buf = "a\nb\nc\nd";
    assert(term_wrap(buf, 7, 100, mono10, L, 2) == 4);
}
static void test_trim_noop(void){
    char b[] = "x\ny\n"; assert(term_trim(b, 4, 10, 5) == 4);
}
static void test_trim_line_boundary(void){
    char b[] = "aaaa\nbbbb\ncccc\n";               /* 15 bytes */
    u32 n = term_trim(b, 15, 12, 10);
    assert(n == 10 && !strcmp(b, "bbbb\ncccc\n"));
}
static void test_trim_single_giant_line(void){
    char b[64]; memset(b, 'z', 40); b[40] = 0;
    u32 n = term_trim(b, 40, 30, 20);
    assert(n == 20 && strlen(b) == 20);
}
int main(void){
    test_word_wrap(); test_hard_wrap_long_word(); test_newlines(); test_empty();
    test_wrap_zero_width(); test_max_out_counts_all();
    test_trim_noop(); test_trim_line_boundary(); test_trim_single_giant_line();
    puts("term_layout OK"); return 0;
}
```

Makefile: `HT_SRC_term_layout := apps/term_layout.c`; append `term_layout`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → fails (missing header).

- [ ] **Step 3: Implement**

```c
/* apps/term_layout.c -- terminal wrapping and scrollback trimming (pure). */
#include "term_layout.h"

u32 term_wrap(const char *buf, u32 len, i32 max_w, term_char_w_fn cw,
              term_vline_t *out, u32 max_out) {
    u32 n = 0, i = 0;
    if (max_w < 1) max_w = 1;
    for (;;) {
        u32 start = i, last_space = 0xFFFFFFFFu;
        i32 w = 0;
        while (i < len && buf[i] != '\n') {
            i32 c = cw(buf[i]);
            if (w + c > max_w && i > start) break;
            if (buf[i] == ' ') last_space = i;
            w += c; i++;
        }
        u32 end = i;
        bool soft = (i < len && buf[i] != '\n');
        if (soft && last_space != 0xFFFFFFFFu && last_space > start) { end = last_space + 1; i = end; }
        if (n < max_out) { out[n].off = start; out[n].len = end - start; }
        n++;
        if (i >= len) break;
        if (buf[i] == '\n') {
            i++;
            if (i == len) { if (n < max_out) { out[n].off = i; out[n].len = 0; } n++; break; }
        }
    }
    return n;
}

u32 term_trim(char *buf, u32 len, u32 max, u32 keep) {
    if (len <= max || keep >= len) return len;
    u32 cut = len - keep;
    while (cut < len && buf[cut - 1] != '\n') cut++;   /* advance to a line start */
    if (cut >= len) cut = len - keep;                  /* one giant line: hard cut */
    for (u32 k = cut; k < len; k++) buf[k - cut] = buf[k];
    buf[len - cut] = '\0';
    return len - cut;
}
```

`apps/term_layout.h` declares the interface (include `"pure.h"`). Add `apps/term_layout.c` to `C_SRC`.

- [ ] **Step 4: Run to verify pass**

`make host-test` → `term_layout OK`.

- [ ] **Step 5: Commit**

```bash
git add apps/term_layout.c apps/term_layout.h tests/host/test_term_layout.c Makefile
git commit -m "feat(terminal): pure wrap + scrollback-trim engine with host tests"
```

---

### Task 17: Responsive Terminal: wrap, follow mode, scrollbar, PgUp/PgDn, 256 KB scrollback

**Files:**
- Modify: `apps/app_terminal.c` (draw, key, new `app_terminal_scroll`, `term_out`)
- Modify: `gui/gui.h` (`window_t` fields, `KEY_NAV_PGUP/PGDN`, decl)
- Modify: `drivers/keyboard.c` (E0 0x49/0x51), `gui/gui.c` (`gui_read_key`), `gui/wm.c` (wheel dispatch, free layout on close)

**Interfaces:**
- Consumes: `term_wrap`, `term_trim` (Task 16), `win_append` (Task 11), `gfx_str_width_n`.
- Produces: `void app_terminal_scroll(window_t *w, i32 delta);`, `#define KEY_NAV_PGUP 0x86`, `#define KEY_NAV_PGDN 0x87`, and `window_t` fields `bool term_follow; term_vline_t *term_lines; u32 term_lines_cap, term_nlines, term_layout_len; i32 term_layout_w; u32 term_layout_font;`.

- [ ] **Step 1: Keys: PgUp/PgDn**

`drivers/keyboard.c`, in the E0 `switch (key)`:

```c
        case 0x49: kb_push_char(0x1B); kb_push_char('['); kb_push_char('5'); kb_push_char('~'); return; /* PgUp */
        case 0x51: kb_push_char(0x1B); kb_push_char('['); kb_push_char('6'); kb_push_char('~'); return; /* PgDn */
```

`gui/gui.h`: `#define KEY_NAV_PGUP 0x86` and `#define KEY_NAV_PGDN 0x87`.
`gui/gui.c` `gui_read_key` switch:

```c
    case '5': if (keyboard_peekchar() == '~') keyboard_getchar(); return (char)KEY_NAV_PGUP;
    case '6': if (keyboard_peekchar() == '~') keyboard_getchar(); return (char)KEY_NAV_PGDN;
```

- [ ] **Step 2: Window fields**

`gui/gui.h` needs the `term_vline_t` type from `apps/`. Add `-Iapps` to both `KERN_CFLAGS` and `APP_CFLAGS` in the Makefile (they currently have `-Iinclude -Iinclude/libc -Igui`), and add `#include "term_layout.h"` near the top of `gui/gui.h`. Then add to `window_t`:

```c
    /* Terminal layout cache (Task 17) */
    bool          term_follow;       /* stick to the bottom as output arrives */
    term_vline_t *term_lines;
    u32           term_lines_cap, term_nlines, term_layout_len, term_layout_font;
    i32           term_layout_w;
```

In `wm_finish_close`: `if (w->term_lines) { kfree(w->term_lines); w->term_lines = NULL; }`.

- [ ] **Step 3: One metrics function; output helper; layout cache**

**First**, before adding any helper, route all Terminal output through the trimming helper with a mechanical rename, **within `apps/app_terminal.c` only**. Doing it before `term_out` exists means the sed can't rewrite `term_out`'s own `win_append` call into infinite recursion:

```bash
sed -i 's/win_append(w,/term_out(w,/g' apps/app_terminal.c
```

**Then** add near the top of `apps/app_terminal.c`, above the first function that calls `term_out`:

```c
#define TERM_SCROLLBACK_MAX  (256u * 1024u)
#define TERM_SCROLLBACK_KEEP (192u * 1024u)

typedef struct { i32 lh, input_h, text_h, text_x, text_w; u32 vis; } term_metrics_t;

/* The ONE place terminal geometry is computed -- draw, Enter, wheel and
 * PgUp/PgDn all use it (they disagreed before, hiding the newest lines). */
static term_metrics_t term_metrics(window_t *w) {
    rect_t cr = wm_client_rect(w);
    term_metrics_t m;
    i32 sc = (i32)GFX_FONT_SCALE;
    m.lh      = FONT_H * sc + 3;
    m.input_h = m.lh + 16;
    m.text_h  = cr.h - m.input_h - 6;
    m.text_x  = cr.x + 12;
    m.text_w  = cr.w - 12 - 14;                     /* room for the scrollbar */
    if (m.text_h < m.lh) m.text_h = m.lh;
    m.vis = (u32)(m.text_h / m.lh);
    if (m.vis == 0) m.vis = 1;
    return m;
}

static i32 term_char_w(char c) { return gfx_str_width_n(&c, 1, FONT_BODY); }

static void term_out(window_t *w, const char *s) {
    win_append(w, s);
    if (w->text_len > TERM_SCROLLBACK_MAX) {
        w->text_len = term_trim(w->text_buf, w->text_len, TERM_SCROLLBACK_MAX, TERM_SCROLLBACK_KEEP);
        w->term_layout_len = 0xFFFFFFFFu;   /* content shifted: force a re-wrap even if the length matches */
    }
}

/* Re-wrap only when the text, the width, or the font changed. */
static void term_relayout(window_t *w, i32 width) {
    u32 font = font_active_index();
    if (w->term_lines && w->term_layout_len == w->text_len &&
        w->term_layout_w == width && w->term_layout_font == font) return;
    u32 need = term_wrap(w->text_buf, w->text_len, width, term_char_w, w->term_lines, w->term_lines_cap);
    if (need > w->term_lines_cap) {
        u32 cap = need + need / 2 + 64;
        term_vline_t *nl = (term_vline_t *)kmalloc(cap * sizeof(term_vline_t));
        if (!nl) { w->term_nlines = w->term_lines_cap; return; }
        if (w->term_lines) kfree(w->term_lines);
        w->term_lines = nl; w->term_lines_cap = cap;
        need = term_wrap(w->text_buf, w->text_len, width, term_char_w, w->term_lines, cap);
    }
    w->term_nlines = need;
    w->term_layout_len = w->text_len; w->term_layout_w = width; w->term_layout_font = font;
}
```

Add `#include "term_layout.h"` and `#include "font.h"`. `FONT_BODY` must be the size the Terminal draws with: `gfx_str_clipped` uses `FONT_BODY`, per `gfx_str_width` at `gui/gfx.c:819`.

Set `w->term_follow = true;` in `app_terminal_init`. Also make `win_clear` callers in this file (Ctrl+L) set `w->term_layout_len = 0xFFFFFFFFu;` for the same reason as the trim case.

- [ ] **Step 4: Rewrite the output section of `app_terminal_draw`**

Replace the `/* ---- Scrollable output ---- */` block (count lines … `gfx_clear_clip();`) with:

```c
    term_metrics_t m = term_metrics(w);
    term_relayout(w, m.text_w);
    u32 total = w->term_nlines ? w->term_nlines : 1;
    u32 max_scroll = total > m.vis ? total - m.vis : 0;
    if (w->term_follow || w->scroll > max_scroll) w->scroll = max_scroll;
    if (w->scroll == max_scroll) w->term_follow = true;

    char pfx[64]; kstrncpy(pfx, user_current_name(), 40); pfx[40] = '\0'; kstrcat(pfx, "@careos:");
    u32 pfx_len = (u32)kstrlen(pfx);

    gfx_set_clip(cr.x, cr.y, cr.w, m.text_h + 6);
    i32 y = cr.y + 6;
    for (u32 li = w->scroll; li < total && li < w->scroll + m.vis && li < w->term_lines_cap; li++) {
        const term_vline_t *vl = &w->term_lines[li];
        char tmp[512];
        u32 len = vl->len < 511 ? vl->len : 511;
        kmemcpy(tmp, w->text_buf + vl->off, len); tmp[len] = '\0';
        bool at_line_start = (vl->off == 0) || (w->text_buf[vl->off - 1] == '\n');
        u32 col = (at_line_start && len >= pfx_len && !kstrncmp(tmp, pfx, pfx_len))
                  ? cur_theme->prompt : cur_theme->text;
        gfx_str_clipped(m.text_x, y, m.text_w, tmp, col, COL_TRANSPARENT);
        y += m.lh;
    }
    gfx_clear_clip();

    /* Scrollbar -- only when there is something to scroll. */
    if (total > m.vis) {
        i32 sb_x = cr.x + cr.w - 8, sb_h = m.text_h;
        i32 th = sb_h * (i32)m.vis / (i32)total; if (th < 20) th = 20;
        i32 ty2 = cr.y + 6 + (i32)((i64)(sb_h - th) * (i64)w->scroll / (i64)(max_scroll ? max_scroll : 1));
        gfx_rect_rounded(sb_x, ty2, 4, th, 2, cur_theme->dim);
    }
```

Later in the function, replace `i32 input_h = lh + 16; i32 text_h = cr.h - input_h;` with `i32 input_h = m.input_h; i32 text_h = cr.h - input_h;`. Move the `sc` and `lh` declarations above the new block if the compiler complains about order.

- [ ] **Step 5: Input line scrolls horizontally with the cursor**

Replace `gfx_str_clipped(input_x, ty, input_max_w, w->input_buf, ...)` and the cursor-x computation with:

```c
    u32 cp = w->cursor_pos > w->input_len ? w->input_len : w->cursor_pos;
    /* Scroll the visible part of the input so the cursor is always shown. */
    u32 first = 0;
    while (first < cp && gfx_str_width_n(w->input_buf + first, cp - first, FONT_BODY) > input_max_w - 8)
        first++;
    gfx_str_clipped(input_x, ty, input_max_w, w->input_buf + first, cur_theme->text, COL_TRANSPARENT);
    i32 cx = input_x + gfx_str_width_n(w->input_buf + first, cp - first, FONT_BODY);
```

and delete the old `char pre[256]; … i32 cx = …` lines.

- [ ] **Step 6: Keys and Enter use follow mode**

In `app_terminal_key`, before the `if(c=='\n')` branch:

```c
    if(k==KEY_NAV_PGUP || k==KEY_NAV_PGDN){
        term_metrics_t m = term_metrics(w);
        i32 step = (i32)m.vis - 1; if (step < 1) step = 1;
        app_terminal_scroll(w, k==KEY_NAV_PGUP ? step : -step);
        return;
    }
```

In the Enter branch, delete the whole `/* Auto-scroll to bottom */` block (from `i32 sc2` through `w->scroll=...`) and replace it with `w->term_follow = true;`. In the Ctrl+L branch add `w->term_follow = true;`.

Add the scroll entry point (positive `delta` = scroll up / back in history, matching the wheel's `scroll_delta` sign at `gui/wm.c:950`; check that sign before relying on it):

```c
void app_terminal_scroll(window_t *w, i32 delta) {
    term_metrics_t m = term_metrics(w);
    u32 total = w->term_nlines ? w->term_nlines : 1;
    u32 max_scroll = total > m.vis ? total - m.vis : 0;
    i32 ns = (i32)w->scroll - delta;
    if (ns < 0) ns = 0;
    if ((u32)ns >= max_scroll) { ns = (i32)max_scroll; w->term_follow = true; }
    else w->term_follow = false;
    w->scroll = (u32)ns;
}
```

Declare it in `gui/gui.h` next to `app_browser_scroll`.

- [ ] **Step 7: Wheel dispatch**

`gui/wm.c` ≈946: where the wheel handler checks `if (hit->app == APP_BROWSER) app_browser_scroll(...)`, add `else if (hit->app == APP_TERMINAL) app_terminal_scroll(hit, m->scroll_delta * 3);` before the generic branch.

- [ ] **Step 8: Manual test matrix (VirtualBox or `make run`)**

1. Run `help` 30 times. Output keeps appearing (no 4 KB stop), and the view stays at the bottom showing the newest prompt.
2. Scroll the wheel up. The view stays put when new output arrives (run `ls`): follow is off. PgDn back to the bottom, and follow resumes.
3. Type a 200-char command. The input scrolls, and the cursor stays visible.
4. `echo` a 300-char line. It wraps across lines, and nothing is cut off.
5. Resize the Terminal narrow, then wide (and snap Ctrl+Alt+H / Ctrl+Alt+M). Lines rewrap immediately, and the prompt stays visible at the bottom.
6. Create 300 KB of output (`help` many times in a loop via repeated Enter plus history Up). `free` shows the heap stable, since scrollback is capped at 256 KB, and the Terminal stays smooth. Turn the HUD on: Terminal frames stay under 33 ms.
7. The prompt line colour works for a non-`user` account (create one in Users, log in as it).

- [ ] **Step 9: Commit**

```bash
make
git add apps/app_terminal.c gui/gui.h gui/gui.c gui/wm.c drivers/keyboard.c Makefile
git commit -m "feat(terminal): wrapping, follow-mode, scrollbar, PgUp/PgDn, 256 KB scrollback, cursor-visible input"
```

---

# Phase E — Responsive apps

### Task 18: Per-app minimum sizes, collapse rules, and a layout QA mode

**Files:**
- Modify: `gui/wm.c` (`app_min_size`, resize clamp)
- Modify: `gui/gui.h` (decl)
- Modify: `apps/app_files.c:161,728,393` (preview pane collapse)
- Modify: `apps/app_editor.c:145-147,535` (sidebar auto-collapse)
- Modify: `gui/gui.c` (`CAREOS_QA_LAYOUT` cycling)
- Create: `tools/qa/layout-shots.sh`

**Interfaces:**
- Produces: `void app_min_size(app_id_t app, i32 *w, i32 *h);`, used by resize and snap.

- [ ] **Step 1: Minimum sizes derived from each app's own layout**

In `gui/wm.c` after `app_default_size`:

```c
/* Smallest window each app still lays out correctly in. Derived from the
 * app's own fixed columns so text never collides; scaled with the font. */
void app_min_size(app_id_t app, i32 *w, i32 *h) {
    i32 sc = (i32)GFX_FONT_SCALE;
    i32 mw = MIN_WIN_W, mh = MIN_WIN_H;
    switch (app) {
    case APP_SETTINGS: mw = (120 + 64 * sc) + 52 + 320 * sc; mh = 420 * sc; break;
    case APP_FILES:    mw = (88 + 52 * sc) + 300 * sc;       mh = 320 * sc; break;
    case APP_BROWSER:  mw = 460 * sc;                         mh = 320 * sc; break;
    case APP_EDITOR:   mw = 380 * sc;                         mh = 280 * sc; break;
    case APP_PAINT:    mw = 400 * sc;                         mh = 340 * sc; break;
    case APP_USERS:    mw = 420 * sc;                         mh = 320 * sc; break;
    case APP_PKGMGR:   mw = 440 * sc;                         mh = 320 * sc; break;
    case APP_CALC:     mw = 260 * sc;                         mh = 380 * sc; break;
    case APP_DOOM:     mw = 640; mh = 400 + TITLEBAR_H;       break;
    default: break;
    }
    if (mw < MIN_WIN_W) mw = MIN_WIN_W;
    if (mh < MIN_WIN_H) mh = MIN_WIN_H;
    if (mw > (i32)SCREEN_W) mw = (i32)SCREEN_W;
    if (mh > (i32)SCREEN_H - TOPBAR_H) mh = (i32)SCREEN_H - TOPBAR_H;
    *w = mw; *h = mh;
}
```

(`120 + 64*sc` is the Settings sidebar `sb` from `apps/app_settings.c:65`, and `88 + 52*sc` is `FM_SB` from `apps/app_files.c:12`. If those formulas change, change them here too. Leave a comment in each app pointing at `app_min_size`.)

Declare it in `gui/gui.h`. In the resize clamp (`gui/wm.c:867-868`), compute `i32 mnw, mnh; app_min_size(w->app, &mnw, &mnh);` above the two lines and replace `MIN_WIN_W`/`MIN_WIN_H` there with `mnw`/`mnh`.

- [ ] **Step 2: Files: collapse the preview pane when narrow**

In `apps/app_files.c`, add:

```c
/* List width: the whole pane when narrow; 62% with a preview pane when wide. */
static i32 fm_list_width(i32 avail) { return avail < 560 ? avail : avail * 62 / 100; }
```

Replace `(cr.w - FM_SB) * 62 / 100` at :161 and :728 with `fm_list_width(cr.w - FM_SB)`. Wrap the preview-pane block that begins at :393 (`i32 pw = cr.w - FM_SB - list_rw;`) so its drawing runs only `if (pw >= 160)`.

- [ ] **Step 3: Editor: auto-hide the sidebar when narrow**

In `apps/app_editor.c`, add:

```c
static i32 editor_sidebar_w(window_t *w, rect_t cr) {
    i32 sc = (i32)GFX_FONT_SCALE;
    if (!w->editor_show_sidebar || cr.w < 200 * sc + 360 * sc) return 0;
    return 200 * sc;
}
```

In the draw (:145–147) replace `i32 sidebar_w = 0; if (w->editor_show_sidebar) { sidebar_w = 200 * sc;` with `i32 sidebar_w = editor_sidebar_w(w, cr); if (sidebar_w) {`, keeping the block's body. In the click handler (:535–537) replace `i32 sidebar_w = 200 * sc;` with `i32 sidebar_w = editor_sidebar_w(w, cr);` and the condition `w->editor_show_sidebar && x >= …` with `sidebar_w && x >= …`.

- [ ] **Step 4: QA layout mode**

In `gui/gui.c`, next to the bench hook from Task 3:

```c
#ifdef CAREOS_QA_LAYOUT
    {   /* Cycle through every app at its minimum size, 4 s per group of 4,
         * logging a marker so tools/qa/layout-shots.sh screendumps each. */
        static const app_id_t apps[] = { APP_TERMINAL, APP_FILES, APP_SETTINGS, APP_BROWSER,
            APP_EDITOR, APP_NOTES, APP_CALC, APP_PAINT, APP_USERS, APP_PKGMGR, APP_CLOCK,
            APP_SYSMON, APP_NETMON, APP_HELP, APP_ABOUT, APP_MAZE };
        static u32 grp = 0, t0 = 0; static window_t *open_w[4];
        if (!t0) t0 = timer_ms();
        if (timer_ms() - t0 > 4000 && grp * 4 < sizeof(apps) / sizeof(apps[0])) {
            for (int k = 0; k < 4; k++) if (open_w[k] && open_w[k]->active) wm_close(open_w[k]);
            for (int k = 0; k < 4; k++) {
                u32 ai = grp * 4 + (u32)k; open_w[k] = NULL;
                if (ai >= sizeof(apps) / sizeof(apps[0])) break;
                i32 mw, mh; app_min_size(apps[ai], &mw, &mh);
                i32 x = SIDEBAR_W + 10 + (k % 2) * ((i32)SCREEN_W / 2 - SIDEBAR_W / 2);
                i32 y = TOPBAR_H + 10 + (k / 2) * ((i32)SCREEN_H / 2 - 20);
                open_w[k] = wm_open(apps[ai], "QA", x, y, mw, mh);
            }
            char b[40]; ksprintf(b, "[qa-layout] group %d\n", (int)grp); serial_write(b);
            grp++; t0 = timer_ms();
        }
        activity = true;
    }
#endif
```

Add `gui/gui.o` to the `.build-defs` dependency line if it isn't there already (it is, from Task 1).

`tools/qa/layout-shots.sh`: build `make QA_LAYOUT=1 QA_AUTOLOGIN=1 careos.iso`, copy it to `$OUT/careos-layout.iso`, rebuild the normal ISO, then boot it headless with a QEMU monitor socket in WSL `/tmp` (`-monitor unix:/tmp/careos-mon,server,nowait`). For each `[qa-layout] group N` line that appears in the serial log, wait 1 s and send `screendump $OUT/layout-N.ppm` (absolute path) through `socat - UNIX-CONNECT:/tmp/careos-mon`. Stop after group 3. Reuse the polling loop from `tools/qa/perf-bench.sh` for the waits.

- [ ] **Step 5: Run the layout QA and fix what's broken**

`bash tools/qa/layout-shots.sh`, then view `../qa/layout-0..3.ppm` (convert with `python3 -c "from PIL import Image; Image.open('x.ppm').save('x.png')"` and open the images with the Read tool).
For each app, at its minimum size: no text overlaps another element, no control is cut in half, and no content is drawn outside the window. Fix any offender by **raising that app's `app_min_size`** (simplest) or by adding a collapse rule like Steps 2–3. Re-run until all four shots are clean. List the fixes in the commit message.

- [ ] **Step 6: Maximized check**

Manually (VirtualBox), maximize each app once (double-click the titlebar or Ctrl+Alt+M). Content must use the space: no fixed 800 px column stranded in a 1920 px window. Fix obvious cases by basing widths on `cr.w`.

- [ ] **Step 7: Commit**

```bash
make
git add gui/wm.c gui/gui.h gui/gui.c apps/app_files.c apps/app_editor.c tools/qa/layout-shots.sh
git commit -m "feat(ui): per-app minimum sizes, Files/Editor collapse rules, QA layout mode"
```

---

# Phase F — Browser

### Task 19: HTTP response helpers (chunked for HTTPS too; case-insensitive headers)

**Files:**
- Create: `apps/http_parse.c`, `apps/http_parse.h`, `tests/host/test_http_parse.c`
- Modify: `apps/app_browser.c` (use them; delete `bs_url_resolve`, the inline status/Location parsing and the chunk decode)
- Modify: `Makefile`

**Interfaces:**
- Produces (`apps/http_parse.h`):
  - `int http_status_code(const char *resp, u32 len);` — `"HTTP/1.1 302 X"` → 302; 0 if it isn't an HTTP status line
  - `u32 http_body_offset(const char *resp, u32 len);` — index just past `\r\n\r\n` (or `\n\n`); 0 if no header terminator
  - `bool http_header(const char *resp, u32 len, const char *name, char *out, u32 out_max);` — case-insensitive name, headers only, value trimmed
  - `bool http_is_chunked(const char *resp, u32 len);`
  - `u32 http_dechunk(char *body, u32 len);` — in place; needs `len+1` bytes; tolerates truncation
  - `void http_url_resolve(const char *base, const char *href, char *out, u32 max);` — moved verbatim from `bs_url_resolve`

- [ ] **Step 1: Failing tests**

`tests/host/test_http_parse.c`:

```c
#include "pure.h"
#include "http_parse.h"
#include <assert.h>
static const char R[] =
  "HTTP/1.1 302 Found\r\nlocation: /next\r\nTransfer-Encoding: Chunked\r\n\r\n"
  "4\r\nWiki\r\n5;ext=1\r\npedia\r\n0\r\n\r\n";
int main(void){
    u32 n = (u32)strlen(R);
    assert(http_status_code(R, n) == 302);
    assert(http_status_code("garbage", 7) == 0);
    char v[64];
    assert(http_header(R, n, "Location", v, sizeof v) && !strcmp(v, "/next"));
    assert(!http_header(R, n, "Wiki", v, sizeof v));            /* body is not headers */
    assert(http_is_chunked(R, n));
    u32 off = http_body_offset(R, n); assert(off > 0);
    char body[128]; u32 bl = n - off; memcpy(body, R + off, bl); body[bl] = 0;
    u32 dl = http_dechunk(body, bl);
    assert(dl == 9 && !strncmp(body, "Wikipedia", 9));
    char t[] = "5\r\nhel";                                       /* truncated chunk */
    assert(http_dechunk(t, 6) == 3 && !strncmp(t, "hel", 3));
    char out[256];
    http_url_resolve("https://a.com/x/y.html", "/p", out, sizeof out);   assert(!strcmp(out, "https://a.com/p"));
    http_url_resolve("https://a.com/x/y.html", "z.html", out, sizeof out); assert(!strcmp(out, "https://a.com/x/z.html"));
    http_url_resolve("http://a.com/x", "//b.com/q", out, sizeof out);     assert(!strcmp(out, "http://b.com/q"));
    http_url_resolve("http://a.com/x?q=1", "?q=2", out, sizeof out);      assert(!strcmp(out, "http://a.com/x?q=2"));
    puts("http_parse OK"); return 0;
}
```

Makefile: `HT_SRC_http_parse := apps/http_parse.c`; append `http_parse`.

- [ ] **Step 2: Run to verify failure**

`make host-test` → fails.

- [ ] **Step 3: Implement**

```c
/* apps/http_parse.c -- HTTP/1.x response helpers (pure; host-tested). */
#include "http_parse.h"

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lc(c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

int http_status_code(const char *r, u32 len) {
    if (len < 12 || kstrncmp(r, "HTTP/", 5) != 0) return 0;
    u32 i = 5;
    while (i < len && r[i] != ' ') i++;
    while (i < len && r[i] == ' ') i++;
    int code = 0;
    for (u32 k = 0; k < 3 && i + k < len && r[i + k] >= '0' && r[i + k] <= '9'; k++)
        code = code * 10 + (r[i + k] - '0');
    return code >= 100 ? code : 0;
}

u32 http_body_offset(const char *r, u32 len) {
    for (u32 i = 0; i + 3 < len; i++)
        if (r[i] == '\r' && r[i+1] == '\n' && r[i+2] == '\r' && r[i+3] == '\n') return i + 4;
    for (u32 i = 0; i + 1 < len; i++)
        if (r[i] == '\n' && r[i+1] == '\n') return i + 2;
    return 0;
}

bool http_header(const char *r, u32 len, const char *name, char *out, u32 out_max) {
    u32 end = http_body_offset(r, len); if (!end) end = len;
    u32 nl = (u32)kstrlen(name);
    u32 i = 0;
    while (i < end && r[i] != '\n') i++;              /* skip status line */
    while (++i < end) {
        u32 ls = i;
        while (i < end && r[i] != '\n') i++;
        if (i - ls > nl && r[ls + nl] == ':') {
            u32 k = 0;
            while (k < nl && lc(r[ls + k]) == lc(name[k])) k++;
            if (k == nl) {
                u32 v = ls + nl + 1;
                while (v < i && (r[v] == ' ' || r[v] == '\t')) v++;
                u32 ve = i; while (ve > v && (r[ve - 1] == '\r' || r[ve - 1] == ' ')) ve--;
                u32 n = ve - v; if (n >= out_max) n = out_max - 1;
                kmemcpy(out, r + v, n); out[n] = '\0';
                return true;
            }
        }
    }
    return false;
}

bool http_is_chunked(const char *r, u32 len) {
    char v[64];
    if (!http_header(r, len, "Transfer-Encoding", v, sizeof v)) return false;
    for (u32 i = 0; v[i]; i++) v[i] = lc(v[i]);
    for (u32 i = 0; v[i]; i++) if (!kstrncmp(v + i, "chunked", 7)) return true;
    return false;
}

u32 http_dechunk(char *b, u32 len) {
    u32 in = 0, out = 0;
    while (in < len) {
        u32 sz = 0; int digits = 0;
        while (in < len && hexv(b[in]) >= 0) { sz = sz * 16u + (u32)hexv(b[in]); in++; digits++; }
        if (!digits) break;
        while (in < len && b[in] != '\n') in++;       /* chunk-ext + CR */
        if (in < len) in++;
        if (sz == 0) break;
        if (sz > len - in) sz = len - in;             /* truncated final chunk */
        for (u32 i = 0; i < sz; i++) b[out++] = b[in++];
        if (in < len && b[in] == '\r') in++;
        if (in < len && b[in] == '\n') in++;
    }
    b[out] = '\0';
    return out;
}
```

Then paste `bs_url_resolve`'s body **verbatim** from `apps/app_browser.c:544-578` as `void http_url_resolve(...)`. `apps/http_parse.h` declares everything (include `"pure.h"`). Add `apps/http_parse.c` to `C_SRC`.

- [ ] **Step 4: Run to verify pass**

`make host-test` → `http_parse OK`.

- [ ] **Step 5: One response handler in the browser**

In `apps/app_browser.c`, delete `bs_url_resolve` and add `#include "http_parse.h"`. Replace the two duplicated post-fetch sections (HTTPS: from `g_resp[n]='\0';` to its `return;`; HTTP: from `g_resp[n] = '\0';` to the end of `app_browser_navigate`) with one call each to this new function:

```c
/* Apply a raw HTTP(S) response to the window: redirects, chunked bodies (for
 * HTTPS too -- it was missing there), title, content, status. */
static void browser_apply_response(window_t *w, const char *url, const char *host, int n) {
    g_resp[n] = '\0';
    int code = http_status_code(g_resp, (u32)n);
    if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) && g_redirect_depth < 6) {
        char loc[512];
        if (http_header(g_resp, (u32)n, "Location", loc, sizeof loc)) {
            char next[512]; http_url_resolve(url, loc, next, sizeof next);
            g_redirect_depth++; app_browser_navigate(w, next); g_redirect_depth--;
            return;
        }
    }
    u32 off = http_body_offset(g_resp, (u32)n);
    char *body = g_resp + off;
    u32 blen = (u32)n - off;
    if (http_is_chunked(g_resp, (u32)n)) blen = http_dechunk(body, blen);
    if (blen >= BROW_CONT_MAX) blen = BROW_CONT_MAX - 1;
    extract_title(body, w->browser_title, 127);
    if (!w->browser_title[0]) kstrncpy(w->browser_title, host, 127);
    kmemcpy(w->browser_content, body, blen); w->browser_content[blen] = '\0';
    browser_save_tab(w);
    ksprintf(g_status, "%s  %d bytes%s", host, (int)blen, kstrncmp(url, "https://", 8) ? "" : " (HTTPS)");
    if (g_redirect_depth == 0) history_push(w, url);
    w->browser_loading = false;
}
```

(`history_push` was only called on the HTTPS path before, so HTTP pages never entered history. Calling it for both is intended.) Replace every other remaining `bs_url_resolve(` call (the link and form handlers) with `http_url_resolve(`.

- [ ] **Step 6: Verify against real sites**

`make`, boot in VirtualBox (NAT). In the Browser load `https://example.com`, `https://en.wikipedia.org/wiki/Operating_system` (chunked HTTPS) and `http://neverssl.com`. Expected: clean text with no hex chunk-size lines; redirects followed; Back works for HTTP pages too.

- [ ] **Step 7: Commit**

```bash
git add apps/http_parse.c apps/http_parse.h tests/host/test_http_parse.c apps/app_browser.c Makefile
git commit -m "fix(browser): decode chunked HTTPS bodies; case-insensitive headers; one response path"
```

---

### Task 20: Fetch in a background task: no more desktop freezes

**Files:**
- Create: `apps/browser_fetch.c`, `apps/browser_fetch.h`, `apps/fetch_token.c`, `apps/fetch_token.h`, `tests/host/test_fetch_token.c`
- Modify: `net/net.c` (lock), `include/kernel.h` (lock decl), `kernel/scheduler.c` (`task_current_id`)
- Modify: `apps/app_browser.c` (submit + apply on completion; Esc cancels; spinner), `gui/gui.c` (tick browsers; `net_poll` under trylock), `apps/app_terminal.c:457,497,505`, `apps/app_settings.c:549` (trylock), `gui/perf.c` (bench URL)

**Interfaces:**
- Consumes: `browser_apply_response` (Task 19), IRQ-safe `kmalloc` (Task 10), `timer_ms`.
- Produces:
  - `void net_lock(void); bool net_trylock(void); void net_unlock(void);`
  - `int task_current_id(void);`
  - `fetch_token.h`: `typedef struct { u32 gen; const void *owner; u32 tab; } fetch_token_t;` and `bool fetch_token_matches(const fetch_token_t *result, const fetch_token_t *current);`
  - `browser_fetch.h`:
    - `void browser_fetch_init(void);`
    - `void browser_fetch_submit(const void *owner, u32 tab, const char *url);`
    - `void browser_fetch_cancel(const void *owner);`
    - `bool browser_fetch_take(const void *owner, u32 tab, char *url_out, u32 url_max, int *n_out);` — true once when *this* window/tab's latest request finished; the response is then in the shared buffer returned by `browser_fetch_buffer()`
    - `char *browser_fetch_buffer(void);`
    - `bool browser_fetch_busy(const void *owner);`
    - `u32 browser_fetch_elapsed_ms(void);`
  - `void app_browser_tick(window_t *w);` (called every loop; returns via `activity`)
  - `void app_browser_open_url(window_t *w, const char *url);`

- [ ] **Step 1: Failing test for the stale-result guard**

`tests/host/test_fetch_token.c`:

```c
#include "pure.h"
#include "fetch_token.h"
#include <assert.h>
int main(void){
    int winA, winB;
    fetch_token_t cur = { 5, &winA, 0 };
    fetch_token_t ok  = { 5, &winA, 0 };
    fetch_token_t old = { 4, &winA, 0 };            /* superseded request */
    fetch_token_t oth = { 5, &winB, 0 };            /* other window */
    fetch_token_t tab = { 5, &winA, 1 };            /* user switched tab */
    assert(fetch_token_matches(&ok, &cur));
    assert(!fetch_token_matches(&old, &cur));
    assert(!fetch_token_matches(&oth, &cur));
    assert(!fetch_token_matches(&tab, &cur));
    fetch_token_t cancelled = { 0, NULL, 0 };       /* cancel clears owner */
    assert(!fetch_token_matches(&ok, &cancelled));
    puts("fetch_token OK"); return 0;
}
```

Makefile: `HT_SRC_fetch_token := apps/fetch_token.c`; append `fetch_token`.

- [ ] **Step 2: Run to verify failure, then implement**

`apps/fetch_token.h` declares the struct and function (include `"pure.h"`). `apps/fetch_token.c`:

```c
#include "fetch_token.h"
bool fetch_token_matches(const fetch_token_t *r, const fetch_token_t *c) {
    return c->owner != NULL && r->owner == c->owner && r->gen == c->gen && r->tab == c->tab;
}
```

`make host-test` → `fetch_token OK`.

- [ ] **Step 3: Net lock + task id**

`net/net.c`:

```c
/* One network user at a time: the browser fetch worker holds this for a whole
 * request; GUI-thread callers use net_trylock() and back off, never block. */
static volatile int s_net_lock = 0;
bool net_trylock(void) { return __sync_lock_test_and_set(&s_net_lock, 1) == 0; }
void net_lock(void)    { while (__sync_lock_test_and_set(&s_net_lock, 1)) task_yield(); }
void net_unlock(void)  { __sync_lock_release(&s_net_lock); }
```

`kernel/scheduler.c`: `int task_current_id(void) { return task_count ? tasks[current_task].id : -1; }`. Declare all four in `include/kernel.h`.

GUI-thread callers:
- `gui/gui.c:1752` → `if (now - last_netmon >= 100 && net_trylock()) { net_poll(); net_unlock(); last_netmon = now; }`
- `apps/app_terminal.c:457`, `:497` (the whole ping loop), `:505`, and `apps/app_settings.c:549`: wrap each network call in `if (!net_trylock()) { term_out(w, "network busy (browser loading) - try again\n"); } else { ...existing call(s)...; net_unlock(); }`. Settings uses `settings_set_status(w, "Network busy - try again", COL_DIM)` instead.

- [ ] **Step 4: The worker (`apps/browser_fetch.c`)**

```c
/* apps/browser_fetch.c -- one background kernel task performs browser HTTP(S)
 * fetches so the GUI loop never blocks on the network. Single in-flight
 * request; a newer submit supersedes an older one (its result is dropped). */
#include "apps_common.h"
#include "browser_fetch.h"
#include "fetch_token.h"

#define BF_RESP_SZ 131072
static char s_resp[BF_RESP_SZ];
static volatile bool s_pending, s_running, s_done;
static char s_req_url[512], s_run_url[512];
static fetch_token_t s_req, s_run, s_cur;   /* requested / running / latest wanted */
static volatile int s_n;
static u32 s_t0;
static bool s_started;

static int fetch_once(const char *url) {
    if (kstrncmp(url, "https://", 8) == 0) {
        const char *h = url + 8; char host[128] = {0}; const char *path = "/";
        const char *sl = kstrchr(h, '/');
        if (sl) { u32 hl = (u32)(sl - h); if (hl > 127) hl = 127; kmemcpy(host, h, hl); path = sl; }
        else kstrncpy(host, h, 127);
        return https_get(host, path, s_resp, BF_RESP_SZ - 1);
    }
    const char *h = url; if (kstrncmp(url, "http://", 7) == 0) h = url + 7;
    char host[128] = {0}; const char *path = "/"; u16 port = 80;
    const char *sl = kstrchr(h, '/');
    if (sl) { u32 hl = (u32)(sl - h); if (hl > 127) hl = 127; kmemcpy(host, h, hl); path = sl; }
    else kstrncpy(host, h, 127);
    char *colon = kstrchr(host, ':');
    if (colon) { *colon = '\0'; port = 0; for (char *d = colon + 1; *d >= '0' && *d <= '9'; d++) port = (u16)(port * 10 + (*d - '0')); if (!port) port = 80; }
    return http_get(host, port, path, s_resp, BF_RESP_SZ - 1);
}

static void worker(void) {
    for (;;) {
        if (!s_pending) { timer_wait(10); continue; }
        /* Snapshot the request with interrupts off: the GUI task may submit
         * again at any preemption point and would tear the URL/token copy. */
        __asm__ volatile("cli");
        s_pending = false;
        kstrncpy(s_run_url, s_req_url, 511); s_run = s_req;
        s_running = true; s_done = false;
        __asm__ volatile("sti");
        s_t0 = timer_ms();
        net_lock();
        int n = fetch_once(s_run_url);
        net_unlock();
        s_n = n; s_running = false;
        s_done = true;                /* GUI picks it up in browser_fetch_take */
        while (s_done && !s_pending) timer_wait(10);
    }
}

void browser_fetch_init(void) {
    if (s_started) return;
    s_started = true;
    task_create("browser-fetch", worker);
}

void browser_fetch_submit(const void *owner, u32 tab, const char *url) {
    browser_fetch_init();
    __asm__ volatile("cli");       /* pairs with the worker's snapshot */
    s_cur.gen++; s_cur.owner = owner; s_cur.tab = tab;
    s_req = s_cur;
    kstrncpy(s_req_url, url, 511); s_req_url[511] = '\0';
    s_pending = true;
    __asm__ volatile("sti");
}

void browser_fetch_cancel(const void *owner) {
    if (s_cur.owner == owner) { s_cur.owner = NULL; s_cur.gen++; }
}

bool browser_fetch_take(const void *owner, u32 tab, char *url_out, u32 url_max, int *n_out) {
    if (!s_done || s_cur.owner != owner || s_cur.tab != tab) return false;
    if (!fetch_token_matches(&s_run, &s_cur)) { s_done = false; return false; }  /* stale */
    kstrncpy(url_out, s_run_url, url_max - 1); url_out[url_max - 1] = '\0';
    *n_out = s_n;
    s_done = false;
    s_cur.owner = NULL;   /* consumed */
    return true;
}

char *browser_fetch_buffer(void) { return s_resp; }
bool  browser_fetch_busy(const void *owner) { return s_cur.owner == owner; }
u32   browser_fetch_elapsed_ms(void) { return s_running ? timer_ms() - s_t0 : 0; }
```

`apps/browser_fetch.h` declares the interface. Add `apps/browser_fetch.c` and `apps/fetch_token.c` to `C_SRC`.

**Buffer ownership:** the GUI reads `s_resp` only inside `browser_fetch_take`'s success path and before the next submit. The worker writes it only while `s_running`, which can't overlap with a take, because take requires `s_done`, and the worker waits for `s_done == false` before the next request. Keep that invariant, and state it in a comment above `s_resp`.

- [ ] **Step 5: Browser uses the worker**

In `apps/app_browser.c`:
- Delete `static char g_resp[BROW_RESP_SZ];` and add `#define g_resp (browser_fetch_buffer())` so `browser_apply_response` (Task 19) reads the worker buffer unchanged.
- In `app_browser_navigate`, after the `about:` branch, replace the rest of the function (both the HTTPS and HTTP fetch sections) with:

  ```c
      char host[128] = {0};
      const char *h = url;
      if (!kstrncmp(url, "https://", 8)) h = url + 8; else if (!kstrncmp(url, "http://", 7)) h = url + 7;
      for (u32 i = 0; i < 127 && h[i] && h[i] != '/'; i++) host[i] = h[i];
      ksprintf(g_status, "Connecting to %s...", host);
      w->browser_loading = true;
      browser_fetch_submit(w, w->browser_tab_sel, url);
  ```

- Add:

  ```c
  /* Called every GUI loop iteration for each browser window. */
  void app_browser_tick(window_t *w) {
      if (!w->browser_loading) return;
      char url[512]; int n = 0;
      if (!browser_fetch_take(w, w->browser_tab_sel, url, sizeof url, &n)) return;
      char host[128] = {0};
      const char *h = url;
      if (!kstrncmp(url, "https://", 8)) h = url + 8; else if (!kstrncmp(url, "http://", 7)) h = url + 7;
      for (u32 i = 0; i < 127 && h[i] && h[i] != '/'; i++) host[i] = h[i];
      if (n <= 0) {
          extern char g_net_diag[];
          const char *err = net_last_error();
          ksprintf(w->browser_content, "<h1>Connection Failed</h1><p>Could not load %s.</p><p>%s</p>",
                   host, (g_net_diag[0] ? g_net_diag : (err && err[0] ? err : "timeout")));
          kstrcpy(w->browser_title, "Error");
          ksprintf(g_status, "Failed: %s", host);
          w->browser_loading = false;
          return;
      }
      browser_apply_response(w, url, host, n);
  }

  void app_browser_open_url(window_t *w, const char *url) { smart_navigate(w, url); }
  ```

  Redirects work unchanged: `browser_apply_response` calls `app_browser_navigate`, which submits the next request.
- Esc while loading: at the top of `app_browser_key`, `if (c == 0x1B && w->browser_loading) { browser_fetch_cancel(w); w->browser_loading = false; kstrcpy(g_status, "Stopped"); return; }`.
- Loading UI: in `app_browser_draw`, replace the static `"Loading..."` text with

  ```c
      char lb[64]; u32 el = browser_fetch_elapsed_ms();
      static const char *spin = "|/-\\";
      ksprintf(lb, "%c  Loading... %d.%d s   (Esc to stop)", spin[(timer_ms() / 120) % 4], (int)(el / 1000), (int)(el / 100 % 10));
      gfx_str_centered(cr.x, cont_y + cont_h/2 - FH/2, cr.w, lb, COL_DIM, COL_TRANSPARENT);
  ```

- Window close while loading: in `gui/wm.c` `wm_finish_close`, `if (w->app == APP_BROWSER) browser_fetch_cancel(w);`. That way a slot reused by a new window can never receive the old result: `s_cur.owner` is cleared, so take fails. Gen tokens protect the superseded-request case.
- Tab switch (`browser_switch_tab`): if the old tab was loading, `browser_fetch_cancel(w)` first.

- [ ] **Step 6: Tick from the main loop**

`gui/gui.c`, next to the sysmon tick:

```c
            for (int bi = 0; bi < MAX_WINDOWS; bi++) {
                window_t *bw = wm_window_at(bi);
                if (bw && bw->active && bw->app == APP_BROWSER && bw->browser_loading) {
                    app_browser_tick(bw); activity = true;   /* spinner + result */
                }
            }
```

If `wm_window_at` doesn't exist, add `window_t *wm_window_at(int i) { return (i >= 0 && i < MAX_WINDOWS) ? &windows[i] : NULL; }` to `gui/wm.c` and declare it. Declare `app_browser_tick` and `app_browser_open_url` in `gui/gui.h`.

- [ ] **Step 7: Bench navigates**

In `gui/perf.c` `perf_bench_start`, replace `(void)url;` with nothing, and after opening the browser window add `if (url && s_bw[3]) app_browser_open_url(s_bw[3], url);`.

- [ ] **Step 8: QA: responsiveness and the in-flight edge cases**

In VirtualBox:
1. Navigate to `https://en.wikipedia.org/wiki/Operating_system`. While it loads, drag the Terminal around: it moves smoothly, the spinner animates, and the clock ticks.
2. Navigate to an unroutable host (`http://10.255.255.1/`). The desktop stays responsive for the whole timeout, and the page shows "Connection Failed" after ≈ 5 s (the Task 2 timeouts).
3. Start a load, press Esc: "Stopped", and no content replaces the page later.
4. Start a load, open a new tab (+) and switch to it: the new tab never receives the old page.
5. Start a load and close the browser window. Immediately open Files, then a new Browser. Neither receives the old result, and there's no crash.
6. In the Terminal, while a page loads, run `ping`: it prints "network busy" instead of hanging.
7. `bash tools/qa/perf-bench.sh` still PASSes. Then in VirtualBox run `perf bench http://example.com`: PASS, with the browser actually loading during the bench.

- [ ] **Step 9: Commit**

```bash
make
git add apps/browser_fetch.c apps/browser_fetch.h apps/fetch_token.c apps/fetch_token.h tests/host/test_fetch_token.c \
        net/net.c include/kernel.h kernel/scheduler.c apps/app_browser.c apps/app_terminal.c apps/app_settings.c \
        gui/gui.c gui/gui.h gui/wm.c gui/perf.c Makefile
git commit -m "feat(browser): fetch in a background task; spinner, Esc to stop; desktop never freezes"
```

---

### Task 21: Browser viewport snapshot cache + per-window links

**Files:**
- Modify: `gui/gui.h` (`window_t` fields)
- Modify: `apps/app_browser.c` (`app_browser_draw` content section; `app_browser_click`; content-version bumps)
- Modify: `gui/wm.c` (free on close)

**Interfaces:**
- Consumes: `gfx_blit_argb`, `gfx_snapshot_rect` (Task 6).
- Produces: `window_t` fields `u32 browser_content_ver; u32 *bview_px; i32 bview_w, bview_h, bview_scroll; u32 bview_ver, bview_theme, bview_font; bool bview_source; blink_t *browser_links; u32 browser_nlinks; i32 browser_links_ox, browser_links_oy;`. Move `blink_t` into `gui/gui.h` (it's currently a local typedef in `app_browser.c`).

- [ ] **Step 1: Bump a content version everywhere the content changes**

`w->browser_content_ver++` in:
- `browser_apply_response` (after copying content) and the error path in `app_browser_tick`
- `browser_switch_tab`, `browser_open_tab`, `browser_close_tab`
- the source-view toggle and the find handlers
- the `about:` branch of `app_browser_navigate`

- [ ] **Step 2: Cache the rendered content area**

In `app_browser_draw`, wrap the normal-content rendering (from `rctx_t ctx = {0};` through the scrollbar) like this:

```c
    u32 theme_id = (u32)(uintptr_t)g_theme, font_id = font_active_index();
    bool hit = w->bview_px && w->bview_w == cr.w && w->bview_h == cont_h &&
               w->bview_scroll == w->browser_scroll && w->bview_ver == w->browser_content_ver &&
               w->bview_theme == theme_id && w->bview_font == font_id &&
               w->bview_source == w->browser_source_view && !w->browser_find_active;
    if (hit) {
        gfx_blit_argb(cr.x, cont_y, w->bview_px, cr.w, cont_h, cr.x, cont_y, cr.w, cont_h);
    } else {
        /* existing render_html + scrollbar code, unchanged */
        if (!w->bview_px || w->bview_w != cr.w || w->bview_h != cont_h) {
            if (w->bview_px) kfree(w->bview_px);
            w->bview_px = (u32 *)kmalloc((size_t)cr.w * (size_t)cont_h * 4u);
            w->bview_w = cr.w; w->bview_h = cont_h;
        }
        if (w->bview_px) {
            gfx_snapshot_rect(cr.x, cont_y, cr.w, cont_h, w->bview_px);
            w->bview_scroll = w->browser_scroll; w->bview_ver = w->browser_content_ver;
            w->bview_theme = theme_id; w->bview_font = font_id; w->bview_source = w->browser_source_view;
        }
        /* keep this window's link boxes, relative to where they were drawn */
        if (!w->browser_links) w->browser_links = (blink_t *)kmalloc(sizeof(blink_t) * BROW_LINK_MAX);
        if (w->browser_links) {
            kmemcpy(w->browser_links, g_links, sizeof(blink_t) * g_nlinks);
            w->browser_nlinks = g_nlinks; w->browser_links_ox = cr.x; w->browser_links_oy = cont_y;
        }
    }
```

Apply the same `if (hit) … else …` wrapping to the source-view branch, or simply don't cache source view (it's rare). The snapshot is taken right after drawing, before any window above is composited, and the content background is opaque (`gfx_rect(… COL_SURFACE)` at the top of the draw), so the pixels are exactly this window's.

**Scroll clamping:** `render_html`'s pass clamps `browser_scroll` when it exceeds `max_sc`. The cache key compares against the clamped value saved after render, so a clamp can't cause a permanent miss.

- [ ] **Step 3: Clicks use the window's own links**

In `app_browser_click` (≈1424), replace the loop over `g_links`/`g_nlinks` with a loop over `w->browser_links[0..w->browser_nlinks)`, translating each box by `(cr.x - w->browser_links_ox, cont_y - w->browser_links_oy)`, where `cr`/`cont_y` are computed the same way the draw function computes them. This also fixes F12: clicking in the second of two browser windows followed the first window's links.

- [ ] **Step 4: Free on close**

`wm_finish_close`: `if (w->bview_px) { kfree(w->bview_px); w->bview_px = NULL; } if (w->browser_links) { kfree(w->browser_links); w->browser_links = NULL; }`.

- [ ] **Step 5: Measure + QA**

With the HUD on and a long Wikipedia page loaded, idle frames with the browser visible drop to about the blit cost (compare the HUD avg with the page loaded before and after). Scrolling still updates every notch. Dragging the browser window keeps showing correct content. Theme toggle and font change re-render. Find (Ctrl+F) highlights still appear. Two browser windows on different pages: clicking links in each follows that window's link. `bash tools/qa/perf-bench.sh` still PASSes.

- [ ] **Step 6: Commit**

```bash
make
git add gui/gui.h gui/wm.c apps/app_browser.c
git commit -m "perf(browser): viewport snapshot cache (no per-frame HTML re-layout); per-window link boxes"
```

---

### Task 22: Tabs keep their pages (no re-fetch on switch)

**Files:**
- Modify: `gui/gui.h` (`char *browser_tab_content[4]; u32 browser_tab_len[4];`)
- Modify: `apps/app_browser.c` (`browser_save_tab`, `browser_switch_tab`, `browser_close_tab`), `gui/wm.c` (free)

**Interfaces:**
- Consumes: `browser_content_ver` (Task 21).
- Produces: switching tabs restores the saved page instantly; Ctrl+R reload still re-fetches.

- [ ] **Step 1: Save content with the tab**

In `browser_save_tab`, after the existing copies:

```c
    u32 len = (u32)kstrlen(w->browser_content);
    if (w->browser_tab_content[ts]) { kfree(w->browser_tab_content[ts]); w->browser_tab_content[ts] = NULL; }
    if (len) {
        w->browser_tab_content[ts] = (char *)kmalloc(len + 1);
        if (w->browser_tab_content[ts]) kmemcpy(w->browser_tab_content[ts], w->browser_content, len + 1);
    }
    w->browser_tab_len[ts] = w->browser_tab_content[ts] ? len : 0;
```

- [ ] **Step 2: Restore on switch**

In `browser_switch_tab`, replace the `/* Re-navigate so content is fresh */` block with:

```c
    if (w->browser_tab_content[idx]) {
        kmemcpy(w->browser_content, w->browser_tab_content[idx], w->browser_tab_len[idx] + 1);
    } else if (kstrncmp(w->browser_url, "about:", 6) != 0 && w->browser_url[0]) {
        app_browser_navigate(w, w->browser_url);          /* never loaded: fetch now */
    } else {
        w->browser_content[0] = '\0';
    }
    w->browser_content_ver++;
```

- [ ] **Step 3: Free**

In `browser_close_tab`, `kfree` the closed tab's content and shift the `browser_tab_content`/`browser_tab_len` arrays along with the others. In `wm_finish_close`, for `APP_BROWSER`, `kfree` all four.

- [ ] **Step 4: QA**

Open 3 tabs on 3 sites and switch between them. Each switch is instant, with no "Loading" (watch serial: no new `[TCP]` lines). Ctrl+R reloads the current tab. Close the middle tab; the other two still show their own pages.

- [ ] **Step 5: Commit**

```bash
make
git add gui/gui.h gui/wm.c apps/app_browser.c
git commit -m "feat(browser): tabs keep their pages; switching no longer re-fetches"
```

---

### Task 23: Finish the remote-render browser (existing plan, Tasks 3–8)

**Files:** as listed in `docs/superpowers/plans/2026-07-28-careos-remote-browser.md` Tasks 3–8 (`net/net.c`, `apps/app_browser.c`, `tools/remote-browser/*`, settings).

**Interfaces:**
- Consumes: `browser_fetch_*` (Task 20), `gfx_blit_argb` (Task 6), `qoi_decode` (already landed).

- [ ] **Step 1: Apply these adaptations while executing that plan's Tasks 3–8 in order**

  1. **Task 3 (`http_get_binary`)**: the caller runs inside the fetch worker. Add a `bool binary` flag to the worker request (`browser_fetch_submit_binary(owner, tab, url)`), and have `fetch_once` call `http_get_binary` for it. The GUI decodes QOI in `app_browser_tick`, never on the worker.
  2. **Task 5 (display)**: use `gfx_blit_argb` instead of that plan's per-pixel loop (that was this project's old perf-floor Task 1), and bump `browser_content_ver` when a new image arrives so the Task 21 cache refreshes.
  3. **Task 7 (input forwarding)**: every `/click`, `/scroll` and `/key` request goes through `browser_fetch_submit_binary`, so input never blocks the GUI loop. Coalesce scrolls: while a request is in flight, accumulate scroll deltas and send one request when it completes.
  4. Timeouts are the Task 2 millisecond values. The proxy must answer within 5 s or the worker reports failure.
  5. Keep the native renderer as the offline fallback when the proxy address is empty or unreachable (that plan's design).

- [ ] **Step 2: Acceptance**

That plan's own verification steps, plus `perf bench http://<proxy-host>:<port>/new` in VirtualBox: PASS (≥ 30 fps) with the remote image updating during the bench.

- [ ] **Step 3: Commit per that plan's tasks** (its own commit messages).

---

# Phase G — Other quality-of-life fixes

### Task 24: Workspaces that work

**Files:**
- Modify: `gui/wm.c` (`wm_open`, hit-tests, focus cycle), `gui/gui.h` (`wm_on_current_desktop`), `gui/gui.c` (switch clears focus; top-bar indicator)

**Interfaces:**
- Produces: `bool wm_on_current_desktop(const window_t *w);`

- [ ] **Step 1: Helper + assignment**

`gui/wm.c`:

```c
bool wm_on_current_desktop(const window_t *w) {
    return w->desktop == g_current_desktop || w->desktop == 0xFF;
}
```

In `wm_open`, after the `kmemset(win, 0, …)`: `win->desktop = g_current_desktop;`. (Before this change, windows opened on Desktop 2 got `desktop = 0` and were invisible.)

- [ ] **Step 2: Every hit-test and focus loop respects it**

Add `|| !wm_on_current_desktop(w)` (or `&windows[i]`) to the skip conditions at:
- `gui/wm.c:228` (refocus after close)
- `:821` (cursor-shape hover)
- `:920` (click hit)
- `wm_cycle_focus` (`:466`, Alt+Tab)
- `wm_focused` (`:450`), so keys never go to a window you can't see

`wm_draw_all` already filters.

- [ ] **Step 3: Switching desktops refocuses**

In `gui/gui.c`'s Ctrl+1–4 handler, after setting `g_current_desktop`, focus the topmost visible window on that desktop: loop `MAX_WINDOWS` through `wm_window_at(i)` (Task 20), pick the highest `z_order` with `active && !minimized && wm_on_current_desktop`, and set `focused = true` on it and false on all others. Also set `needs_redraw = true`.

- [ ] **Step 4: Indicator**

In `draw_top_bar`, draw four 8 px dots right of the logo, filled for `g_current_desktop` and outlined otherwise (`gfx_circle_fill` / `gfx_circle`, `COL_ACCENT` / `COL_MUTED`).

- [ ] **Step 5: QA**

Ctrl+2, open Files: it's visible. Ctrl+1: Files is hidden, the Terminal is visible, and clicking where Files was hits the desktop. Alt+Tab cycles only Desktop 1 windows. Ctrl+2: Files is back and focused. The top-bar dots track the current desktop.

- [ ] **Step 6: Commit**

```bash
make
git add gui/wm.c gui/gui.h gui/gui.c
git commit -m "fix(wm): workspaces -- windows open on the current desktop; hidden windows get no input"
```

---

### Task 25: Real CPU and network meters

**Files:**
- Modify: `net/net.c` (byte counters), `drivers/net/e1000.c:174` (tx count), `include/kernel.h`
- Modify: `apps/app_sysmon.c:6`, `apps/app_netmon.c:6-7`, `gui/widgets.c` (CPU meter if present)

**Interfaces:**
- Consumes: `perf_cpu_busy_pct()` (Task 3).
- Produces: `void net_get_counters(u32 *rx_bytes, u32 *tx_bytes);`

- [ ] **Step 1: Counters**

`net/net.c`: `static u32 s_rx_bytes, s_tx_bytes;`. Add `s_rx_bytes += len;` at the top of `net_handle_frame`. Add `void net_count_tx(u32 len) { s_tx_bytes += len; }` and `void net_get_counters(u32 *rx, u32 *tx) { *rx = s_rx_bytes; *tx = s_tx_bytes; }`. In `drivers/net/e1000.c` `net_send_frame`, call `net_count_tx(len);` after a successful queue. Declare these in `include/kernel.h`.

- [ ] **Step 2: SysMon uses real CPU**

`apps/app_sysmon.c:6`: `w->sysmon_cpu_hist[pos] = perf_cpu_busy_pct();` (add `#include "perf.h"`).

- [ ] **Step 3: NetMon uses real throughput**

`apps/app_netmon.c:6-7`, replacing the `% 80` / `% 40` fakes:

```c
    static u32 last_rx, last_tx, last_ms;
    u32 rx, tx, now = timer_ms(); net_get_counters(&rx, &tx);
    u32 dt = now - last_ms ? now - last_ms : 1;
    u32 rx_kbs = (rx - last_rx) / dt, tx_kbs = (tx - last_tx) / dt;   /* bytes/ms == KB/s */
    last_rx = rx; last_tx = tx; last_ms = now;
    w->text_buf[pos]  = (char)(rx_kbs > 80 ? 80 : rx_kbs);
    w->input_buf[pos] = (char)(tx_kbs > 40 ? 40 : tx_kbs);
```

(These keep the history arrays' existing 0–80 / 0–40 ranges. Update the axis label in `app_netmon_draw` to "KB/s" if it shows units.)

- [ ] **Step 3b: Widgets**

If `gui/widgets.c` draws a CPU meter from a fake source (`grep -n "cpu" gui/widgets.c`), point it at `perf_cpu_busy_pct()` too.

- [ ] **Step 4: QA**

With SysMon open: idle CPU is low (single digits to ~20 % under TCG), and dragging windows raises it. With NetMon open, loading a Wikipedia page shows an RX spike, and idle is flat at 0.

- [ ] **Step 5: Commit**

```bash
make
git add net/net.c drivers/net/e1000.c include/kernel.h apps/app_sysmon.c apps/app_netmon.c gui/widgets.c
git commit -m "feat(monitors): real CPU busy % and network KB/s instead of synthetic graphs"
```

---

## Final verification (after all tasks)

- [ ] `make host-test`: all suites pass (`qoi perf_stats blit span heap textbuf term_layout http_parse fetch_token`).
- [ ] `bash tools/qa/boot-check.sh 5` → `5/5`, and `bash tools/qa/boot-check.sh 3 1024M` → `3/3`.
- [ ] `bash tools/qa/perf-bench.sh` → PASS, and `perf bench https://example.com` in VirtualBox → PASS. Record final numbers against the Task 3 baseline in the PR description.
- [ ] Run superpowers:requesting-code-review on the branch; then superpowers:finishing-a-development-branch.

## Deferred / considered and rejected

- **Full damage-region compositing** (redraw only changed rects). The backdrop cache, WC framebuffer, hollow shadows and snapshot caches are expected to clear 30 fps. Task 8's contingency is the next step if they don't. Full damage tracking touches every draw call and isn't justified without a failing measurement.
- **Moving the DOOM WAD (14 MB) out of the kernel image.** A GRUB module is still resident, and loading it from the ext2 disk needs `make` to populate the disk image. Revisit if RAM on small VMs becomes the constraint after Task 13.
- **Shrinking `window_t` by moving browser fields to a heap struct** (about 72 KB × 24 slots ≈ 1.7 MB). This is a real but modest win at the cost of a wide refactor of `app_browser.c`. Do it when the remote browser (Task 23) has settled.
- **Sparse `careos.img`** (`truncate -s` instead of `dd`). DrvFs on `/mnt/d` may not keep it sparse; measure before changing `format-disk`.
