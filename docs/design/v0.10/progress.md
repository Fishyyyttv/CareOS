# CareOS v0.10: build progress

Plan: "CareOS v0.10 — Build Plan" (claude.ai/artifact/LxgpyGAErPh4E3ECDtf4Hb).
Branch `release/v0.10` in worktree `D:\careos_work\v010`, from `redesign/next` at 764566c.
(`D:\careos_work\merged` keeps its own uncommitted web-engine work; nothing here touches it.)

## Where the plan already stood on redesign/next

Much of Phases 3 to 5 landed in the CareOS Next passes (see `docs/design/careos-next/progress.md`):
theme tokens, Shelf, Home, Flows (up to six, saved), Later and Focus, Pip in the Shelf,
ext2 indirect blocks, Calculator, Clock, Photos, Files with preview and Trash undo, the
Next Settings pages. Write-combining (PAT) and `rep movsq` row copies were also already in.
The plan's open question on Flows (four or six) is settled in code: six.

## Phase 0: measure (done)

- `include/version.h` owns the version (0.10.0, "v0.10", codename Next, ISO label
  `CAREOS_0_10`). About, Settings, Terminal banner, `uname`, `sysinfo --version`, Pip,
  `/System/version` and the boot log read it. `make version-check` (a dependency of the
  ISO) fails on quoted "CareOS v9", "v9.0", "Version 10" strings.
- Frame HUD: Care+Shift+P (or Ctrl+Alt+P). Two lines plus a 2 s frame graph: fps, avg,
  p95, CPU, heap; compose ms, present ms, damage % of screen, late frames (over 16.7 ms).
- `make PERF_HUD=1` turns the HUD on at boot and streams, once a second:
  `[perf] ... compose_us= present_us= damage_pm=` and `[perf-why] b<bit>=<frames>`, the
  number of frames each redraw source asked for (bits listed in `gui/perf.c`; b0 counts
  partial frames). `PERF_BENCH=1` adds `[perf-split]` to the 10 s benchmark.

### Bottleneck, with numbers (VirtualBox "CareOS-gpu-test", 1920x1080, GMR present)

| Baseline | compose | present | damage | other |
|---|---|---|---|---|
| Benchmark (4 windows, one orbiting) | 12.4 ms | 2.7 ms | 100 % | p95 31 ms, worst 153 ms, 28 frames > 33 ms |
| Idle, Home open | ~4 ms | ~1.6 ms | 100 % | 60 fps, ~40 % CPU |
| Idle desktop | ~4 ms | ~1.7 ms | 100 % | ~16 fps, ~20 % CPU |

Compose, not copy, was the cost, and every frame redrew and presented the whole screen:
the desktop cache blit marked the frame fully dirty. Two sources kept the GUI busy for
nothing: Home asked for a frame every loop pass (the mouse router set `needs_redraw`
unconditionally; also the caret), and so did any pointer resting on the Shelf.

## Phase 1: renderer (in progress)

Done:

- Damage-limited frames. `gui/damage.c` (host-tested, `tests/host/test_damage.c`)
  collects rectangles. A frame is partial only when every reason for it was damage-aware:
  Pip's square in the Shelf, the Home caret, window-drag motion, the benchmark's window.
  The cursor's old and new place and the HUD are added. Up to four boxes, each composed
  bottom-up in its own pass under a frame clip, then only those boxes are presented. Any
  other reason, or more than 60 % of the screen, composes the whole frame as before.
- Frame clip in `gui/gfx.c`: every clip intersects it; the clip-ignoring writers (cache
  blits, parallax, clear, blur, `gfx_blend_image`, scaled blit, `gfx_blit`, hue pass) now
  honour it, so outside the boxes the back buffer still equals the screen. Desktop,
  wallpaper and window caches are not captured during partial passes.
- Windows wholly outside a partial frame's boxes skip their draw.
- A dragged window is a surface: captured on the button-down frame, blitted while it moves.
- Redraws only when something changed: the mouse router redraws on a mouse change, not on
  every pass; Home's caret asks for a partial frame twice a second.
- `make NO_PARTIAL=1` composes whole frames always (A/B and kill switch).

