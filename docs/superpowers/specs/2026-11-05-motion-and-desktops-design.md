# Motion system and virtual desktops - design (2026-11-05)

Status: approved in chat ("yep sounds good make that"). Design and plan are kept short on purpose; the user asked to start.

## Intent
CareOS should feel like macOS: calm, fluid, "almost physically alive". Nothing appears or disappears; everything moves
from somewhere to somewhere. The user also wants several desktops (Mission Control style): create, switch with a slide,
rename, each with a fresh look, and still go back to desktop 1.

## Goals
- One shared motion engine (springs, interruptible, frame-rate independent) used by windows, menus, dock and desktops.
- Named presets so timing is consistent: QUICK ~150 ms, STANDARD ~250 ms, SPATIAL ~350 ms+. Overshoot only on windows
  and desktop slides, and small (<= ~4 %).
- Windows grow out of their dock icon and settle; close/minimise shrink back into it; reversing mid-flight is smooth.
- Menus/popovers fade and scale in from where they were opened.
- Dock: icons magnify smoothly (springy follow, no snapping), press response, launch bounce.
- Desktops: up to 8, created with "+", slide transition (dock and top bar stay still), overview strip with
  thumbnails, rename by double-click, Ctrl+Left/Right and Ctrl+1..9, each desktop has its own wallpaper palette,
  names/count persist per user.
- If frames run long, the engine shortens animations (never lags the pointer).

## Non-goals / anti-goals
- No new blur and no new soft shadows (the user asked for motion only; existing chrome is untouched).
- No exaggerated bounce, no linear motion, no animation that blocks input.
- Must not slow what works: idle desktop stays idle (no redraw when nothing animates); fps floor unchanged.

## Design
- `gui/motion.[ch]` (pure, host-tested): presets built on `spring_t`; `motion_t` = spring + origin/target helpers;
  `motion_pressure()` governor: given the last frame time, returns a time scale (1.0 normal, up to 3x faster when
  frames are slow). Integer only.
- Window transitions: replace the fixed 160 ms ease-out in `wm_animate_all` with a spring progress `p` per window
  (target 1 = shown, 0 = hidden). Rect = lerp(origin, home, p); p may overshoot 1 slightly on open. Close/minimise use
  the critically damped EXIT preset (no negative sizes). Origin = the app's dock slot when it has one, else a 92 % scale
  about the window centre. Retargeting the spring reverses cleanly.
- Menus: a small `popup_anim` (spring 0..1) per popover; draw scaled about the anchor with alpha.
- Dock: magnification target computed as today, but the drawn magnification is a per-slot spring; click press and
  launch-bounce springs per slot.
- Desktops (`gui/desktops.[ch]`, pure model + UI): model holds count (1..8), names (24 chars), per-desktop palette hue.
  Switching is deferred to the frame loop: render the old scene (wallpaper + widgets + windows, no chrome) into a
  snapshot, switch, render the new scene into a second snapshot, then each frame composite both shifted by a SPATIAL
  spring and draw the dock/top bar over them. Snapshots are allocated per transition and freed after.
- Overview (Mission Control): top strip of desktop thumbnails (live, from the cached scene or a small downscale),
  "+" tile, double-click name to rename (inline text field), click to switch, drag-free. Opened with Ctrl+Up, F3 or
  a top-bar button.
- Persistence: `/home/<user>/.desktops` text file (`count`, `name` lines), loaded at login, saved on change.

## Constraints / existing code
- Software rendering, direct-to-backbuffer, GMR present. Existing: `spring.[ch]` (used by dock hide, launcher),
  `cdl_ease_out` window lerp, 4 hard-coded desktops (`g_current_desktop`, `wm_switch_desktop`, Ctrl+1..4).
- `window_t.desktop` is a u8 (0xFF = sticky). Closing a desktop moves its windows to the previous one.

## Left to the builder / my calls
- Exact spring constants (tuned by host test: settle time and overshoot bounds).
- Wallpaper palette per desktop: hue rotation of the Care wallpaper blobs (my call).
- Max 8 desktops, 24-char names (my call).
