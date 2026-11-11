# CareOS Next: build progress

Design: canvas "CareOS Design", page "CareOS Next" (claude.ai/artifact/PFBAuwUucbFqSAnw4ZidZ1).
Plan: "CareOS Next — Feasibility & Implementation Roadmap" (claude.ai/artifact/YJMY1YE5sNRfGdeG65UVyh).
Branch `redesign/next` in `D:\careos_work\merged`, on top of the 2026-11-08 16-feature merge (baseline commit d6182d1).

## Done (2026-11-10)

Roadmap phase 1, Foundation:

- `gui/tokens.h`: radii, sizes, spacing, durations, Flow accent ids.
- `gui/theme.c`: Dusk and Daylight, the Next colour roles in `theme_t`, five Flow accents plus Auto. Legacy `COL_*` and v10 tokens are mapped onto the Next roles, so apps that are not restyled yet already take the palette.
- Wallpapers Arc, Dunes, Plain (`gui/care_wallpaper.c`), with the accent glow. Settings values 6, 7, 8.
- Glyphs: the NxGlyph set appended to `tools/gen-ui-glyphs.py` (65 glyphs). App icons are flat NxIcon tiles.
- Motion: presets are 90 / 160 / 240 / 320 ms, exits 140 ms, all critically damped. `motion_set_reduced()` exists; no Settings switch yet.
- `gui/spring.c` now carries fractional remainders. The old integrator could stall short of the target with a critically damped preset, which left the Flow slide running forever.
- `gui/ui.c`: the Next kit. No glass; `ui_glass()` draws an opaque popover surface.
- Window chrome (`gui/window_chrome.h`, `gui/wm.c`): 40 px bar, icon and title, one capsule (minimize, arrange, close), accent edge on the focused window, arrange menu, edge snap with a ghost, double-click to fill, drag away from a fill, Tile every window.

Roadmap phase 2, Shell:

- Shelf, Flow menu and Panel in `gui/taskbar.c`. The menu bar, dock, Control Center and notification column are gone from `gui/gui.c`.
- Home in `gui/launcher.c`: search through the Universal Search providers (apps, files, settings, commands, actions) plus Flow actions; greeting, Flow cards, "Jump back in", all apps. The separate search overlay is no longer reachable (its code remains in `gui/usearch_ui.c`).
- Desktop: shortcut tiles, the "<Flow> is empty" message, the glance (`gui/widgets.c`).
- Toasts restyled and moved above the Shelf; power dialog "Done for now?".

Roadmap phase 3, Flow within a session (first two stages):

- `gui/flows.c`: three default Flows, up to six, an accent and a Focus switch each, saved in `~/.flows`.
- Switching a Flow moves the accent and its Focus state and releases Later.
- Later: a notification from another Flow, or one that arrives during Focus, is held and counted on the Shelf.
- Care key: Super tap or Ctrl+Space opens Home. Care+T, W, L, arrows, 1..6.

## Not done yet

- Type: the UI face is still Figtree. The design asks for Onest (needs a TTF and `tools/gen-font.py`).
- Start screens: boot, login, lock, sign up and onboarding still have the v10 layouts (they do take the new colours and kit).
- App restyles (roadmap phase 4): Files, Terminal, Editor, Notes, Browser, Packages, Monitor, Settings and the rest keep their v10 layouts. Settings has no Flows, Keyboard, Accessibility or Pip pages, and still shows the Window glass slider, which now does nothing.
- "Jump back in" lists open windows across Flows. Recent files need the recents log.
- Pip is still the free-roaming desktop pet, not the Shelf nook with the action popover.
- Per-Flow pinned apps are a fixed table in `gui/taskbar.c`, not editable.
- Shelf "accent follows the Flow" has an API (`wm_flow_set_follow`) but no switch in Settings.
- Shortcuts are not remappable; no Keyboard settings page.
- Roadmap phases 5 to 7: Flows that survive a reboot (ext2 indirect blocks, session file), two windows of one app, sound effects and hardware status.

## Checking it

- Host tests: `bash qa/next/host.sh` in WSL.
- Build: `bash qa/next/build.sh` in WSL (`QA_AUTOLOGIN=1` skips the login gate).
- Screenshots: `powershell -File qa\next\drive.ps1 -Prefix x -Steps "sleep:3;shot:home;key:esc;shot:desk"`. Steps are separated by `;`. `home` parks the pointer at 0,0, then `move:x,y` and `click` work.
- Seen working in QEMU at 1920x1080, QA auto-login build: Home, search, launch, capsule and arrange menu, tiling, Flow menu, Flow switch with slide, Daylight, Panel, toast, power dialog.
- Not checked: the real login path, VirtualBox frame rate, Focus and Later with a real held notification, edge-drag snapping with the mouse, the legacy apps beyond a glance at Terminal, Files, Notes and Settings.