Results:

- VirtualBox idle desktop: ~14 % CPU (was ~20 %); damage average ~25 to 35 %.
- VirtualBox idle with Home open: 17 fps, ~16 % CPU (was 60 fps, ~40 %).
- VirtualBox benchmark: p95 9 ms (was 14 to 31), worst 16 ms (was 80 to 153), no frames
  over 33 ms. Still full frames: the benchmark moves the browser window restored from the
  session, which with its shadow covers more than 60 % of the screen.
- QEMU TCG drag of Calculator (same script, `NO_PARTIAL=1` vs on): frame 9.9 -> 6.0 ms,
  compose 7.4 -> 5.0 ms, present 2.5 -> 1.0 ms, CPU 49 -> 35 %; idle CPU 23 -> 13 %.
  Screenshots mid-drag and after the drop show no trails.

Second pass (2026-11-28):

- The heartbeat composes only the Shelf bar three beats in four; every fourth (1 Hz)
  stays whole so content that changes without asking (Terminal output, downloads) still
  shows. A glance/meter change, or any backdrop rebuild, upgrades to a whole frame first
  (caches are captured only from whole frames).
- Hovering along the Shelf is a partial frame (bar + 40 px of tooltip above it) once the
  pointer was already on the Shelf; entering or leaving it stays whole.
- Window shadows skip the rows a partial frame cannot show. A nine-slice cache would not
  save the blending, which is the cost, so it was not built.
- Motion audit: every spring steps by elapsed ms. The window manager treated a gap over
  64 ms as 16 ms (a stall slowed motion down); it now uses the real gap, clamped at 64 ms,
  and 16 ms only for an animation's first frame.
- Frame clock: the loop already presents at most every 16 ms on the 1 kHz PIT and reads
  the mouse once per pass, so it stays.

Results with everything (VirtualBox, 1920x1080): idle desktop 2.1 ms per frame (was ~6),
15 of 16 frames partial, 12 to 13 % CPU (was ~20 %); benchmark p95 8 ms, worst 15 ms.

Still open (Phase 1): hover over the desktop and inside windows is whole-frame (its
owners would have to report old and new hover rects). WHPX does not boot CareOS (stalls at
the e1000 reset; with `-nic none` at the splash), so nothing was measured under WHPX/KVM.
The main loop's own work (network poll, search index, cookie tick) is most of the idle CPU
that remains.

## Phase 2: exact drawing (done, tools in place)

- Anti-aliased corners: `gui/aa.c` (host-tested) gives one coverage mask per radius,
  cached; `gfx_rect_rounded`, `_blend`, `_outline` and `gfx_circle_fill` mirror it to all
  four corners. The old corners were aliased and off by one between left and right.
- Layout helpers in `gui/gui.h`: `px_round` (Q8 to pixels, once), `center_in` (the one
  centring helper). `gfx_role_label_y` centres a label by its ink (cap height to
  baseline) instead of its cell; `gfx_role_baseline` sets two sizes on one baseline.
  About 80 label sites in the kit, Shelf, Home, session screens and apps now use it
  (Terminal and the Editor keep their cell grids).
- Pixel inspector, Care+Shift+G (Ctrl+Alt+I in a VM): 16 px grid, the 4 px grid around
  the pointer, every box the drawing library drew, red when off grid (sizes in 4s;
  positions relative to the enclosing box; windows and client areas are exempt), and the
  box under the pointer with its size. Calculator's keys were off grid and are fixed.
- Golden screenshots: `qa\golden\golden.ps1` boots the QA build, captures Home, the
  desktop, Files, Settings and the quick panel, and compares every pixel with
  `qa\golden\ref` (clock, greeting, glance, Pip and carets masked). `-Approve` takes new
  references, `-NoBoot` re-compares the last capture. Two boots match exactly.
- Text was already right: Onest is rasterised at build time into coverage atlases.

Not done: the pixel checklist over every app (the inspector shows the work; only
Calculator is fixed).

## Phase 3 and 4

