# CareStudio, Care v2 and the app store - design

The user opted out of the question round; every choice below is my call.

## Goal
Make Packages an app store. Move the code editor out of the default install and
into the store as **CareStudio** (Xcode-like). Replace the toy Care interpreter
with a real language so people can learn to build CareOS apps in CareStudio.
Later (not now): third-party uploads.

## What exists (checked)
- `kernel/care_lang.c`: single-pass evaluator, no lists, 63-char strings, 4 args,
  32 vars, no `&&`/`||`, one `else`. Used by terminal, rc scripts, appdb launch,
  the editor's Run and docs panel (`care_lang_builtin_*`).
- `apps/app_editor.c`: already an Xcode-ish editor (explorer, tabs, syntax colours,
  Output/Problems, docs panel, Run). It is a compiled-in app (`APP_EDITOR`).
- Packages app (`apps/app_pkgmgr.c`): scans .care files on disk; no catalog.
- carepkg installs to `/apps/<name>`; `/apps`, `/var`, `/system` are in-memory, so
  installs do not survive a reboot. Only `/home` is persisted.
- appdb launches `builtin:<token>` entries; a package may not shadow a builtin id.

## Decisions
1. **Care v2**: tree-walking interpreter over an AST in a pure, host-tested module
   (`kernel/carevm.[ch]`). Ints, strings (heap, any length), lists, maps, bools via
   ints, `nil`; `func` with any number of params and recursion, `for i in range`,
   `for x in list`, `while`, `break`/`continue`, `&& || !`, `%`, indexing `a[i]`,
   `m.key`, string/list/math built-ins. Per-run memory cap and step cap (a script can
   never hang or exhaust the kernel). `care_lang_exec*` and the `sys_*`/`pip_*`
   natives keep working unchanged (existing .cl scripts and rc files are the
   regression suite).
2. **Script apps** (`APP_SCRIPT`): a package whose exec is a `.cl` file runs as a
   window. The script defines `on_start`, `on_draw`, `on_key`, `on_click`, `on_tick`;
   built-ins draw (rect, text, line, circle), read input, store data, open alerts.
   Permissions in the manifest are **enforced** for script apps (`gui` always
   needed; `fs.read`/`fs.write` gate the file built-ins, confined to the app's own
   data dir; `net` is not offered yet).
3. **CareStudio** = the existing editor, renamed, token `studio`, removed from the
   builtin table / taskbar / launcher defaults / boot warmup. It is registered only
   when its store package is installed. Honest limit: the Studio code still ships
   inside the OS image; "install" controls whether it exists for the user. A truly
   separate binary needs the ring-3 app path (future). Run launches script apps as
   windows; a Lessons panel teaches the language through small apps.
4. **Store**: the OS image embeds a catalog of `.care` packages (read-only, seeded
   at boot to `/system/store`). The Packages "Store" page lists them with
   Install / Open. Installed catalog names are saved under `/home/<user>/.store` and
   re-installed at login so an install survives reboots.
5. **Not now**: user uploads, signing, accounts, net permission, native third-party
   binaries.

## Milestones
- M1 Care v2 core, replacing care_lang internals, all existing scripts still run.
- M2 Script apps + permissions.
- M3 CareStudio gating + Lessons + Store page + persistence of installs.
Each milestone ends with host tests green and a headless QEMU/VirtualBox check.

## Anti-goals
Existing apps/boot/perf must not regress (bench within noise); no kernel crash or
hang from a bad script; the editor must still work for anyone who installs it.
