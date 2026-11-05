# CareStudio, Care v2 and the app store - results (2026-11-04)

Design: `../specs/2026-11-04-carestudio-app-store-design.md`.

## What shipped
- **Care v2** (`kernel/carevm.[ch]`, pure, 20+ host assertions under ASan/UBSan): lists, maps, strings of any length,
  functions with up to 16 params and recursion, `for in`, `break/continue`, `&& || !`, `%`, indexing, `m.key`, ~35
  built-ins. Bounded: 5M steps for a run, 300k per app callback, 2 MB per call, 24 MB live, nesting 64, call depth 64,
  expression depth 1200. The three seeded sample scripts produce the same output as before. `care_lang_exec*`,
  the terminal, rc scripts and appdb launch run on it; boot logs `[care] language self-test ok`.
- **Script apps** (`apps/app_script.c`, `APP_SCRIPT`): a package whose exec is a `.cl` opens a window and gets
  `on_start/on_draw/on_tick/on_key/on_click/on_drag/on_rclick`, drawing, `save/load/files` confined to
  `~/.apps/<id>/`, and a friendly in-window error panel when the script fails. Permissions `gui`, `fs.read`,
  `fs.write` are enforced; `sys_*` natives are not offered to apps.
- **Store**: `store/*.care` is embedded in the image, unpacked to `/system/store` at boot and shown by Packages
  ("App store" hero, Get buttons). Installs are remembered in `~/.store` and restored at login
  (`[store] restored N installed packages`, verified across a reboot).
- **CareStudio**: the old editor, renamed, removed from the default install (appdb table, dock, launcher) and shipped as
  package `carestudio` (`exec=builtin:studio`, accepted only from `/system/store`). Opens on lesson 1 with the lessons
  folder in the Explorer; Run opens app-style scripts as windows and prints console scripts to Output; docs panel
  lists the app natives. Ten lessons, five sample apps (Snake, Stopwatch, Tip Calculator, Bounce, Counter).
- carepkg now creates package subfolders (`FILE lessons/01-hello.cl`) and refuses `..`/absolute paths.

## Verified
Host tests 38/38 (new: carevm, store_list, store_catalog which runs all 15 catalog scripts for 200 simulated frames
with keys and clicks and checks each script's file calls against its manifest permissions). VirtualBox 7.2
(vmsvga): script app window, error panel, Packages catalog, CareStudio with lessons, Ctrl+E Run for an app lesson
(window opens) and a console lesson (Output), install memory across a reboot, normal ISO reaches the login gate.

## Review fixes
Live-memory cap across calls and an expression-depth cap (a 60k-term `1+1+...` would overflow the kernel stack),
both written test-first. Found and fixed a pre-existing build hazard: `gui/session/login.o`, `pip.o`, `pip_desktop.o`
read QA flags but were not rebuilt when flags changed, so a plain build after a QA build kept auto-login.

## Honest limits / deferred
- CareStudio's code is still part of the OS image; installing it controls whether it exists for the user. A truly
  separate app needs the ring-3 binary path.
- Guests have no home folder, so their installs last until reboot. Switching users in one boot keeps the previous
  user's installed apps visible until reboot (the registry is global).
- Only script apps have enforced permissions; native packages' `permissions` is still metadata. No `net`, uploads,
  signing, accounts or review yet.
- Script apps: whole numbers only; no hover/wheel/text-input widgets/images/multiple windows.
- Not tried with a real mouse and keyboard: `on_click/on_drag` and `quit()` in a live session (host-simulated only).
- Docs panel is not scrollable: at small window sizes the lower cards are cut off.
- QA-only build hooks added: `QA_SCRIPTAPP=1`, `QA_STORE=1|2|3`, `QA_LESSON=n`; `tools/qa/vbshot.ps1` boots an ISO in the test VM and screenshots it.
