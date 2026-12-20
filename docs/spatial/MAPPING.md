# CareOS Spatial: mapping the plan to the code

Survey date: 2026-12-18. Tree: `D:\careos_work\daily\merged`, branch `daily/merged` at c94e4bd
(the newest CareOS tree; `CareOS_v9_full\CareOS_v9` is an October branch). No code was changed and
nothing was built or measured for this survey. Line numbers refer to c94e4bd.

**Update, 2026-12-18:** the recommendations in section 2 were accepted and Phase 0 is done, on branch
`feat/spatial` in `D:\careos_work\spatial`. Its results are in section 5. The rest of this file is the
original survey.

Status words: **Done** = exists and does what the plan asks. **Partial** = exists, needs extending.
**Missing** = has to be written.

## 1. Summary

- Phase 0 was mostly done already. What was left of it was small (now fixed): an uncached strip at the bottom of the
  screen, a pointer that lags on purpose, and leftover hand-written centring.
- The big missing piece is in Phases 1 and 2. Windows have no surfaces of their own: every app draws
  straight into the screen's back buffer, in screen coordinates, when the compositor calls it.
- There is a cheap way across. If the drawing library gets an origin offset, `window_t.rect` can become
  the world position and most of the 25 built-in apps can draw into a private surface unchanged (section 4).
- User mode exists, but programs there cannot open windows, and each foreground run is killed after 5 s.
  The compositor and CareShell should start as kernel tasks, as the plan allows.
- The look in this plan reverses the CareOS Next design, which removed glass, the top bar and the
  side rail. That needs a decision (section 2).

## 2. Decisions for the developer

| # | Question | Recommendation |
|---|---|---|
| 1 | CareOS Next (November) is deliberately opaque: no glass, no top bar, one bottom Shelf. This plan brings back glass, a top bar, a left rail and a command bar. Replace Next, or keep both? | Keep both. Next becomes the Classic mode the plan asks for in Phase 9; Spatial gets its own shell layout. Since Phase 9 Spatial is the default for new users. |
| 2 | When does Spatial become the default? | After Phase 4 passes its frame-time test. Until then it is a switch in Settings, so every build stays usable. |
| 3 | "60 fps at 1080p in QEMU": QEMU runs here without hardware acceleration (details in section 3). Which machine is the pass/fail target? | VirtualBox, which is what you run day to day, plus QEMU with KVM once enabled. Plain QEMU is measured and reported, not gated. |
| 4 | Care+Arrow snaps windows today; the plan wants it to fly to the next window. | In Spatial mode Care+Arrow flies and Care+Shift+Arrow snaps. Classic mode keeps today's keys. |
| 5 | Branch | New branch `feat/spatial` from `daily/merged`, in its own worktree. Nothing pushed. |

## 3. Facts that shape the plan

| Question | Answer |
|---|---|
| SSE enabled? | Yes: CR0.MP/EM, CR4.OSFXSR/OSXMMEXCPT (`kernel/kernel.c:84`). Every task switch does `fxsave`/`fxrstor` (`kernel/scheduler.c:130`). |
| AVX / XSAVE? | No. The save area is 512 bytes, so AVX code would corrupt other tasks today. |
| Floating point in GUI code? | `kernel/`, `drivers/` and `gui/` build with `-mno-sse`. `apps/` and `web/` build with SSE2 (`FP_CFLAGS`, `Makefile:125`). New compositor files can simply join that list. |
| User mode? | Yes: ring 3, ELF loader, `int 0x80`. No window calls: `CARE_FEAT_WINDOW` is reserved and `care_window_open()` returns "not supported". A run is killed after 5 s (`kernel/native.c:106`). |
| Shared memory? | Yes, but 8 objects of at most 16 pages (64 KB). A 1280x800 surface needs 1000 pages (`kernel/ipc.c:414`). |
| SMP? | Optional, off by default (`make SMP=1`, marked experimental). It has `smp_parallel_for()`, which fits screen strips. Idle cores busy-wait. Running SSE code on the other cores is unverified. |
| Scheduler priorities? | None: round robin with a per-task time slice. 32 tasks maximum. |
| Timer | PIT at 250 Hz, so 4 ms steps. Do not raise it: 1000 Hz halved the clock speed in VirtualBox on this PC. Frames start at most every 16 ms. |
| Memory | 768 MB kernel heap. 24 windows of 1280x800 with mipmaps need about 130 MB. |
| Screen output | QEMU: CPU copy to the framebuffer. VirtualBox: the VMSVGA driver already lets the host pull changed rectangles from RAM (`drivers/vmsvga.c`). |

**QEMU on this PC.** WHPX (the Windows accelerator) hung while booting CareOS in November. KVM exists in
WSL, but the WSL user is not in the `kvm` group. So QEMU emulates every instruction, SIMD included, and
memory types such as write-combining make no difference there. This cannot prove or disprove 60 fps for
the software compositor.

**Old frame times need repeating.** `docs/design/v0.10/progress.md` records full 1080p frames in VirtualBox:
about 4 ms to compose an idle desktop, and 12.4 ms plus 2.7 ms to present with four windows. These were
taken while the VM's clock ran at about half speed, and the profiler calibrates against that clock
(`gui/perf.c:14`). The real times may have been up to twice as long. Phase 0 starts by measuring again.

## 4. The main design choice: surfaces without rewriting the apps

Today `draw_window()` (`gui/wm.c:1132`) draws shadow, frame and app content directly into the back buffer,
using `w->rect` as screen coordinates. Apps read the same rect for layout and for mouse hits.

Proposed change:

1. Give `gfx_buffer_t` an origin (`ox`, `oy`). Drawing at (x, y) lands at (x - ox, y - oy) in the buffer.
2. `w->rect` becomes the window's **world** rectangle. At zoom 1 with the camera at home, world and screen
   coordinates are the same, so Classic mode is unchanged.
3. To redraw a window, point `g_target` at its surface with origin `(rect.x, rect.y)` and call the same app
   draw function.
4. Mouse positions are converted from screen to world once, before `wm_handle_mouse()`.

What this does not cover, and has to be fixed by hand:

- Places in `gui/gfx.c` that write to `BACKBUFFER` or test against `SCREEN_W/H` instead of `g_target`
  (`put_px`, `gfx_getpixel`, `gfx_dirty` and others).
- `apps/app_doom.c:253`, which writes pixels itself.
- `SCREEN_W/H` in 6 app files and on 31 lines of `gui/wm.c` (snapping, clamping, centring).
- `wm_corners()`, which saves and restores the background under the corners. Surfaces need an alpha mask.
- Popups that must stay sharp and on top, such as dialogs and the snap menu. They stay in screen space.