Mostly already on redesign/next. Added here: Overview drag-to-Flow (drag a window's
thumbnail onto another Flow; a 4 px threshold keeps a click a click) and Flow thumbnails in
each Flow's accent instead of the v10 wallpaper hues. Not done: the `window_t` split of
state from drawing (window surfaces exist through the window cache instead), and
Overview's window grid (cut line).

## Phase 5: apps and release

- Night light (`gui/nightlight.c`, host-tested): a warm pass over the finished frame,
  inside the damage boxes on a partial frame, after the screenshot capture. Quick panel
  tile, Settings > Display (on, Low/Medium/High, sunset to sunrise 19:00 to 07:00), kept
  in `~/.shell` as `night <on> <strength> <schedule>`.
- Quick panel: six tiles (theme, Focus, Ethernet, Screenshot, Night light, Pip).
- Clock: tabs Clock | Timer | Stopwatch | Alarms. The focus timer turns the Flow's Focus
  on while it runs; alarms ring with Clock closed.
- Calendar (`APP_CALENDAR`, appended to the app ids): month grid from Monday, today and
  event dots, the chosen day's agenda, add and delete. Events are reminders delivered as
  notifications (Focus and Later hold them).
- Clock popover: click the Shelf clock for the month and today's events.
- `apps/cal_model.c` (host-tested) and `apps/clock_tools.c`: the store in `~/.calendar`
  (events and alarms), the timer, stopwatch and the once-a-second shell tick.
- Settings > Updates: the version, and a check of the CareHub repository for a newer
  `careos-system` package (`version_compare`, host-tested). Installing is not offered:
  CareOS runs from its ISO and there is no disk install to replace the kernel on; the page
  says a new version is applied by starting from the new ISO.

## Known, not from this branch

- `test_careui` does not build (`careui.h` is not on the host include path); the same in
  764566c. `qa/next/host-all.sh` runs everything else: 56 pass.

## How to test

- Build: `MSYS_NO_PATHCONV=1 wsl -d Ubuntu -- bash /mnt/d/careos_work/v010/qa/next/build.sh QA_AUTOLOGIN=1 PERF_HUD=1`
- Host tests: `... bash /mnt/d/careos_work/v010/qa/next/v010-host.sh` (the v0.10 modules),
  `qa/next/host-all.sh` (all of them)
- Golden screens: build with `QA_AUTOLOGIN=1` (no PERF_HUD), then `powershell -File qa\golden\golden.ps1`
- VirtualBox: copy the ISO out of the tree (the VM locks it), then
  `qa\next\vbox-drive.ps1 -Iso <copy> -Prefix p -OutDir qa\next\shots -Steps "sleep:55;shot:home;key:esc;sleep:10;shot:desk"`
- QEMU drag: `qa\next\drive.ps1 -Extra "-nic none" -Steps "sleep:4;type:calculator;key:ret;sleep:8;home;move:900,313;sleep:1;down;move:1300,500;shot:mid;move:700,300;up;sleep:2;shot:after"`
  (pass steps as one `;`-separated string; `down`/`up` hold the left button).

## Design 1:1 pass (2026-11-28)

Goal: the GUI looks like the canvas's "CareOS Next" page. Reference renders of every Next frame
come from `D:\careos_work\designref` (`node render.js`, Chromium + the canvas runtime).

- App icons: the canvas's NxIcon tiles baked by Chromium (`tools/nx-bake/`, `gui/nx_icons.c`,
  `gui/nx_icon_data.c`, 20 sizes, QOI). Calendar shows today's weekday and day.
- 20 more NxGlyph glyphs; glyph stroke follows the canvas (2.4 / 2 / 1.7).
- Type: Onest 600 for strong UI text (`font_onest_semibold.c`; 11 px caps labels stay 700);
  Bricolage 700 headings at 24/26/30/34/36 px (`font_bricolage_head.c`, `gfx_str_head`).
- 12-hour clock by default (canvas). Shelf: Overview button, status button, two-line clock,
  "N later" chip; quick panel, calendar popover, toasts and glance redone.
- Home: the 12 canvas apps in canvas order; greeting/Jump back in per canvas. Overview rewritten
  (Flow cards, live window grid, drag to Flow). Login/lock/power/boot spacing per canvas.
