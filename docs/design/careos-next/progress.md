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

## Done in the second pass (2026-11-10, later)

- Settings: Flows page (rename, remove, accent, Focus, New Flow), Keyboard page (Care key hint, shortcut list), Accessibility page (Reduce motion, Reduce transparency). Appearance has "Accent follows the Flow"; the Window glass slider is gone. Sound shows the real device and an Interface sounds switch when one exists.
- Shell preferences (reduce motion, interface sounds, Care key hint) are kept with the Flows in `~/.flows`.
- Start screens: the Next boot splash; login and lock in one left-aligned column (`gui/session/boot.c`, `login.c`). The lock screen names the Flow that is waiting.
- Type: Onest 500 / 700 replaces Figtree (`gui/fonts/font_onest*.c`, `qa/next/gen-onest.sh`).
- Pip: a nook in the Shelf with a popover that takes plain commands and routes them through the search providers. No shell commands, no network; Restart and Shut down ask first. The roaming desktop pet is no longer drawn.
- Recent files: `gui/fassoc.c` notes every file opened through its default app; Home lists the newest three in "Jump back in" (`~/.recents`).
- Session: `~/.session` lists each Flow's windows (app, Flow, rectangle, minimized or filled). Saved on Flow switch, lock, log-out, restart, shut-down and 5 s after a change; reopened at sign-in.
- Second windows: Files and Notes can have more than one window ("Another Files window" in Home, or Shift-click the Shelf icon).
- Interface sounds for Home, Flow switch and snap, only when a real audio device is up.
- ext2 already writes through indirect blocks in this tree (the 12 KB limit in the roadmap was fixed by the storage work in the 16-feature merge), so nothing was needed there.

## Third pass: apps (2026-11-11)

- Files: remade on the Next layout. Places sidebar with counts and the storage meter, vector plates (NxGlyph) for folders and files instead of the coloured bitmap-style folders, breadcrumb and filter in the bar, grid and list, preview pane, status bar, hover states. Dot-files are hidden unless the filter starts with a dot.
- Monitor: rewritten. Overview (Processor history bars, Memory meter, open windows with their Flow and an End button), Tasks (the scheduler's table), Hardware (uptime, network, PCI). All real data; per-window memory is not tracked by the kernel, so it is not shown.
- Notes: sidebar, list, search and buttons on the Next kit; the Flow accent replaces its own honey colour.
- Terminal: the Care Dark / Care Light themes now follow Dusk / Daylight and the Flow accent (terminal surface, accent prompt and caret). The classic themes are unchanged.
- Editor, CareHub, Browser, Settings: palettes mapped to the Next roles (window surface, pane, card, hairlines, the design's five code colours). Their layouts are still the v10 ones.
- `wm_pointer()` lets app content draw hover states; a focused window is redrawn when the pointer moves over it.

## Not done yet

- App layouts still on v10 geometry (larger radii and row heights than the design): Terminal's title-bar tabs, Editor, CareHub, Browser, Settings' cards. Not touched at all: Calculator, Clock, About, Help, Users, Paint, Photos, Activity, Theme Studio, CareFlow, Pip's Home, NetMon, the games.
- Sign-up and first-run onboarding still have the v10 layouts.
- Second windows for every other app. Terminal, Browser, Editor and the rest keep state in file-scope variables and are still one window per app.
- The session file restores windows, not what was in them: no open documents, scroll positions or terminal scrollback. It has no checksum or previous generation; a damaged file is skipped line by line.
- Guests have no home folder, so nothing of theirs is kept.
- Shortcuts cannot be remapped. Care + key shortcuts need Super held, so they do not work where the host keeps Super.
- Per-Flow pinned apps are a fixed table in `gui/taskbar.c`.
- Trash with Undo, and its sound. No battery, Wi-Fi or brightness hardware status (no drivers).
- Pip's Home app and the Pip settings still describe the old pet in places.

## Checking it

- Host tests: `bash qa/next/host.sh` in WSL.
- Build: `bash qa/next/build.sh` in WSL (`QA_AUTOLOGIN=1` skips the login gate).
- Screenshots: `powershell -File qa\next\drive.ps1 -Prefix x -Steps "sleep:3;shot:home;key:esc;shot:desk"`. Steps are separated by `;`. `home` parks the pointer at 0,0, then `move:x,y` and `click` work.
- Seen working in QEMU at 1920x1080, QA auto-login build: Home, search, launch, capsule and arrange menu, tiling, Flow menu, Flow switch with slide, Daylight, Panel, toast, power dialog.
- Second pass, seen working in QEMU: the login screen on the real path (a wrong password is rejected), the Flows settings page, Onest, Pip's popover running "open files", log out and back in restoring a window in each of two Flows, two Files windows tiled.
- QA auto-login builds sign in as the built-in `user` account and skip onboarding, so they have a home folder.
- Third pass, seen working in QEMU: Files (grid, preview), Monitor overview, Notes, Terminal with `help`, CareHub.
- Not checked: a successful sign-in with a password, Editor and Browser after the palette change, Daylight in the remade apps, Files list view, the forced password change, the lock screen, a real restart with a disk mounted (QEMU ran from memory), interface sounds, Reduce motion, the Keyboard and Accessibility pages, Rename and Remove Flow, VirtualBox frame rate, Focus and Later with a real held notification, edge-drag snapping with the mouse, the legacy apps beyond a glance at Terminal, Files, Notes and Settings.