When a surface is redrawn: the policy in `gui/wcache.c` already separates "live" windows (video, games,
clock, focused) from settled ones. It becomes the rule for when to redraw a surface, until apps report
their own damage.

## 5. Phase by phase

### Phase 0: measure and fix the basics

| Item | Status | Where, and what is left |
|---|---|---|
| 0.1 Profiler HUD | **Done** | `gui/perf.c`, Care+Shift+P or Ctrl+Alt+P. Now shows compose / upload / wait. The clock is refined over the first 10 s; the old calibration read 4318 MHz on a 3893 MHz CPU, so older times are about 10% too short. `PERF_BENCH=1` adds a whole-screen redraw stage, a copy test and a scaling test. Not done: rectangle count. F12 is not decoded by the keyboard driver, so the shortcut stays. |
| 0.2 Write-combining | **Done** | `kernel/fb_wc.c` (host-tested) finds the PCI BAR that owns the framebuffer, so `paging_map_framebuffer()` can map the last partial 2 MB page too. The bottom quarter was uncached: copying it took 24.5 ms against 0.1 ms for each other quarter, about 240 times slower. |
| 0.3 No reads from video memory | **Done** | Drawing and blending use the RAM back buffer. Only exception: if the back buffer cannot be allocated, drawing goes direct (`gui/gfx.c:386`). |
| 0.4 Back buffer and damage | **Done** | `gui/damage.c` (host-tested), up to 4 boxes, whole frame above 60%. Not done: 64-byte row alignment, and hover over the desktop or in windows still redraws everything. |
| 0.5 SIMD | **Done (SSE2)** | `gui/scale.c`: bilinear scaled copy, checked against a plain C reference on 400 random cases. The canvas draws with it since Phase 2. AVX still needs XSAVE and is not needed so far. |
| 0.6 Centring | **Done for text in rows and controls** | 91 places in `apps/` centred the line box instead of the letters; they now use `gfx_role_label_y()`. Segmented control labels were 1 px high and now measure 0. The Settings theme cards end on the same edge as the panel below. Other hand-written `/ 2` remain. |
| Extra: pointer lag | **Done** | The easing (M-08) is gone. Right after a move the pointer used to be 6 px short of its target; now it is on it. |

**Results.** VirtualBox, 1920x1080, one core, profiler HUD on.

| Whole-screen redraw every frame | Mean | p95 | Compose | Upload |
|---|---|---|---|---|
| Host pulls from RAM (GMR, the old default) | 11.0 ms | 14.0 ms | 7.0 ms | 3.9 ms |
| CPU copy, same build | 7.7 ms | 10.3 ms | 6.8 ms | 1.0 ms |
| CPU copy, final build (the new default) | 7.1 ms | 8.8 ms | 6.2 ms | 0.9 ms |

- GMR was chosen in November because the CPU copy took 16.6 ms, which was the uncached strip. With that
  fixed the CPU copy wins, so `GMR_PRESENT` now defaults to 0. `make GMR_PRESENT=1` brings it back and
  makes the benchmark compare both.
- Idle desktop: 1.2 ms per drawn frame (1.0 compose, 0.1 upload), about 15 frames a second. The target is
  under 1 ms, so this is close but not there.
- Scaling a full screen: 2.0 ms at 1x, 2.6 ms at 0.75x. The canvas should fit on one core at 1080p, but
  compose is already above the 2 to 5 ms window budget, so surfaces (Phase 1) have to bring it down.
- The benchmark redraws today's desktop in full. It is not the canvas camera, which does not exist yet.
- Plain QEMU boots and draws the same screens. It is not used for timing.
- Host tests: 67 of 69 pass. `careui` (cannot find `careui.h`) and `ui_glyph` (its icon count is out of
  date) fail the same way at c94e4bd.
- Golden pictures: `home` and `files` already differed from `qa/golden/ref` at c94e4bd. The references have
  not been changed; `settings` will differ now because of the centring fixes.

### Phase 1: surfaces, compositor task, input

| Item | Status | Where, and what is left |
|---|---|---|
| 1.1 Surfaces | **Done in the kernel** | `gui/surface.c` (host-tested): create, map, commit, resize, destroy, ids that go stale, two buffers per window swapped on commit. A commit can name its damage or let the surface compare its two buffers. Apps are unchanged: `gfx_buffer_t` got an origin, so they still draw at their window's place (`tests/host/test_gfx_target.c`). Not done: user-mode syscalls, and any ARGB8888 user. Full-screen apps and windows mid-animation still draw straight to the screen. |
| 1.2 Compositor task | **Partial** | Frames start on a fixed 16 ms beat, whatever asked for them, and a beat without damage is skipped. The high-priority `compositor` task (`gui/latecursor.c`, `kernel/sched_pick.h`) takes over **the pointer only** when an app holds up the desktop loop. Composing windows and shell is still in the GUI task, so with a frozen app the pointer moves but windows do not. The rest moves when the shell becomes layers (Phase 6). |
| 1.3 Input | **Done** | `gui/inputq.c` (host-tested): TSC time per report, movement and wheel merged per frame, a button change ends the batch so short clicks are kept. The middle button is read (PS/2 and USB), nothing uses it yet. |
| 1.4 SMP strips | **Later option** | `smp_parallel_for()` exists. Not needed so far. |

**Results.** VirtualBox, 1920x1080, one core, profiler HUD on. Old and new builds run in turn, twice each.

| Whole-screen redraw every frame | Mean | p95 | Compose | Late frames |
|---|---|---|---|---|
| Phase 0 | 6.9 / 7.4 ms | 8.8 / 9.2 ms | 6.0 / 6.4 ms | 0 / 2 of 312 |
| Phase 1 | 6.8 / 6.6 ms | 9.3 / 9.4 ms | 5.5 / 5.4 ms | 0 / 0 of 312 |

- The Phase 1 mean includes the time apps take to draw into their surfaces, which is now a separate number
  (`render_us`, "apps" in the HUD). The gain is small, and p95 is slightly higher, because a window that refreshes
  adds its drawing to that frame. Compose is still above the 2 to 5 ms window budget. Not measured: where the rest goes.
- Idle frames did not get cheaper: 2.1 to 2.3 ms in these runs on both builds (other runs, on both, gave 1.0 to 1.6 ms).
  The target of under 1 ms is not met. Pip's 12 frames a second are most of what is drawn.
- Surfaces cost 14 MB for the benchmark's four windows.
- Plain QEMU, not a speed reference: from mouse report to finished frame 22 ms on average, 30 ms p95. Moving the pointer
  over a window presents 7% of the screen instead of all of it. VirtualBox input delay was not measured.
- A frozen app (QA build, typing "hangnow"): the pointer kept moving, also with night light on.
- Screens: home, desktop, Files, Settings and the clock panel are pixel for pixel the same as in Phase 0 (clock, Pip
  and meters masked). Looked at by eye: drag past the screen edge, resize, snap, overview, Flows, DOOM, Monitor, Terminal.