- Settings (canvas sidebar order, Network/Storage/Updates pages), Files, Notes, Browser chrome,
  Calendar (week view default + editor), Clock (Focus/Stopwatch/Alarms), Calculator, Photos.
- Golden references re-approved after this pass.

Not verified on screen: lock and login screens (QA auto-login build), light theme, Notes,
Browser new tab, Settings Network/Storage/Updates pages, Calendar event editor.

## Sound pass (2026-11-28)
- Old synthesised cues (startup arpeggio, notify/error tones, Home/Flow/snap/Trash UI cues) and the PC-speaker melodies are gone. CareOS now plays only the user's recordings from `AUDIOS/` (assets/sounds/*.pcm, linked via `SOUND_OBJ` in the Makefile): startup, notify, error, screenshot, volume tick, low battery (no battery driver yet).
- `tools/gen-sounds.sh` (WSL, ffmpeg) loudness-matches them (~-21 LUFS, peaks <= -6 dBFS) with edge fades; `--measure` prints levels.
- Mixer (kernel/audio.c): 150 ms lead, ring zeroed behind the play cursor (late pump = silence, not stale replay), gliding gains, 5 ms fade in/out on start/stop, soft limiter on master, one shared system voice with priorities (no stacking).
- Verified in QEMU TCG by recording the output (`drive.ps1 -Audio x.wav`, or `-Extra "-audiodev wav,... -device AC97,audiodev=snd"`) and comparing with startup.pcm: HDA residual 0.00002, AC97 0.0016, no dropouts or stray audio. Not checked by ear in VirtualBox.

## Sound pass 2 — VirtualBox half-speed audio (2026-11-28)
- User: "the audio sounds really shitty" (VirtualBox VM "CareOS", AC97/STAC9700, Windows host with Hyper-V, so VirtualBox runs in NEM mode).
- What it was NOT: the samples. VirtualBox's own debug dumps (extradata `VBoxInternal2/Audio/Debug/Enabled=true`, `.../PathOut=<dir>`) showed the AC97 DMA stream matching startup.pcm to -63 dB with no clicks, and the .pcm files match the AUDIOS mp3s to -53..-72 dB.
- What it WAS: `VBoxManage debugvm <vm> statistics --pattern /Devices/ichac97/Stream1/offRead`, sampled 10 s apart, showed the card consuming ~24.5k frames/s instead of 48k, and the guest tick (WriteLvi count) running at ~510/s instead of 1000/s. Under NEM, the 1 kHz PIT made the VM's virtual clock run at ~51% of real time, so the host speaker got half the audio it needed (and all guest timing ran at half speed).
- Fix: PIT_HZ 1000 -> 250 (measured 47.4k-48.4k frames/s afterwards). timer_wait() now adds one tick so short hardware delays never come up short. The AC97 LVI is written only when CIV changes (~94 writes/s, was 1000/s). speaker.c used inl/outl on 8-bit ports (a 32-bit write to 0x61 also hit 0x64, the keyboard controller); now inb/outb.
- timer_ms() now has 4 ms resolution. GUI frames (16 ms) are 4 ticks.
- Tools: D:\careos_work\audio\rate.ps1 (DMA rate), stats.ps1, ana2.py (dump vs reference). ISO: D:\careos_work\CareOS-Next-2026-11-28-audiofix.iso (attached to VM "CareOS").
- Not done: hearing it by ear; HDA in VirtualBox not measured.
- Screenshot sound lag (user: "the sound plays like a second or 2 later"): the shutter played only after the BMP encode + save. It now plays right after gfx_snapshot_rect. The mixer has a fast start: when a sound starts, nothing else is mid-play and the ~150 ms queued ahead is silence (g_loud_until), the next pump mixes from 15 ms past the play cursor (KICK_FRAMES). screenshot.pcm lost its 0.15 s near-silent lead-in (gen-sounds.sh, silenceremove like the tick; other .pcm files byte-identical). Measured key-to-sound in VirtualBox (D:\careos_work\audio\lat.ps1 + lat.py, includes VBoxManage overhead): 455-471 ms before, 119-167 ms after. ISO: D:\careos_work\CareOS-Next-2026-11-28-audiofix2.iso.
