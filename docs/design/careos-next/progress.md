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
- Settings, CareHub, Terminal, Editor, Browser: on the Next layout (sidebar rows, outlined groups, small buttons, 44 px bars, the design's five code colours). Terminal has second windows.
- About, Calculator, Clock, NetMon, Help, Users: remade or rewritten. About and NetMon read live facts; Help lists the shortcuts the shell really handles; Users shows account actions only to an administrator.
- CareFlow and Activity: rewritten on the kit (outlined rule group, chips for what Pip may do, the real audit log; Timeline and Privacy as chips, settings as cards).
- Pip's Home: flat popover for the stats, theme inks, Chat / Dress up as a segmented control, chat bubbles and chips on the card step. The room stays a dark illustration in both themes.
- Theme Studio: on the kit. The Layout tab (dock side, auto-hide, glass strength) is not offered, because the Shelf has none of those; the preview draws a capsule and a full-width Shelf.
- Photos: toolbar, library rows, palette ring and status bar on the kit. Paint needed no change. Maze and 3D: text and accent only.
- Onboarding: flat surfaces, kit switch, and copy that describes Home, the Panel and Flows. Sign-up keeps its two-panel card and the coral Care accent, the same as the login screen.
- `wm_pointer()` lets app content draw hover states; a focused window is redrawn when the pointer moves over it.

## Fifth pass (the open list)

- Shortcuts: the letters for Lock, Tile, Close window and Clipboard history can be changed in Settings, Keyboard (click the row, press a letter; a letter already in use swaps; Reset shortcuts appears when anything differs). Help shows the current letters. Arrows, digits and Alt Tab are fixed.
- Shelf pins are the user's, per Flow: right-click an app on the Shelf to pin it to the Flow in front or unpin it (six at most). A new Flow starts with the default four; removing a Flow shifts the later Flows' pins with them.
- Both live in `~/.shell` (`gui/shellprefs.c`), read at sign-in.
- Files: deleting shows "Moved to Trash" with Undo, which puts the item back where it was, and plays the trash sound.
- Second windows: Calculator, Photos, Paint and Help join Files, Notes and Terminal (Shift-click the Shelf icon, or "Another ... window" in Home). Each further window opens stepped down and right.
- Session: a Files window comes back in its folder, a Photos window with its picture, an editor window with its file. The session line carries the path after a tab; old files still load.
- Sign-up: a 16 px card on the window surface that follows Dusk / Daylight; the dark panel with the accent glow stays.
- Theme Studio's preview draws the glance card instead of the old widget column.

## Not done yet

- Settings, Monitor, Browser, the editor, CareHub, Activity, CareFlow, Theme Studio, Users and Pip's Home are still one window each (they keep per-draw state in file-scope variables).
- The session does not restore Notes' selection, Terminal scrollback, Browser tabs or scroll positions. It has no checksum or previous generation; a damaged file is skipped line by line.
- Only the four letter shortcuts can be changed. Care + key shortcuts need Super held, so they do not work where the host keeps Super.
- Installed (script) apps cannot be pinned. Pinning has no menu: it is a right-click and a toast.
- Guests have no home folder, so nothing of theirs is kept.
- Trash needs a mounted disk: with files held in memory, Delete is permanent and no Undo is offered.
- No battery, Wi-Fi or brightness hardware status (no drivers).
- The Shelf's CareStudio icon opens CareHub until CareStudio is installed; the plain Editor has no entry of its own in Home.

## Checking it

- Host tests: `bash qa/next/host.sh` in WSL.
- Build: `bash qa/next/build.sh` in WSL (`QA_AUTOLOGIN=1` skips the login gate).
- Screenshots: `powershell -File qa\next\drive.ps1 -Prefix x -Steps "sleep:3;shot:home;key:esc;shot:desk"`. Steps are separated by `;`. `home` parks the pointer at 0,0, then `move:x,y` and `click` work.
- Seen working in QEMU at 1920x1080, QA auto-login build: Home, search, launch, capsule and arrange menu, tiling, Flow menu, Flow switch with slide, Daylight, Panel, toast, power dialog.
- Second pass, seen working in QEMU: the login screen on the real path (a wrong password is rejected), the Flows settings page, Onest, Pip's popover running "open files", log out and back in restoring a window in each of two Flows, two Files windows tiled.
- QA auto-login builds sign in as the built-in `user` account and skip onboarding, so they have a home folder.
- Third pass, seen working in QEMU: Files (grid, preview), Monitor overview, Notes, Terminal with `help`, CareHub.
- Fourth pass, seen working in QEMU: Settings, About, Calculator, Clock, NetMon, Help, Users, CareFlow, Activity (off, on, Privacy), Pip's Home, Theme Studio, Photos, Paint, Browser start page; Daylight in Pip's Home, CareFlow, Theme Studio, Browser and Settings (Accessibility page). On the normal build: the login screen, New account, creating an account with a password, the four onboarding steps, and landing on Home.
- Fifth pass, seen working in QEMU: unpinning Browser from the Shelf by right-click, changing Close window to Super G in Settings (and the Reset button appearing), two Calculator windows with separate values, a Files window coming back in Documents after signing out and in, the Theme Studio preview, the sign-up card in Dusk.
- Not checked from the fifth pass: Undo after a delete (QEMU ran without a disk, so nothing reaches the Trash), pinning an app (only unpinning was seen), a changed shortcut actually firing, `~/.shell` surviving a restart, Photos and editor documents coming back, sign-up in Daylight.
- Not checked: the Editor after its restyle (no way to open it from the shell without CareStudio installed), Maze and 3D, signing in to an existing account with its password, Files list view, the forced password change, the lock screen, a real restart with a disk mounted (QEMU ran from memory), interface sounds, Reduce motion, the Keyboard and Accessibility pages, Rename and Remove Flow, VirtualBox frame rate, Focus and Later with a real held notification, edge-drag snapping with the mouse, the legacy apps beyond a glance at Terminal, Files, Notes and Settings.

## Sixth pass (fixes)

- Flicker on the login screen, the power dialog, sign-up and onboarding under VirtualBox: with GMR presents the host copies the backbuffer itself, and `gfx_flip` did not wait for it, so the next repaint could land in a frame the host was still copying. `gfx_flip` now waits (`gpu_sync`) after a GMR blit, and `session_frame_end` holds those screens to about 60 presents a second. Measured in the VirtualBox test VM on the idle login screen: 10 different images in 24 captures before, 2 after (the caret blinking).
- Quitting DOOM from its menu called `exit()`, which the kernel treated as fatal ("Application exited" panic). Quit now closes the window and keeps the game; any other `exit()` from the DOOM task ends only that task. Seen in QEMU: Quit, Y, back at the desktop, reopen resumes.
- Not checked: the power dialog itself in VirtualBox (no pointer input in the headless VM; it shares the fixed present loop), the DOOM fatal-error path.
- The Quit hook is one change in `doomgeneric/doomgeneric/i_system.c` (`DG_Quit`), which this repository does not track (the folder is a submodule entry). Without it, Quit still does not panic: the DOOM task ends and DOOM cannot be reopened until restart.

## Seventh pass (browser)

Measured first with the host renderer (`bash qa/next/web.sh <url>...`, PNGs in `D:\careos_work\webhost\shots`): the engine already lays out Wikipedia, GitHub, MDN, Hacker News, BBC and Google. What made it not behave like a browser was mostly the network side.

- Network: `http_request` / `https_request` (method, extra headers, body). The request is built on the heap; a long path used to overflow a 512-byte stack buffer in `https_get`.
- Cookies: one jar in memory (`apps/browser_fetch.c`). Set-Cookie is read on every hop, Cookie is sent on every request, `document.cookie` reads and writes it. Domain, Path, Secure and HttpOnly are honoured; expiry only deletes.
- `method="post"` forms are sent as POST with Content-Type, Origin and Referer; a 301/302/303 answer is followed with GET. `fetch()` and `XMLHttpRequest` can send a body.
- Resource cache: stylesheets, scripts and images by URL for ten minutes, 24 MB. A page is built twice (without scripts, then with) and used to fetch everything twice.
- The user agent is a current desktop one (the host renderer already used it), so sites send the page the engine is tested against.
- The page being left stays on screen under a progress bar until the next one is ready.
- URLs up to 1023 characters (were 255) in the address bar, history and tabs.
- A link to a file that is not text or a picture is saved to ~/Downloads (4 MB at most); a picture URL is shown on a plain page.
- Inline SVG with no width or height takes its size from the viewBox, not from the 256 px raster.
- Seen in QEMU: httpbin echoing the cookie set through a redirect, a POST form arriving with its fields, Hacker News held while GitHub loaded, GitHub and Wikipedia with images, a 2 KB download, a PNG URL.
- Not done: cookies do not survive a restart; no keep-alive (each request is a new TLS connection); no gzip; no HTTP/2; certificates are still not verified (`net/tls.c` trusts every server); pages that build themselves in script (YouTube, GitHub's commit columns, most sign-in flows behind JavaScript) stay partly empty; no video or audio; downloads over 4 MB are cut off; file uploads.
- Not checked: `#anchor` jumps after the fetch change, a real sign-in on a site, `fetch()` with a body from a page script, the cache evicting at its budget.

## Eighth pass (browser: security, speed, cookies, scripts, sound)

- Certificates are checked (`net/pki.c`): the chain has to reach one of the Mozilla roots in `net/pki_roots.c` (regenerate with `net/gen_roots.py`), every certificate has to be in date, the server's has to name the host (one-label wildcards), and the TLS 1.3 CertificateVerify signature and the server Finished MAC are verified. RSA PKCS#1 v1.5 / PSS and ECDSA P-256 / P-384. A refusal shows "This connection is not private" with "open anyway" (until sign-out); the address bar then shows a warning sign, and HTTPS is never retried as HTTP after a refusal.
- The handshake's secret key comes from a SHA-256 pool (cycle counter, clock, RDRAND where present) instead of a timer-seeded counter; `crypto.getRandomValues` uses the same pool.
- HTTP/1.1 with kept connections (six, 20 s idle) and responses read to their framing, so a page's files share one TLS handshake per host; TCP notices FIN and RST and matches segments by local port. gzip responses are opened up.
- Cookies keep Max-Age / Expires and live in `~/.cookies` (written a couple of seconds after a change, read at sign-in). Sign-out writes them, drops them, the resource cache, open connections and certificate exceptions from memory, and stops playback.
- Scripts: ES modules (static and dynamic import, import maps, top-level await), `<script>` elements added by scripts, custom elements, a real MutationObserver, keydown / keyup, on<event> properties, `instanceof` by node kind, template content, TreeWalker, DOMParser, FormData and more. After the load event the page is given time to settle before its scripted picture is used. Budgets count running time, not download time. TodoMVC's React app builds itself and takes typed items; GitHub's repository page runs its 70 modules without errors.
- Sound: the mixer only ran from `timer_irq`, which the scheduler replaces, so no CareOS sound played after boot (the startup chime included); it now runs from the shared tick (`drivers/timer.c`). `apps/audio_dec.c` decodes WAV, FLAC and MP3 (minimp3, CC0); `apps/media_play.c` is the player. A link to an audio file plays on a "Now playing" page; clicking an `<audio>` plays its best source; `audio.play()` works from a click or key handler only. The status bar has the title, time, pause and stop.
- Tests: `qa/next/pki.sh` (real chains in `tests/host/pki`, refresh with `tests/host/pki_fetch.sh` when they expire), `qa/next/webjs.sh` (fixture in `web/host/fixtures/dyn` plus any URLs), `qa/next/audio.sh` (decodes compared with ffmpeg). `drive.ps1 -Audio <file.wav>` gives the guest an HDA card that records to a file; `qa/next/wavrms.py` prints its loudness per second.
- Seen in QEMU: Wikipedia over checked TLS; a mismatched certificate refused with the warning page and "open anyway" working; an httpbin cookie surviving sign-out and sign-in; TodoMVC (React) and svelte.dev built by script; a FLAC link, a WAV link and the MP3 behind a Wikimedia Commons `<audio>` heard in the recording, with pause, resume and stop; an Ogg link refused and saved.
- Not done: video of any kind (no H.264 / VP9 / AV1 decoder; `<video>` boxes say so); Ogg Vorbis, Opus and AAC audio; no seeking; HTTP/2; certificate revocation (no OCSP / CRL), and TLS 1.2-only servers still fail the handshake; canvas, WebGL, shadow DOM rendering (shadow trees are kept apart and not drawn); pages that need a long-running script loop or WebSockets; downloads over 4 MB (media fetched by the player may be up to 48 MB).
- Not checked: a real sign-in on a site end to end; a cookie surviving a full restart (sign-out and sign-in was seen); YouTube; `audio.play()` from a page script on a real site; certificate dates when the machine clock is wrong (a day of slack is allowed; with no clock set the dates are not checked).

## Ninth pass: video (2026-11-12)

The user asked for video next ("focus on that").

**Added**
- FFmpeg 7.1 decoders vendored in `web/third_party/ffmpeg` (LGPL; H.264, VP8, VP9, Theora, AAC, Opus, Vorbis, MP3; MP4/WebM/Ogg demuxers; swresample). Configured by hand (`careos_gen.js`; running FFmpeg's configure on the host was not allowed). Missing libc pieces in `web/third_party/ffmpeg_shim.c` + `ffmpeg_careos.h`. ISO +3 MB.
- `apps/av_play.c`: streams a file with HTTP Range requests (`browser_fetch_range`, 512 KB pieces, 6 ahead, own "media-fetch" task; servers without ranges: whole file up to 96 MB), demux/decode in the player task, sound to the mixer through swresample, pictures converted to ARGB at the size the GUI draws (bilinear when enlarged) into a 6-slot queue taken by the clock (sound played, or timer). Late pictures dropped; H.264 loop filter then non-reference frames skipped while behind. Seek, pause, mute.
- `apps/media_play.c` routes: video URLs to av_play; Ogg/Opus/Vorbis/AAC/M4A audio (refused before) to av_play after adec refuses.
- Engine: `<source>` choice (MP4/WebM/Ogg, never AV1/HEVC/MPEG-4 Part 2/DASH/HLS; nearest 480 lines, 360 for boxes under 300 px), `web_page_element_rect`, videos by index, autoplay detection, play badge instead of "can't play", hit test also by video box (Wikipedia overlays the player), JS `play()` for video (gesture or muted), `paused`/`currentTime`/`duration` from the player (`media_state` platform callback, new field at the end).
- Browser: video drawn over its box (follows scroll/relayout/scripted rebuild), control bar on hover/pause (play/pause, time, seek bar, sound, full window), full-window mode (Esc leaves, space pauses), muted autoplay, `loop`, links ending .mp4/.webm/.ogv/.mov/.m4v/.mkv open straight into a full-window player without fetching the file as a page. gui.c redraws when a new picture is due.
- Host test: `qa/next/av.sh` runs `apps/av_play.c` + FFmpeg under ASan (memory, ranges, seek, enlarged), `tests/host/test_av.c`.

**Seen in QEMU (TCG, slow):** MDN flower.mp4 (H.264, silent track) plays through; Commons Big Buck Bunny 360p and 240p VP9 + Opus stream with sound in the recording; the Wikipedia article's inline video plays in place (240p chosen), controls, full window and back; pause/resume; seek to 5:13 on a 30 MB stream.

**Bugs found on the way:** `av_malloc` undeclared in av_play.c truncated pointers (host only); a decoder wait for a free picture slot deadlocked against the sound clock (now pictures queue and video packets wait in a queue); `sincos()` shim recursed into itself under -fbuiltin and triple-faulted the kernel.

**Not done / unverified:** YouTube and other MSE/DASH/HLS players (they need Media Source Extensions); AV1, HEVC; DRM; real fullscreen (full window only); picture-in-picture; subtitles; volume slider; canvas drawing of video; VirtualBox or real hardware; speed on real hardware (QEMU TCG drops frames at 360p VP9).

## Tenth pass: pages' own video players (Media Source), full screen, volume, formats (2026-11-12/13)

The user asked for YouTube, Netflix and Twitch, more formats, real full screen and a volume slider (not subtitles). Netflix (and other DRM services) need Google's licensed Widevine module and are out of scope. The user chose to make YouTube's *real* web player run, not a client that impersonates YouTube's apps (that route was blocked as bot-check circumvention).

**Added**
- Media Source Extensions. `web/engine/mse.c` keeps what a page appends to each SourceBuffer, cut into whole segments (MP4 ftyp/moov + moof/mdat, WebM header + Clusters, also when appended in parts) and timed from tfdt/trun and cluster/block timecodes, so `buffered` is real; overlap replaces, `remove()` drops whole segments, a quota evicts behind the play position. The player reads each buffer as a stream (`web_mse_read`): init segment, then the segment for the start time, then the next by time; a new init segment (another quality) starts a new reader.
- Script side (prelude.js): MediaSource, SourceBuffer, SourceBufferList, TimeRanges, MediaError, `URL.createObjectURL` for Blobs and MediaSources, `video.src` / `srcObject` / `setAttribute('src')` with a blob URL; the element's readyState, buffered, seekable, currentTime, duration, paused, ended, seeking, volume, muted, videoWidth/Height, getVideoPlaybackQuality and the events players wait for (loadedmetadata, canplay, playing, waiting, seeking/seeked, timeupdate, progress, ended). `canPlayType` / `isTypeSupported` / `mediaCapabilities` claim H.264, VP8/VP9, HEVC, MPEG-4, AAC, Opus, Vorbis, AC-3 up to 720p30, no HDR, no AV1; `requestMediaKeySystemAccess` refuses (no DRM). Sticky user activation (a click or key once lets later `play()` calls sound).
- Network for scripts: `fetch()` / XMLHttpRequest send and receive binary (ArrayBuffer, Uint8Array, Blob bodies), any method, real status and response headers, AbortController, `Response.body` as one-chunk stream, native UTF-8 TextEncoder/Decoder. Requests run on three "web-net" kernel tasks (`net_start` / `net_poll` platform hooks) and finish from the timer step, so scripts no longer block the desktop on the network.
- Player (`apps/av_play.c`): one or two inputs (a file; or a Media Source's video and audio buffers), seeking a Media Source by restarting its readers, volume, counts of shown/dropped pictures, `ended`. `media_play_mse`, `media_set_paused`, `media_set_volume`.
- Pictures in the page: for videos a page controls itself the engine paints the current picture in the `<video>` box (`video_frame` hook) and only that rectangle is repainted per new picture (`web_page_paint_region`), so the page's own controls draw over it. CareOS's own control bar is kept for `<video controls>` and video links, now with a volume slider and keys F (full screen), M (sound), + / - (volume).
- True full screen: `element.requestFullscreen()` (Fullscreen API, fullscreenchange) and CareOS's full-window button both make the browser window borderless and cover the screen (`wm_set_fullscreen`; the window manager now draws the browser in that mode); Esc leaves. Keys with no field focused now reach the page's body (players' shortcuts).
- Formats: HEVC, MPEG-4 Part 2, AC-3 and E-AC-3 decoders added to the vendored FFmpeg (801 files, 11 MB). FFmpeg's split-radix FFT tables now stop at 32768 points (local change in libavutil/tx_template.c, documented in README.careos.md): 64 MB less zeroed kernel memory.
- Engine fixes found on YouTube: script heap 64 → 160 MB (YouTube holds ~105 MB; running out showed as a bare `null` exception); load/script/event budgets raised (an 8 MB app bundle was being interrupted); `template.innerHTML` now fills `template.content` (Polymer stamped nothing); getter-only properties on the shared node prototype accept assignments (Polymer sets `labels`, `part`, ...); EventTarget.prototype / Window.prototype exist for web-component polyfills; `document.createEvent('CustomEvent').initCustomEvent`; `getComputedStyle` initial values before layout; `<a>.pathname` etc.; ShadyDOM is told to render components into the ordinary tree (`ShadyDOM.force`), since native shadow trees are not drawn.
- Kernel: heap 192 → 448 MB (a VM needs ~1 GB); TCP no longer ends a connection at a FIN that sits past missing data (responses from servers that close after sending were cut at multiples of 64 KB).
- Tools: `qa/next/av.sh` also runs the Media Source path under ASan (a WebM cut into init + clusters, appended in halves while it plays, with a seek); the host renderer (`web/host/webrender.c`) makes background requests, prints Media Source appends, `WEB_EVAL` / `WEB_PRE_EVAL` run script on the page, and prints the script heap; a `-DWEAVE_DEBUG_THROW` host build logs where pages throw (`QJS_ALL_THROWS=1`, `QJS_ERRORS=1`). `drive.ps1 -Accel`, `qa/next/vbox-drive.ps1` (VirtualBox by keyboard; injected keys did not reach CareOS in the headless VM). Build switch `QA_SLOWJS=1` gives scripts 20x the time for QEMU without acceleration.

**Seen**
- Host renderer, YouTube watch page: no script errors; the Polymer app starts by itself (top bar, search box, like count, description box, side list); YouTube's player appends VP9 + Opus WebM segments to the Media Source (0-24 s video, 0-30 s audio buffered). The player then waits on the app's page-manager hand-over (it stays in the loading skeleton), so a click on play did not start it in the host renderer.
- CareOS in QEMU, a test page that works like YouTube's player (fetch WebM pieces, append, play): plays in the page with the page's overlay drawn over the picture, buffers ahead as it plays, sound with Opus, seek to 30 s, `requestFullscreen()` to a borderless full-screen window and Esc back, play from a key press; CareOS's own player with the volume slider and F full screen.
- CareOS in QEMU, YouTube: the scripted page did not finish building within 16 minutes under TCG even with `QA_SLOWJS` (QEMU without acceleration is ~30-50x slower than a PC); not seen at real speed (WHPX stops in a timer wait at the e1000 reset; headless VirtualBox ignored injected keys).

**Not done / unverified:** YouTube playing on CareOS (not seen end to end); Netflix and other DRM sites (out of scope); Twitch (not tried; its player is built on WebAssembly, which the engine does not have); AV1 (needs dav1d); native shadow-DOM painting; canvas; HLS / DASH without a page player; subtitles (not asked). Speed on real hardware is unknown.

## Eleventh pass: YouTube plays, ChatGPT draws, system sounds (2026-11-17)

The user asked for YouTube, ChatGPT and Claude in the browser, native engine only ("Native only, all three"), and replaced the synthesized system sounds with their own recordings.

**Added / fixed**
- Clicks send what a mouse sends: pointerdown, mousedown, pointerup, mouseup, click, each with clientX/Y, pageX/Y, offsetX/Y, buttons, pointerType (`js_dispatch_mouse`, forms.c). MouseEvent / PointerEvent / WheelEvent are a real hierarchy with browser defaults. mousedown/pointerdown/up count as user activation. YouTube's play button listens for these; before, a click on it did nothing.
- `document.elementFromPoint` / `elementsFromPoint` (`W.hitTest`, the click hit test).
- A `<link rel=stylesheet>` a script adds always fires load/error, in its own timer, even if applying the sheet throws or uses up the task's time. YouTube waits for that event (its 560 KB player CSS) before moving the player out of its placeholder; on a slow run it never came and the player stayed 427x240 in `#player-api`.
- Text directly inside a flex or grid container is drawn. Its anonymous wrapper never got `has_inline_kids`, so `<button style="display:flex"><svg/>Continue</button>` showed an empty button (box.c). Visible on ChatGPT, YouTube's sidebar, most Tailwind sites.
- `fetch('data:...')` decodes in the prelude (fetchText returned null for data: URLs).
- Script heap 224 -> 384 MB (ChatGPT holds ~250 MB at its login page; at 224 MB React ran out of memory and drew nothing). Kernel heap 448 -> 768 MB; boots to the login screen in QEMU with 2 GB.
- System sounds: the user's MP3s in `assets/sounds/`, converted by `tools/gen-sounds.sh` to committed 48 kHz stereo PCM, linked in (startup, notification, error notification, screenshot, volume tick; low battery is linked but nothing reads a battery).
- Host tools: `WEB_ACTIONS` step `js:NAME` runs `$WEB_JS_NAME` mid-run; debug builds (`-DWEAVE_DEBUG_THROW`) run `$WEB_BOOT_EVAL` before the page's scripts.

**Seen (host renderer)**
- YouTube watch page: the player is adopted into `ytd-player` at full size (3 of 3 sequential runs, 2 of 2 with the slower debug build); a click on the big play button starts YouTube's own player: Media Source session with 640x360 VP9 0-49 s and Opus 0-60 s buffered, duration 213 s. The host does not decode, so the player then stalls and resets; on CareOS av_play takes the session.
- YouTube search results: titles, channels, view counts, sidebar labels; thumbnails come from script-set image sources after load.
- ChatGPT: the login page draws (Continue with Google / Apple / phone, email field, Continue). Button borders and the Google logo (an SVG gradient) are missing.

**Not done / unverified**
- YouTube playing on CareOS itself (no fast test VM: see tenth pass). Ads: YouTube may play a pre-roll first.
- ChatGPT past the email step (needs the user's account); sending a message (its own bot checks run in its scripts; streamed answers arrive as one chunk because `Response.body` is a single chunk).
- Claude.ai: Cloudflare's "Performing security verification" page. Downloading the challenge page to study it was refused by the tool's safety classifier as bot-check circumvention; not pursued.
- Running three host renders in parallel: only one finished within the timeout.

## Twelfth pass: YouTube plays on CareOS; speed, network and crash fixes (2026-11-17/18)

The user reported ChatGPT "keeps loading every 2 seconds and doesn't let me type" and YouTube still not working, and asked for the VirtualBox VM to be set up (it was; the VM "CareOS" now points at `D:\careos_work\CareOS-Next-2026-11-18.iso`).

**Real-speed test harness (new):** `make QA_AUTOLOGIN=1 QA_WEB=1` with `apps/qa_web_cfg.h` from `qa/next/web-cfg.sh <url> [selector] [text]` (`|` in text = Enter). The build opens the browser at the URL, closes Home, logs page state, media state, HTTP exchanges (`[qa-net]`) and navigations to serial, clicks the selector (again every 8 s while a page video stays paused) and types. `qa/next/vbox-drive.ps1 -Iso ... -Steps "sleep:N;shot:x"` runs it in the VM "CareOS-gpu-test" (now with NAT networking, 4 CPUs). QA_WEB builds also turn on `CAREOS_HEAPCHECK`.

**Fixed (found with it)**
- `Date.now()` read the CMOS RTC on every call: whole seconds, and slow port I/O. Now the RTC once plus `timer_ms()` (`kernel/quickjs_platform.c`). Scripts measured 2x slower than they were; YouTube's scheduler ran on a 1 s clock.
- Kernel heap: first-fit walk over every block, interrupts off, on each kmalloc. Now segregated size-class bins with a bitmap (`kernel/heap.c`, links in the 48-byte header, `include/heap_types.h`). Allocation-heavy script code now runs faster than glibc on the host.
- Quarantine: a freed block waits behind 2048 others before reuse. `CAREOS_HEAPCHECK` fills freed blocks with 0xDB, checks on release and prints `[heap] USE AFTER FREE ... (freed by <rip>)` with the bytes written.
- TCP: advertised 64 KB window even when full (data dropped, 10-40 s retransmit stalls); now the real room, with a window update once reading frees 16 KB. Sends were one segment of any size and `ip_send` copied into a 2048-byte frame without a check (POST bodies and TLS records over 1460 bytes were lost, over ~2 KB overran static memory): now 1460-byte segments and a size check. Receive buffer shift is a memmove, not a byte loop. base.js 270 KB/s -> 6-8 MB/s, YouTube's 9.5 MB app 28 s -> 0.9 s.
- Network lock: held for a whole HTTP exchange, so one slow answer timed out every other request. Socket waits now hand it over (`net_wait_relax`, owner-aware).
- Browser fetch worker freed a page while still loading its images (`browser_fetch_take_update` moves `s_img_page` first): now `s_img_cur` defers the free. This was the YouTube kernel panic after play (found by the heap checker: poison in `web_page_load_images`).
- `pointer-events: none` (inherited) in CSS and the hit test: YouTube's caption layer covered the play button and took the click.
- localStorage / sessionStorage kept per origin by the engine (`W.storeGet/storePut`), not lost at each page load. ChatGPT's lightweight client writes "reloaded once" to sessionStorage before its startup-recovery reload; without it, it reloaded forever (the "loading every 2 seconds").
- `link.sheet` for the document's own stylesheet links (was null; ChatGPT treats that as a failed sheet).
- Focus: `document.activeElement`, focus/blur/focusin/focusout when the engine's text focus moves, and `el.focus()/blur()` move it (`js_focus_changed`, `web_page_focus_el`).
- Script navigations are logged with a short stack (`js: nav reload ... <- ...`); script downloads over 1 s or 512 KB are logged with their speed.

**Seen in VirtualBox (real speed)**
- YouTube watch page: built in ~30 s from boot of the page, player adopted at 1430x804, click on the play button -> `play() allowed`, video plays in the page (0:27 / 3:33 screenshot, position advancing, brief buffering), no panic and no use-after-free reports in a 4-minute run.
- ChatGPT: one startup-recovery reload, then the page stays; clicking the box and typing works (text shows, activeElement is the textarea).

**Not done**
- ChatGPT does not send: its lightweight ("unauth-mweb", "octane") client never finishes starting (no send button appears, Enter inserts a newline); no script errors are logged. Next step: find the browser feature it waits for.
- Claude.ai: Cloudflare check, unchanged.
- Sound of YouTube not checked (the test VM's audio output is off).

## Thirteenth pass: "make the browser actually work" (2026-11-28)

User: "fully focus on the browser ... I want to be able to use YouTube and use ChatGPT ... any other site ... react/vite/nextjs ... all work." (Another agent works on audio; this pass does not touch audio.)

**Test harness (D:\careos_work\cmp, D:\careos_work\gpt)**
- `cmp/ref.js` (Chromium screenshots of `cmp/sites.txt`), `cmp/ours.sh` (webrender), `cmp/sbs.js` (side by side). `cmp/headed.js` / `headed-send.js` / `headed-mods.js`: real headed Chromium reference for ChatGPT (headless gets a Cloudflare check).
- `gpt/fx/css.html` + `gpt/probe.js`: 60 CSS feature rows, green = works (Chromium 60/60; ours 56/60: transforms, inset box-shadow, nth-child(of) left).
- `gpt/run5.sh` (debug webrender on chatgpt.com; env EVF=file of WEB_EVALn / WEB_BOOT_EVAL, ACTS, OUTN, NOBUILD=1), `gpt/patch.js` (CRLF-safe exact-replace patcher used for every edit), `gpt/intl_test.js` (our Intl vs Node: 519/519).
- Host renderer now: cookie jar shared by all curl calls + document.cookie (`/tmp/webrender_jar_<pid>.txt`), browser Accept headers, WEB_NETDUMP=substr (keeps bodies in /tmp/netdump_N), WEB_NETDELAY=substr:ms.

**Fixed / added**
- Requests: navigations send a browser Accept (ChatGPT picks its guest client by it — host curl lacked it, CareOS had it); fetch/XHR send `Accept: */*` unless the script sets one (net/tls.c `hdr_has`, apps/browser_fetch.c). UA is Chrome/142 everywhere (kernel.h CAREOS_HTTP_UA and navigator.userAgent now identical) + navigator.userAgentData, vendor, platform.
- DOM: per-type prototypes (HTMLInputElement.prototype etc.; C keeps `tag_proto[]`, `W.setTagProto`); value/defaultValue/checked/defaultChecked/selected/text/index/label on their own types; form.elements (HTMLFormControlsCollection, namedItem), select.options/selectedIndex; form.submit/requestSubmit/reset (W.submitForm -> forms.c `web_form_submit`, method=dialog); <dialog> show/showModal/close/requestClose/returnValue (+ `weave-modal`, UA styles); Popover API (showPopover/hidePopover/togglePopover, popovertarget) and invoker commands (button command/commandfor); namespaceURI from lexbor (SVG/MathML), createElementNS, SVG tagName case.
- Events: capture/target/bubble phases, eventPhase, composedPath, listener options capture/once/passive/signal, CommandEvent/ToggleEvent/ClipboardEvent/DragEvent/CompositionEvent.
- Intl (en-US, real): NumberFormat (grouping, currency, percent, unit, compact, significant digits, signDisplay, formatToParts), DateTimeFormat (options, dateStyle/timeStyle, timeZone UTC/offsets, formatToParts/Range), RelativeTimeFormat, PluralRules, ListFormat, Collator, DisplayNames; Date/Number toLocale* use them; all callable without new.
- CSS: @layer ordering (rank per declaration, `--x-prop:SEQ/LAYER`), empty custom properties (`--x: ;`), `initial` custom property = guaranteed-invalid, @property initial-value, top-level @container (judged against the viewport), :modal/:popover-open/:open, background/padding/margin/... `inherit`, custom properties referencing other custom properties of the same element (inline --a feeding a class's --b: ChatGPT's whole StyleX layout).
- Web Workers: real, each a realm (JSContext) of its own in the page runtime (`W.workerCreate/workerEval`), module workers, importScripts, blob:/data: workers, realm-correct structured clone, SharedWorker; module loading from data: and blob: URLs.
- fetch: Response/Request from a ReadableStream body, clone() of streamed bodies, FormData keeps files and goes out as multipart/form-data.
- Script budget: 15 s per event (was 2.5 s and killed ChatGPT's reply mid-promise); module download+compile time no longer counts.

**ChatGPT status (host renderer)**: guest page renders close to Chrome (sidebar, composer); typing + Enter runs sentinel prepare/finalize, creates the conversation (/uc/<id>), and the NDJSON reply stream arrives with the answer ("Hi there! Hope you're doing great!" in its DIL payload). The answer is NOT drawn yet: the turn waits for ChatGPT's "Valdi"/DIL renderer, which never creates its worker (conversation-source-dil.worker); the client then times out ("did not finish after the stream ended") and shows "Unable to connect". Not a timing issue (WEB_NETDELAY 3 s changes nothing). Next: find what the Valdi web renderer waits for (search dil.js for where ValdiWebRenderer is initialized).

**Thirteenth pass, part 2 (same day)**
- Paint/layout: CSS transforms (translate/translateX/Y/3d, `translate:`, scale incl. scale(0) = hidden, matrix translation; applied as box offsets after abs layout, so % works), multiple box-shadows with spread and inset (Tailwind rings), nowrap between inline-blocks.
- Scroll containers: every overflow box keeps a scroll offset per element (page_t.scrolls, survives restyles); paint/hit-test/getBoundingClientRect apply it; scrollWidth/Height computed after layout (`scroll_boxes`); JS scrollTop/Left, scrollTo/By, scrollIntoView, client/scroll sizes, `scroll`/`scrollend` events; wheel goes to the innermost scrollable box first (`web_page_wheel`, CareOS `app_browser_wheel` from wm.c), wheel events reach scripts (preventDefault works). window.scrollY/pageYOffset are live and the page gets `scroll` when the browser scrolls.
- :hover / :focus / :focus-visible / :focus-within / :active / :checked now apply (rewritten to engine attributes `weave-hover` etc.; focus kept by the prelude, hover by `web_page_hover`, CareOS `app_browser_hover` ~12/s); mouseover/out/enter/leave/move + pointer* events.
- Next.js App Router pages: up to 3000 scripts (was 160 — the RSC data stream was cut: "Connection closed", React #412). Vercel, Tailwind now render.
- FileList + input.files; TextDecoder stream/fatal/BOM.
- Host renderer actions: `wheel:x,y,dy`, `hover:x,y`. Fixtures: gpt/fx/{scroll,hover,worker,streams,abs,cv,ns}.html.

**Thirteenth pass, part 3: ChatGPT answers (2026-11-28 night)**
- Root cause of the missing reply: the JS timer table held 256 timers and silently dropped new ones when full; ChatGPT's Octane scheduler (MessageChannel/setTimeout yields, a-BbD0NHQE.js) lost callbacks, so its time-slicing gate (a-CzjwsWhV.js) never reopened and every async signal (theme, isMobile -> DIL renderer) waited forever. JS_MAX_TIMERS 256 -> 4096 (logs once if ever full).
- Typing into a field a script focused (autofocus / a click on its wrapper): `focus()` always hands the field to the engine, fireLoad re-applies an early focus, and web_page_key / key_unfocused adopt `document.activeElement` (W.activeEl, js_active_element) when the engine has no text focus.
- Also: getComputedStyle reports background, margins, paddings, borders, overflow, z-index, flex, fonts, transform, insets.
- Seen in VirtualBox (D:\careos_work\gpt-1128d.iso): ChatGPT guest chat sends and shows the answer. Still open: an extra "Unable to connect" recovery box appears under the answer (likely ChatGPT's 10 s finish timer on the slow VM), the address bar does not follow pushState, answers arrive whole (no streaming).
- Debug tooling: host WEB_OVERRIDE / WEB_OVERRIDE2 / WEB_OVERRIDE3=substring=localfile serve patched copies of a site's scripts (gpt/js/*_dbg.js).

**Thirteenth pass, part 4: ChatGPT fast and complete, YouTube images (2026-11-29)**
- Measured with real VirtualBox keystrokes (not the QA driver, whose 3 s probes had hidden the slowness): before, a reply took 60-90 s and the composer vanished after it. Now: page usable ~10 s after opening, reply on screen within 10 s of Enter, follow-ups work, no "Unable to connect" box.
- CSS matching: lexbor's stylesheet apply walked the whole tree once per rule (StyleX: thousands of one-class rules -> ~1 s per restyle, ~1 s per keystroke). `lxb_dom_document_stylesheet_apply` (third_party/lexbor/style/dom/interfaces/document.c, `cx_*`) now indexes the document's ids/classes once per sheet and matches each keyed rule only against its candidates (`lxb_selectors_match_node`); keyless rules still walk. ChatGPT restyle 1030 ms -> 42 ms. Renders pixel-identical on all fixtures + hn/wikipedia.
- Declarative partial updates (ChatGPT streams `<template for="name">` patches applied at `<?marker name=...>` comment markers; the "complete" control comes that way): real `Range` (boundary points, extract/clone/delete/insert/surround, compareBoundaryPoints, toString), CharacterData methods (splitText, insertData...), correct `compareDocumentPosition`, deep clone of `<template>` copies its content (was empty -> DPU applied nothing), `setHTMLUnsafe`/`getHTML`/`moveBefore`, Node/NodeFilter constants (PROCESSING_INSTRUCTION...).
- MessageChannel ports are real `MessagePort`s (structured clone passes them; queued until started) -> ChatGPT's DIL renderer worker no longer fails with DataCloneError / "Too many workers".
- Inline style object is a proper CSSStyleDeclaration: iterable, length/item/[i], priorities, `;` inside url(), custom-property case, `'prop' in style`.
- CSS `env()`: safe-area/keyboard/titlebar insets = 0px, others take their fallback (ChatGPT's fixed composer footer used `bottom: var(--x)` = env(keyboard-inset-height) -> was auto, pushed off screen).
- Images: no `image/avif` in Accept (cannot decode AV1); AVIF from i.ytimg.com is refetched without its sqp query (JPEG). CareOS image task lost wakeups (`browser_fetch_more_images`: woken before it slept -> script-added images never loaded: YouTube icons/thumbnails/poster missing in the VM) -> re-woken when queued and idle.
- YouTube in VM (real-al7.iso): icons, thumbnails, poster render; clicking the player plays the video with YouTube's own controls. While it decodes the GUI starves ("behind: skipping frames") — media pipeline perf, open.
- Module prefetch (engine `pf_*`, web_platform_t `fetch_start`/`wait`): scans static imports and fetches them ahead in the background. Works on the host (`WEB_PREFETCH=1`); OFF in CareOS: with several requests in flight the network stack stalled (shared state across net_wait_relax / kept connections). Turn on once net/tls.c is safe for concurrent requests (ChatGPT: 303 modules, ~7 s of serial fetches in the VM).
- Tools: gpt/tsend.sh (timed host ChatGPT send, EV= eval), gpt/fxrun.sh / bfx.sh (fixtures: range, dpu, style, env, frag, fstream, tw, cm), gpt/ytw.sh / ytp.sh (YouTube host probes), qa/next/vbox-drive.ps1 keys `ctrll`, `kk`; QA_PROBE_MS in apps/qa_web_cfg.h sets the QA probe interval.