- Not tested in this phase: video and full screen in the browser, USB mouse, changing the resolution, Bigger pointer.
- Host tests: 70 of 72 pass. `careui` and `ui_glyph` fail as they did before Phase 0.

### Phase 2: spatial core

Off by default: Settings, Display, "Spatial desktop (preview)" turns it on (Phase 4). For tests the Terminal also drives it:
`canvas on|off|demo [n]|fit|here|zoom <percent>|look <x> <y>`.

| Item | Status | Where, and what is left |
|---|---|---|
| 2.1 World and camera | **Done** | `gui/camera.c` (host-tested both ways, with round trips): position and zoom in Q16 fixed point, zoom 1/16 to 4. `window_t.rect` is the world position. With the canvas off the camera stays home, so world and screen are the same. `gui/canvas.c` holds the one camera. Its target and velocity are in `gui/flight.c` (Phase 4). |
| 2.2 Layers | **Partial** | Backdrop, then windows through the camera, then the shell, which never moves. Desktop shortcuts and widgets are still part of the backdrop picture, so they stay on the screen too. They are separated in Phases 3 and 6. |
| 2.3 Mipmaps | **Done** | `gui/mip.c` (SSE2, host-tested): 1/2 to 1/16, made when first needed, and only the changed part is made again. Overview still makes its own thumbnails. |
| 2.4 Blits | **Partial** | Row copy at zoom 1, bilinear while moving, four samples per pixel once at rest (`gui/scale.c`), visible parts only. The premultiplied-alpha blend came with glass in Phase 3. |
| 2.5 Snapping to 1:1 | **Done** | `camera_snap()`, 100 ms after the last camera change. |
| 2.6 Culling and occlusion | **Done** | `gui/region.c` (host-tested) and `wm_plan_frame()`: covered windows, shadows and backdrop are not drawn. Used by the classic desktop too. |
| 2.7 Throttling | **Done** | Windows off the screen are not refreshed. Below 35% zoom a window refreshes at most 20 times a second. The optional `surface_hint` was not added. |
| 2.8 Damage | **Done** | A camera change redraws the screen, a content change only its place on the screen. |

Pointer, drag and resize, drag and drop, and captures are mapped through the camera. A window that fills the screen
uses the home camera. On the canvas there is no snapping to screen edges, and the arrange button centres the window at
actual size instead.

