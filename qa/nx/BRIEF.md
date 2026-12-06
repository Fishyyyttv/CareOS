# CareOS Next: match the design 1:1 (shared brief for parallel agents)

The user wants the CareOS GUI to look basically 1:1 with the "CareOS Next" page of the design
canvas. Focus is purely visual: UI, UX, layout, spacing, colour, type, icons. Not features
that need new drivers.

## Where things are

- OS tree: `D:\careos_work\v010` (branch release/v0.10, uncommitted work; never commit, never
  `git checkout`/`stash`/`reset`). Freestanding C x86-64 OS. Screen is 1920x1080 in QA.
- Design reference renders (1440x900, rendered by Chromium from the canvas):
  `D:\careos_work\designref\ref\*.png`. View them with the Read tool.
  - NxFrameHome (Home over the desktop, dark), NxFrameLight (light desktop + Files),
    NxFramePanel (quick panel + Browser new tab + Notes, light), NxFrameRest (power menu),
    NxFrameLogin, NxFrameOverview, NxFrameCalendar, NxFrameClock (+Calculator),
    NxFramePhotos, NxFrameNetwork / NxFrameStorage / NxFrameUpdate (Settings),
    NxComponents (component library), NxLanguage (tokens, type, colour), NxMotion, NxIcons.
- Design SOURCE (exact px, colours, fonts, copy): `D:\careos_work\designref\site\NxOS.dc.html`
  (222 KB; it is the whole prototype; grep for your screen, e.g. `start === 'calendar'`,
  the markup sections, the theme token tables near the top of its script). Also
  `NxComponents.dc.html`, `NxLanguage.dc.html`, `NxGlyph.dc.html`, `NxIcon.dc.html`.
  Design px == OS px (no scaling). The design frame is 1440x900; the OS is 1920x1080, so keep
  sizes and spacing in px and let layouts that are centred/anchored stay centred/anchored.
- Current OS screenshots (before this pass, 1920x1080):
  `D:\careos_work\v010\qa\golden\run\golden-{home,desk,files,settings,panel}.png`.
- Progress notes: `docs/design/careos-next/progress.md`, `docs/design/v0.10/progress.md`.

## Already done in this pass (do not redo)

- App icons are now the canvas's NxIcon tiles, baked by Chromium (`tools/nx-bake/`,
  `gui/nx_icons.c`, `gui/nx_icon_data.c`). `ui_app_icon(ui_icon_for_app(app), x, y, size)` draws
  them at any size; Calendar shows today's date.
- 20 more NxGlyph glyphs exist in `ui_glyph_t` (gui/ui.h): NIGHT, OVERVIEW, CALENDAR, CALC,
  TIMER, STOPWATCH, ALARM, UPDATE, DISPLAY, PIN, COPY, SAVE, ZOOM, SHOT, BOLT, EDIT, SYNC,
  SHIELD, FLAG, DOTS. WIRED and CAMERA now use the canvas paths. Glyph stroke width follows
  the canvas rule (2.4 / 2 / 1.7). Use `ui_glyph(UI_GLYPH_x, x, y, size, color)`.

## Rules

- Only edit the files your task owns. If you need a change in a file you do not own (e.g. a
  new token in gui/tokens.h or theme), do NOT edit it: describe the exact change in your
  final report and I will apply it.
- Colours, radii, durations come from `gui/tokens.h` / `theme_t` (g_theme->...). If the design
  needs a value that is missing, report it.
- Hide controls that have no real driver behind them (no fake Wi-Fi etc.), as the design does.
- Do not build the ISO, do not run QEMU, do not run `make` without a target. You MAY
  compile-check your own objects:
  `MSYS_NO_PATHCONV=1 wsl -d Ubuntu -- bash -c "cd /mnt/d/careos_work/v010 && make gui/taskbar.o 2>&1 | grep -E 'error|warning' | head -30"`
  (replace with your .o files).
- Patching C: use the Edit tool (Read the file first). Do not use sed for C string edits;
  node scripts written with the Write tool are fine. Files may be CRLF.
- Git Bash python3 is broken; WSL python3 works.

## Report back

A concise list: what you changed (file:function), what still differs from the design and
why, and any change you need in a file you do not own (exact code).