**Results.** VirtualBox, 1920x1080, one core. Camera moving all the time over 20 windows (24 with the benchmark's own),
2.5 s per run, three boots. Build with `PERF_BENCH=1`; the lines start with `[canvas-bench]`.

| Run | Windows drawn | Mean | p95 |
|---|---|---|---|
| Pan at 100% | 7 | 4.3 to 4.7 ms | 6.5 to 7.3 ms |
| Pan at 75% | 9 | 6.4 to 6.8 ms | 8.9 to 9.8 ms |
| Pan at 50% | 15 | 5.1 to 5.6 ms | 7.3 to 8.6 ms |
| Pan at 25% | 24 | 5.0 to 5.9 ms | 7.1 to 9.1 ms |
| All windows, 16% | 24 | 5.2 to 5.3 ms | 7.2 to 7.8 ms |
| Zoom 100% to 12% and back | 18 | 6.2 to 6.3 ms | 9.1 to 10.0 ms |

| Classic desktop, whole-screen redraw every frame | Mean | p95 | Compose |
|---|---|---|---|
| Phase 1, run in turn with Phase 2 | 6.9 / 6.6 ms | 9.6 / 8.7 ms | 5.6 / 5.3 ms |
| Phase 2 | 3.8 / 3.9 ms | 6.1 / 5.8 ms | 2.5 / 2.6 ms |

- A third Phase 2 run, not paired with Phase 1, was slower: 4.8 ms mean, 9.8 ms p95.
- **Plain QEMU misses the budget**: 13 to 44 fps, p95 35 to 104 ms. It emulates the processor in software. It was agreed
  as a reported number only; VirtualBox is the gate.
- Pan at 75% costs the most, because nearly full-size pictures are filtered. Mean compose there is 4.9 to 5.3 ms, at or
  just over the 5 ms window budget, before glass and better shadows are added.
- Memory: 162 MB for 24 window surfaces and 25 MB for their mip levels.
- Classic screens: home, desktop, Files, Settings and the clock panel are pixel for pixel the same as in Phase 0 (clock,
  Pip and meters masked).
- Looked at by eye in QEMU: clicking, typing, dragging a window, drawing in Paint, dropping a file on Terminal, Overview
  and the arrange button at 31%; 60% and 200%; DOOM in full screen from 60%; switching the canvas off.
- Not tested on the canvas: resizing by the edge, captures, right-click menus, Flow switching, the browser, Pip perching
  on windows. Not tested at all in this phase: real hardware.
- Host tests: 73 of 75 pass. `careui` and `ui_glyph` fail as they did before Phase 0.

### Phase 3: glass

| Item | Status | Where, and what is left |
|---|---|---|
| 3.1 Blurred wallpaper | **Done** | `frost_blur()` (`gui/frost.c`, SSE2, host-tested): quarter size, three box passes, scaled back up. Made when the wallpaper changes. The blurred copy is kept at full size (8 MB), because scaling it up in every frame costs about five times a copy. |
| 3.2 Shadows | **Done** | `gui/shadow9.c` (host-tested): one tile for a resting and one for a focused window, stretched and zoomed. The tiles do not depend on the theme, only the strength does. |
| 3.3 Corners | **Done** | `gfx_blit_window()`: the four corner squares are kept, the window is drawn, and the mask from `gui/aa.c` puts them back. |
| 3.4 Borders, focus ring | **Done** | `draw_edge()`: border, a light line inside it on glass, and the accent ring, which fades in 160 ms together with the shadow (at once with Reduce motion). |

Glass is on whenever the canvas is on. "Reduce transparency" and high contrast make everything solid. Classic is not
changed. How it works:

- Apps still paint solid colours. When a window's picture is finished, `frost_key()` makes the pixels in the theme's
  window, side pane and Terminal background colours see-through (premultiplied, so zoom filters them correctly). Text,
  buttons, cards and pictures stay solid.
- Only the title bar becomes glass in Browser, Paint, Photos, DOOM, Maze and 3D, where such a colour may be content.
- Glass always shows the blurred wallpaper, also where another window lies below. That is the plan's "tint only" case,
  and it keeps covered windows out of the drawing.
- The blurred wallpaper's brightness is limited (at most 120 of 255 in Dusk, at least 160 in Daylight) and the tint is
  84% solid for windows and 80% for panels. Without this, quiet text fell to a contrast of 2.6 over a white wallpaper.
  Now the worst case in windows is 4.2 to 4.5 in Dusk and 3.9 to 4.3 in Daylight (solid: 4.4 to 5.3).
- `theme_glass()` holds the values. Since Phase 5 they follow the tokens `color.glass_opacity`, `color.glass_tint` and `blur.strength`.

**Results.** VirtualBox, as in Phase 2, two boots of each build in turn.

| Run | Phase 2 mean / p95 | Phase 3 mean / p95 |
|---|---|---|
| Pan at 100% | 4.2 to 4.3 / 6.4 to 6.5 ms | 5.1 to 5.2 / 7.5 to 7.8 ms |
| Pan at 75% | 6.2 to 6.5 / 9.2 ms | 7.4 to 7.6 / 10.0 to 11.0 ms |
| Pan at 50% | 5.1 to 5.2 / 8.1 to 8.6 ms | 6.2 to 7.2 / 9.1 to 11.0 ms |
| Pan at 25% | 5.1 to 5.2 / 7.4 to 7.7 ms | 6.2 to 6.6 / 9.1 to 10.3 ms |
| All windows, 16% | 5.1 / 7.3 to 7.7 ms | 5.9 / 8.3 to 8.9 ms |
| Zoom 100% to 12% and back | 6.2 to 6.4 / 9.0 ms | 7.3 to 8.0 / 10.5 to 11.6 ms |
| Classic, whole-screen redraw | 3.6 to 3.8 / 5.5 to 6.0 ms | 3.8 / 6.2 to 6.4 ms |

- 62 fps in every run. An earlier Phase 3 build, run once and not in turn, was slower: up to 8.2 ms mean, 12.1 ms p95.
- The wallpaper blur takes 4.9 ms, once per change. A focused window's shadow takes 0.26 to 0.29 ms from the tile and
  0.65 to 0.71 ms the classic way (`[glass-bench]`).
- Classic screens: pixel for pixel the same as in Phase 0, on the same five screens.
- Looked at by eye in QEMU: Dusk and Daylight, dark and bright wallpapers, 27%, 60% and 100%, Home, Overview, the clock
  panel, dragging a window, switching the canvas off.
- Not looked at: the fade of the focus ring in motion, opening and closing windows on glass, and other screen sizes.
  Plain QEMU's frame rate was not measured again. Nothing was run on real hardware.
- Host tests: 75 of 77 pass. `careui` and `ui_glyph` fail as they did before Phase 0.

### Phase 4: motion and controls

| Item | Status | Where, and what is left |
|---|---|---|
| 4.1 Spring camera | **Done** | `gui/flight.c` (SSE2 doubles behind an integer interface, host-tested): the plan's implicit, critically damped spring in real time, at most 1/30 s per frame. Zoom moves in log space. The point under the pointer stays fixed, and a flight is a straight line on the screen. Omega is 12 for flights and zoom, 40 while the hand pans. |
| 4.2 Controls | **Partial** | All of the plan's mouse and keyboard controls work (table below). Left: touchpad panning (there is no touchpad driver), and free choice of every key. Only the letters, scroll to zoom and the Care key can be changed. |
| 4.3 Window motion | **Done** | On the canvas a window opens from 92% with a fade in 180 ms and closes the same way back. Its finished picture is scaled (`wm_view()`), so the content stays visible. Dragging and resizing follow the hand on a stiff spring (`wm_lead()`). Classic keeps its own motion. |

| Control | What it does |
|---|---|
| Scroll on empty canvas; Care+scroll anywhere | Zoom at the pointer, four notches per doubling. 100% is always a stop. Scrolling up zooms in. |
| Middle-drag; Care+left-drag on empty canvas | Pan. The middle button pans over a window too. |
| Double-click a title bar; Care+Enter | Fly to the window, at 100% |
| Care+O; Esc when no window has the keyboard | Show every window. A click on empty canvas takes the keyboard from the windows. |
| Care+0 | Back to 100% |
| Care+Arrow | Fly to the nearest window that way. Care+Shift+Arrow snaps, as Care+Arrow does on Classic. |

- Care is Super. With Settings, Keyboard, Care key on "Ctrl Space", holding Ctrl+Space works like Super on the canvas,
  for a virtual machine whose host keeps Super. A tap still opens Home.
- Alt+Tab, the Shelf and reopening an app fly to the window when less than two thirds of it shows or the zoom is
  below 50%.
- The switches are in `~/.shell` (`canvas <on> <scroll to zoom>`). With Reduce motion the camera jumps.

**Results.** VirtualBox, 1920x1080, 20 windows, 2.5 s per run. Phase 3 is one boot between the Phase 4 boots (the log of
a second one was lost). Phase 4 is four boots.

| Run | Phase 3 mean / p95 | Phase 4 mean / p95 | Frames over 16.6 ms, Phase 4 |
|---|---|---|---|
| Pan at 100% | 6.2 / 9.8 ms | 5.4 to 6.3 / 7.9 to 11.0 ms | 0 of 156 |
| Pan at 75% | 9.5 / 14.0 ms | 8.0 to 9.5 / 10.6 to 15.0 ms | 1 to 3 |
| Pan at 50% | 6.9 / 10.2 ms | 6.8 to 7.4 / 10.3 to 10.9 ms | 0 |
| Pan at 25% | 6.9 / 9.8 ms | 6.7 to 7.2 / 10.2 to 10.9 ms | 0 to 1 |
| All windows, 16% | 6.3 / 9.4 ms | 6.2 to 6.8 / 9.6 to 10.7 ms | 0 |
| Zoom 100% to 12% and back | 8.4 / 11.8 ms | 8.3 to 8.4 / 12.3 to 12.6 ms | 0 to 1 |
| Flights and wheel zoom (new) | | 8.7 to 9.7 / 13.5 to 15.2 ms | 2 to 5 |
| Windows opening and closing (new) | | 8.6 to 8.9 / 12.2 to 12.9 ms (two boots) | 1 |

- 61 to 62 fps in every run. The host was slower than on the day of the Phase 3 table, in both builds.
- Flights miss the beat in 1 to 3% of the frames. How late those frames are is not recorded.
- A fifth boot, while other programs ran on the host, had 10 late frames at 25% and 29.7 ms p95. It is not in the table.
- The first two boots' "windows" runs are left out: all 20 slots were taken, so no window opened. The benchmark now frees one.
- Plain QEMU (no acceleration, one run) misses the budget: 38 to 62 fps, 9.8 to 23.3 ms mean, with flights at 39 fps.
- Classic screens: pixel for pixel the same as in Phase 0, on the same five screens.
- Looked at by eye in QEMU: every control in the table, plus Ctrl+Space held and tapped, the
  Settings switches, dragging and resizing, a window half closed, minimise and restore, Alt+Tab, snapping, Reduce motion.
- Not looked at: the saved switch after a restart, the HUD graph during a flight, other screen sizes, real hardware.
- Found, older than this phase: 1366x768 shows a scrambled picture in plain QEMU (also in the Phase 3 build), and
  `make host-test` skips `sched_pick`, because `HOST_TESTS :=` further down drops it. It passes when run by itself.
- Host tests: 76 of 78 pass. `careui` and `ui_glyph` fail as they did before Phase 0.

### Phase 5: themes

Try it: turn on Spatial, then pick a photo in Settings, Appearance. "Colors from wallpaper" turns the matching off.
The Terminal command `look` shows every token and changes it: `look set radius.window 24`, `look save my.look`.

| Item | Status | Where, and what is left |
|---|---|---|
| 5.1 Tokens | **Done, one read-only** | 27 tokens with a name, type, default and limits in `gui/look.c`. `font.mono` (JetBrains or Plex) and `font.size.title` (18 to 40) can be changed since Phase 8. `space.unit` stays read-only: every layout in CareOS is built on its 4 px step. |
| 5.2 Service API | **Done in the kernel** | `gui/theme.h`: `theme_get`, `theme_set`, `theme_subscribe`, `theme_load`, `theme_save`. Values are read straight from memory. The shared read-only page per process waits: user programs cannot open windows yet, so nothing could use it. |
| 5.3 No hardcoded colours | **Done** | All colours are in `gui/theme_defaults.h`. `tools/check-colors.py` runs in every `make` and stops it on a colour written elsewhere, or on a corner radius of 5 or more. Exempt: Pip's drawing and the generated app icons. |
| 5.4 Palette from wallpaper | **Done** | `gui/palette.c`: 64x64, Oklab, k-means with k = 6, accent by size and chroma, text at 4.5:1 or better. "Auto" follows the picture's lightness. |
| 5.5 Fades | **Done, another way** | See below. |

How it fits together: `gui/theme_build.c` starts from the designed colours, then applies the wallpaper or a theme
package, the accent, the user's own tokens, and high contrast. `gui/theme.c` holds the one result, `g_theme`.

Differences from the plan:

- **The fade mixes two finished pictures** over about 300 ms, instead of moving each token in Oklab. Each window is
  redrawn once, not 20 times. The mix is done on screen colours, so the middle of a fade can look a little grayer.
- The fade and the wallpaper colours belong to Spatial. Classic and Reduce motion change at once.
- A drawn Care wallpaper gives no palette: it is painted from the accent itself.
- Colours that carry a meaning stay the same in every theme: file kinds, code, Terminal schemes, Flow colours,
  Paint's colours, and the small Daylight and Dusk pictures in Settings. They have names in `gui/theme_defaults.h`.
- `color.shadow` colours only the soft shadows of panels. A window's shadow in Spatial can only darken.
- Text straight on the desktop turns dark on a light picture (Spatial only).
- Only literal corner sizes passed to the rounding functions are checked. Font sizes are not.

Fixed on the way: a theme package of one user no longer stays on for the next one who signs in.

**Results.** VirtualBox, 1920x1080, five boots of each build, alternating, nothing else running. Mean / p95 in ms, averaged over the boots:

| Run | Phase 4 | Phase 5 |
|---|---|---|
| Moving at 75% zoom | 8.6 / 12.5 | 9.4 / 14.2 |
| Zooming | 7.8 / 11.7 | 7.9 / 12.5 |
| Flying | 9.0 / 12.9 | 9.5 / 13.9 |
| Windows opening and closing | 10.0 / 14.6 | 9.9 / 14.3 |

- The boots of one build differ by more than the two builds do. A small slowdown when moving and flying cannot be ruled out.
- Runs over the 16.6 ms limit (p95): 2 of 40 for Phase 5, 1 of 40 for Phase 4.
- These boots are from just before the last change, which only concerns `blur.strength 0`.
- A fade in VirtualBox: 20 frames, 6.7 to 7.9 ms each. The frame before it, which redraws everything, takes 39 to 47 ms.
  Finding the palette takes 1.0 to 1.5 ms, once for each picture.
- A fade in plain QEMU: 12 to 16 ms a frame, and up to 89 ms while the host was busy.
- Classic: six screens compared with Phase 4, run at the same time with the same steps. Only the blinking text cursor differs.
- A colour planted in a test copy stopped `make`.
- Looked at in QEMU: pink, gray, teal and blue pictures, Daylight, Dusk and Auto, the middle of a fade, Files, Calendar,
  Settings, Home, high contrast, Reduce motion, tiled pictures, `look` set, reset, save, load and wrong values.
- After a restart the Settings switch, the photo and its colours are back (QEMU), and so are tokens set with `look` (VirtualBox).
- Not looked at: a Theme Studio package together with a photo, two accounts taking turns, `wallpaper.mode fit` with a
  picture of another shape, the other apps in pink, real hardware.
- The shipped archive holds three photos, each used for two of the six slots. That is older than this phase.
- Host tests: 79 of 81 pass. `careui` and `ui_glyph` fail as they did before Phase 0.

### Phase 6: CareShell

Try it: turn on Spatial in Settings. The top bar, the tool rail and the command bar are CareShell's. Ctrl+Right goes to the next Flow.

| Item | Status | Where, and what is left |
|---|---|---|
| 6.1 A separate task | **Done** | `gui/careshell.c`. A kernel task, not a user process: user programs cannot open windows yet. |
| 6.2 Layer surfaces | **Done** | `gui/layers.c`: role, anchor, margins, exclusive zone, input. The camera never moves them. Background and bottom are supported but nothing uses them until Phases 7 and 8. |
| 6.3 Spatial layout | **Done** | Top bar, left rail (overview, add, tidy, pin) and command bar. The big clock and the visualizer are widgets (Phase 7); since Phase 8 their text is drawn at its exact size. |
| 6.4 Flows as regions | **Done, another way** | `gui/flowmap.c`. See below. |
| 6.5 Surviving a crash | **Done** | `gui/shellguard.c`: the shell is restarted, the desktop and the windows stay. A hang is only caught while the shell is the running task. |

Differences from the plan:

- **The camera does not fly between Flows.** It is placed at the new region at once, behind the curtain animation the
  developer asked for (`gui/curtain.c`). Zooming out still shows all regions, with their names.
- Classic keeps the opaque Shelf. It is drawn by the same CareShell task.

Asked for along with this phase:

- **Start screen** (`gui/session/boot.c`, `gui/bootline.c`), after the "Everyday" design. Every row shows a real result:
  processor, memory, disk, network, Flows. The hardware rows replay results found before the screen exists.
- **Twelve background colours** (`gui/care_wallpaper.c`). The three test pictures are gone from the system, but not from the git history.
- **Own pictures** (`gui/wallpics.c`) from Downloads, Pictures or the home folder: Settings, or "Set as background" in Files.
- **The colour ring on a click is gone.**

Fixed on the way:

- The scheduler never woke the desktop (task 0) from a timed sleep.
- A key now carries the modifiers held when it was pressed (`drivers/keyboard.c`). Before, a quick Ctrl+Right could reach the desktop after Ctrl was let go.

**Results.** VirtualBox, 1920x1080, 19 windows, nothing else running:

| Run | Mean / p95 in ms |
|---|---|
| Moving at 75% zoom | 8.1 / 11.5 |
| Zooming | 7.9 / 11.3 |
| Flying | 8.4 / 13.0 |
| Windows opening and closing | 8.1 / 11.1 |

- All runs 62 fps and PASS.
- **Corrected in Phase 7.** The table that stood here was wrong: a mistyped image name made VirtualBox start the Phase 4 image
  still in its drive. These are new measurements of the Phase 6 image. `qa/next/vbox-drive.ps1` now stops when the image is missing.
- Flow curtain: 1.4 to 1.9 ms a frame in VirtualBox, worst 5.3. In QEMU about 10 ms, worst 22.
- Start screen in VirtualBox: 2.5 ms a frame, worst 13.4, finished after 2.3 s.
- Classic against Phase 5: desktop and Files identical, Home differs by the blinking cursor, Settings by the new background page.
  Terminal and the side panel were not compared again.
- Host tests: 85 of 87 pass. `careui` and `ui_glyph` fail as they did before Phase 0.
- Not looked at: the pin button, moving a window between regions, a session restored in both modes, the start screen in
  Daylight, a hanging shell, real hardware.

Known and older than this phase: the network address, router and DNS were fixed values (fixed after Phase 7: `net/dhcp.c`).
Files, Settings (Storage) and About say nothing is kept when there is no ext2 disk, although the home folder is.

### Phase 7: Widgets

Try it: Settings > Display > Widgets, or `widget` in the Terminal. How to write one: [WIDGETS.md](WIDGETS.md).

| Item | Status | Where, and what is left |
|---|---|---|
| 7.1 File format | **Done** | `gui/cwidget.c`, all elements of the plan and a text field. The script is the Care language with 11 functions and nothing else. |
| 7.2 Data sources | **Done as far as there is data** | `gui/wsource.c`. `media.artist`, `media.art` and `media.lyrics` are empty, `battery` is 0: nothing in CareOS knows them. The FFT (`kernel/spectrum.c`) was planned for Phase 8. |
| 7.3 Hot reload and safety | **Done** | `gui/widgethost.c`. A mistake keeps the old version and names the line. Scripts have a step limit, widgets a time budget. |
| 7.4 Built-in widgets | **Done** | `widgets/`: clock, flip clock, media, visualizer, system, Flows, notifications, Pip. Only the clock is on from the start, and only in Spatial. |

How it fits in: a widget is a picture that CareShell draws. Those below the windows become part of the cached desktop, so one
that does not change costs nothing. One that does is mended into the cache, box by box. One wholly under windows waits.

Differences from the plan:

- Text used the nearest of the fixed font sizes. Since Phase 8 it is drawn at its exact size.
- The budget is measured in real time, as there is no processor clock per task.

Fixed on the way:

- The table of files in memory held 128 entries and was nearly full. The new files would have filled it: no more files could be made. It holds 512 now.
- Opening a file for CareStudio without CareStudio installed crashed the app that asked (`gui/fassoc.c`).
- The benchmark crashed when windows restored from the last session left no room for its own. It closes them first.

**Results.** VirtualBox, 1920x1080, 20 windows: all runs 62 fps and PASS.

| Run | Phase 6, mean / p95 in ms | Phase 7 |
|---|---|---|
| Moving at 75% zoom | 8.1 / 11.5 | 8.2 / 11.4 |
| Zooming | 7.9 / 11.3 | 8.7 / 12.6 |
| Flying | 8.4 / 13.0 | 8.7 / 12.4 |
| Windows opening and closing | 8.1 / 11.1 | 8.2 / 11.0 |

- One boot each. Phase 7 had one window more.
- One redraw: clock 0.14 ms, system 0.07, visualizer 0.27, media card with moving ring 0.37. While sound plays the ring is redrawn
  30 times a second and a frame takes 1.3 ms on average. The clock was drawn twice in half a minute.
- In QEMU the first drawing of the media card took 27 ms, later ones are far shorter. Nothing was paused wrongly.
- Tried in QEMU: live edits, a broken file, an endless script, deleting a file, typing, the slider, dismissing, switching Flows, `top` and `overlay`, Daylight.
- Classic against Phase 6: Home, desktop, Files and the first Settings page are identical, the Terminal differs by its blinking cursor.
- Host tests: 88 of 90 pass. `careui` and `ui_glyph` fail as they did before Phase 0.
- Not looked at: a widget so slow that the time budget pauses it (host-tested only), a picture file in a widget, two users,
  the widget list in Settings scrolled to its end, real hardware and real speakers.

### Phase 8: pictures, fonts, sound, moving backgrounds

Try it: Settings > Appearance > Moving, or right-click a picture in Files and choose Set as background.
`look set font.size.title 32` and `look set font.mono plex` in the Terminal.

| Item | Status | Where, and what is left |
|---|---|---|
| 8.1 Pictures | **Done** | `gui/image_photo.c`: PNG, JPEG, GIF, WebP and QOI, recognised by their first bytes. Backgrounds and Photos use it (until now a PNG or JPEG background could only fail). Pictures are read by a task of their own, so a 12-megapixel photo no longer stops the desktop for 170 ms. A JPEG cut short is refused instead of being filled with green. |
| 8.2 Fonts | **Done** | `gui/vfont.c` (stb_truetype and a glyph store of at most 3 MB) and `gui/vtext.c`. Any size, kerning, Latin, Greek and Cyrillic; a letter one typeface lacks is taken from another. Six cuts in `fonts/scaled/` (Onest, Bricolage, JetBrains Mono; OFL), 258 KB, made by `tools/cut-fonts.py`. The ready-made sizes stay as they were. |
| 8.3 Sound | **Done** | HDA (QEMU `intel-hda` and `ich9-intel-hda`) and AC97 play the test tune completely; the visualizer follows it. The tap and the FFT were done in Phase 7. |
| 8.4 Moving backgrounds | **Done** | `gui/livewall.c`: Drift, Mist and Fireflies, drawn at a quarter of the size every 32 ms and enlarged. They rest when a window fills the screen, during Home, the overview, a Flow change or a drag, and with Reduce motion; they slow to 64 or 128 ms, and stop, when the computer is too slow. |

How it fits in: text in a size that is not ready-made is drawn from the glyph store, so a letter is rendered once per size.
A moving background asks for a whole frame only when its next picture is due and nothing covers it; glass keeps its blurred
copy for 4 s, so windows are not put together anew for every picture.

Differences from the plan:

- The equalizer is not in this phase: the plan's text for Phase 8 does not name it.
- No video backgrounds, as the plan says.
- `space.unit` stays read-only (above).

Fixed on the way:

- A background in a picture format CareOS did read for Photos could not be used (8.1).
- The first version of the picture task lost 2 MB with every picture: a task's stack is only given back when it is reaped.
  One task is now started again for each picture.
- The first version of the moving background did not rest behind a filled window: the bars and the round window corners
  counted as "seen".

**Results.** VirtualBox, 1920x1080, 20 windows: all runs 62 fps and PASS. Phase 7 and Phase 8 one after the other, alone.

| Run | Phase 7, mean / p95 in ms | Phase 8 |
|---|---|---|
| Moving at 75% zoom | 7.6 / 10.5 | 7.7 / 10.7, 7.7 / 10.5 |
| Zooming | 7.4 / 10.8 | 7.7 / 10.7, 7.7 / 11.7 |
| Flying | 8.8 / 13.6 | 8.1 / 11.8, 8.3 / 11.5 |
| Windows opening and closing | 7.8 / 11.0 | 7.8 / 10.9, 7.6 / 10.6 |
| Classic, four windows: composing | 2.9 | 2.9, 2.9 |

- A moving background costs 5 to 7 ms for each of its pictures (QEMU and VirtualBox), 30 times a second. Over the Classic
  benchmark it added 1.6 ms a frame on average; the benchmark moves windows itself, so it does not rest there.
- Waits of the desktop while backgrounds were set (QEMU): 12-megapixel JPEG at most 36 ms, PNG, WebP, GIF and a broken JPEG at most 28 ms (a frame alone takes 16).
- Covered for 9 s, Drift changed by 0.0 in both looks; the log shows 36 rests and no picture a second.
- Classic against Phase 7: Home, desktop, Files, Calculator, Terminal and Editor identical apart from blinking cursors. Settings
  > Appearance has the new Moving row.
- Host tests: 92 of 94 pass. `careui` and `ui_glyph` fail as they did before Phase 0.
- The release image boots to the login screen.
- Not looked at: real hardware and speakers, a 4K screen, scripts other than Latin, Greek and Cyrillic, two users choosing
  pictures at once, a photo on a disk slower than QEMU's.

### Phase 9: Looks, the settings for every token, look packs, Pip theming, classic mode

Try it: Settings > Appearance. Rest the pointer on a Look to try it, click to keep it. Scroll down to "Every part of the
look" (Show all) and "Look packs" (Export, Use). Ask Pip "make it darker and calmer", "purple", "a bit rounder",
"use the aurora look" or "reset my look". Leave the computer alone for five minutes to see the rest screen.

| Item | Status | Where, and what is left |
|---|---|---|
| 9.1 Looks gallery | **Done** | `gui/looks.c` (pure, host-tested): Dusk, Daylight, Aurora, Ember, Paper, Neon, Forest and Classic. Each sets light or dark, a background, an accent, token changes, widgets and the layout. `gui/looks_apply.c` applies them with the 300 ms fade. In Settings they are a row of cards with chevrons; every card is a small drawing of the Look in its own colours (background drawn once and kept). Resting the pointer on a card for 450 ms tries it on the whole desktop; moving away puts the old look back after 250 ms. |
| 9.2 Settings app | **Done** | "Every part of the look" lists each token by kind: colours as a swatch plus a `#rrggbb` field, words as a segmented choice, numbers with − and + inside the token's allowed range, each with its own undo. `space.unit` (fixed), `font.ui` (under Font) and `wallpaper.path` (the pictures above) are shown but not edited there. The "Colors from wallpaper" switch existed already. **Per-monitor targets are not done**: CareOS drives one display. |
| 9.3 Look packs | **Done** | One `.carelook` file: a text header (`CARELOOK 1`, name, mode, background or picture, accent, layout, widgets), the tokens, then up to 12 files (pictures and `.cwidget`). Limits 12 MB a file, 24 MB a pack, names `[A-Za-z0-9._-]` only. Export writes `~/My look.carelook`; packs in home, Downloads and Documents get a Use button. Import never overwrites a file of yours: identical files are reused, others are renamed `look-<name>`. A damaged, newer or too-large pack is refused with the reason. |
| 9.4 Pip theming | **Done** | `gui/pip/pip_look.c` (pure, host-tested) turns a phrase into token changes; the actions `look.set`, `look.apply` and `look.reset` go through the validated action list, which checks each value against the token's range. Offline. It only acts on a phrase about the look: "play green day" or "good night pip" do not change anything. |
| 9.5 Classic mode | **Done** | Settings > Appearance > "Spatial desktop". **Spatial is now the default for new users**; a saved choice is kept. Off is the opaque Next desktop: zoom 1.0, one screen for each Flow. The Terminal's `canvas on/off` now saves the choice too. |
| Rest screen | **Done** (asked for with Phase 9) | Replaces the green Matrix screensaver: the desktop fades through dark into a slow Mist in the accent colour with a large clock and the date, which drift slowly so no pixel stays lit. With Reduce motion the mist stands still and the clock moves once a minute. Any key, click or movement of more than 10 px ends it. `gui/rest_path.c` (pure, host-tested). |

How it fits in: a Look is token changes plus the settings that already existed (background, accent, widgets, layout),
so trying one is one theme change and one fade; the preview cards are drawn from the same tokens. Nothing is drawn
every frame that does not change: the rest screen draws its mist at a quarter of the size, 25 times a second.

Differences from the plan:

- Per-monitor background targets: CareOS has one display output, so there is nothing to target yet.
- Trying a Look by hovering changes colours, background and tokens only; widgets and the layout change when you click.
- The Classic Look sets the classic layout; the other seven set Spatial.

Fixed on the way:

- "play green day" turned the accent green (any short phrase of known words counted). Now every word must be about the look.
- The first rest screen took 33.7 ms a picture (mist at full size 26.7 ms). Measured, then drawn at a quarter of the size: 6.8 ms, worst 14.3 ms (QEMU).
- Light Looks were previewed on a dark background.
- Editing a colour field started with the old value in it, so typing added to it. It now starts empty.

**Results.** VirtualBox, 1920x1080, 20 windows: all runs 61 or 62 fps and PASS. Phase 8 and Phase 9 one after the other, alone, twice.

| Run | Phase 8, mean / p95 in ms | Phase 9 |
|---|---|---|
| Moving at 75% zoom | 8.2 / 11.0, 8.2 / 11.3 | 8.2 / 11.4, 8.6 / 12.4 |
| Zooming | 8.0 / 11.1, 7.9 / 11.6 | 8.1 / 11.8, 8.0 / 11.7 |
| Flying | 8.5 / 12.6, 8.6 / 12.5 | 8.7 / 12.9, 8.6 / 13.2 |
| Windows opening and closing | 8.1 / 11.2, 8.3 / 11.4 | 8.1 / 11.1, 8.1 / 11.3 |
| Classic, four windows: composing | 3.2, 3.2 | 3.0, 3.0 |

- Classic against Phase 8 (QEMU, both switched to classic): Home, desktop, Files, Calculator and Editor identical; Terminal
  differs only in its blinking cursor; Settings > Appearance has the new Looks, tokens and packs.
- QEMU: clicking Aurora applies it; resting on Ember turns the desktop orange and moving away brings Aurora back
  (pixel (15,19,29) → (192,105,56) → (15,19,29)); Export then Use of the pack; title size 24 → 25 and speed 1 → 1.15 with
  the steppers; Pip phrases above. No panics.
- Host tests: 95 of 97 pass. `careui` and `ui_glyph` fail as they did before Phase 0.
- Not looked at: the rest screen in VirtualBox and on real hardware, a pack made on another computer, two monitors.

### Phase 10: VirtIO-GPU and the present backend

Try it: QEMU with `-vga virtio` (virtio-vga), or `-vga none -device virtio-gpu-pci`. About > Display says
"VirtIO-GPU, host transfers". Boot with `novgpu` to compare with the CPU copy.

| Item | Status | Where, and what is left |
|---|---|---|
| 10.1 VirtIO-GPU 2D | **Done** | `drivers/virtio_gpu.c`, commands in `drivers/vgpu_cmd.c` (pure, host-tested against the spec's byte layout). `RESOURCE_CREATE_2D`, `RESOURCE_ATTACH_BACKING` pointing at the back buffer, `SET_SCANOUT`; each frame `TRANSFER_TO_HOST_2D` plus `RESOURCE_FLUSH` for the damaged rects only. Polled control queue, up to 64 requests in flight. Mode changes in Settings > Display rebuild the resource. A panic, or a host that stops answering for 100 ms, resets the device so the framebuffer shows again. |
| 10.2 `render_backend_t` | **Done** | `gui/render_backend.h`: bind, unbind, present a rect, end a frame, and optionally send without waiting (kick) and wait later (settle). VirtIO-GPU and VMSVGA's GMR blits are the two backends; with none, or a rect a backend refuses, `gfx.c` copies with the CPU as before. A 3D backend (virgl, a real GPU) goes here. |
| 10.3 VirtualBox | **Unchanged** | VMSVGA is already a driver (Phase 0); its default stays the CPU copy plus `UPDATE`, which measured faster there than GMR blits. |

How it fits in: the host reads the back buffer itself, so the frame must not be painted over while it reads.
The desktop's own frames are sent without waiting and settled just before the next frame starts (and before the
late cursor draws); every other loop (fade-in, rest screen, boot) waits at the end of its frame.

Differences from the plan:

- `-device virtio-gpu-pci` next to another display card is left alone: only the card that shows the boot screen is used,
  or the screen in use would stop changing. With no other card, CareOS now draws in RAM and that card shows it
  (before this phase GRUB's text buffer at 0xA0000 was taken for a 1080p screen).
- No cursor queue: the pointer is drawn into the frame, as on every other path.
- Resolution with `virtio-gpu-pci` alone is the host's preferred mode (1280x800 by default); it cannot be changed in
  Settings yet. With virtio-vga all modes work.

Fixed on the way:

- The first version waited for the host at the end of every frame: under KVM that made presenting slower than the
  CPU copy (1.49 ms against 0.85). Measured, then the wait moved to the start of the next frame, where it is 2 µs on
  average (35 µs at worst): the host is long done by then.
- The wait used the microsecond clock, which is not calibrated that early in boot: the first command "timed out" at once.

**Results.** QEMU 1920x1080, the pan benchmark runs both paths one after the other in the same boot.

| QEMU | VirtIO-GPU present, mean | CPU copy | Pan test fps (VirtIO-GPU / CPU) |
|---|---|---|---|
| KVM | 0.08 ms | 0.84 ms | 62 / 62 |
| No KVM (TCG) | 0.08 ms | 4.3 ms | 30 / 23 |

- Without KVM the benchmark still fails the 60 fps test: composing alone takes about 22 ms there.
- VirtualBox, 20 windows, Phase 9 and Phase 10 alternating, alone: all runs 61 or 62 fps and PASS, same times
  (pan 5.1 / 5.1 ms, present 1.07 / 1.01 ms).
- Classic against Phase 9 (standard VGA): identical apart from the blinking cursor.
- virtio-vga against standard VGA, same steps: identical apart from the processor percentage.
- Panic (QEMU NMI) on virtio-vga: the red panic screen shows. Settings > Display 1920x1080 to 1600x900: correct picture.
- Host tests: 96 of 98 pass. `careui` and `ui_glyph` fail as they did before Phase 0.
- Not looked at: real hardware with a VirtIO GPU (cloud VMs), several scanouts, virgl.

## 6. The reference video

The video shows "Monolith", a Linux shell. Seen in it, in addition to the plan's description:

- **Circular reveal.** Settings, the wallpaper picker and panels open through a growing circle, and the edge
  bends the picture like a lens. The plan does not mention it. A plain circular mask is cheap with surfaces
  and fits Phase 4.3; the lens edge is an optional extra.
- A fullscreen-sized window covers the wallpaper completely and the dock is hidden for part of that time, so the dock
  needs auto-hide.
- The wallpaper picker has two views, a grid and the large-card carousel.
- The launcher is a small list above the dock, and the whole scene blurs at one point near the end.
- The control center has tabs (controls, overview, monitor, gaming) and resizes smoothly between them.
- Windows are dark and only slightly see-through. Strong glass is used for panels, not for windows.

References B (DeskHorizon screenshot) and C (Caelestia video) were not attached. For those only the plan's
text was used.

## 7. Order used for Phase 0 (finished)

1. Measure again in VirtualBox: idle, the four-window benchmark, and a full-screen pan made from existing
   blits. This shows early whether one core is enough for the canvas.
2. Remove the pointer easing.
3. Extend write-combining to the whole framebuffer.
4. Write the SSE2 bilinear blit with its reference test, and time it. It is the largest item in the
   frame budget and decides whether the SMP strips are needed.
5. Fix the off-centre elements that the pixel inspector shows.
