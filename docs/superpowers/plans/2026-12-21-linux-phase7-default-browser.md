# Phase 7: Firefox is the default browser — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: superpowers:executing-plans (native, as phases 2–6).

**Goal:** Opening "the browser", a link or a web page from anywhere in CareOS opens Firefox; CareOS's own browser takes over when Firefox is missing or does not start, or when the user prefers it.

**Architecture:** One module, `gui/webopen.c`, owns the choice. Callers only queue ("open this"); `webopen_tick()` in the desktop's loop starts Firefox, waits for its window, hands over later addresses, falls back. What was typed becomes an address in a pure file, `gui/weburl.c`.

**Spec:** docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md (section 5, phase 7)

**Gate (measured Dec 21, VirtualBox 7.2, 4 GB, 2 processors, PC clock):** window 10.7 s after the start (≤ 15), Wikipedia scrolls at 45–48 pictures a second (≈ 30). Passed: phase 9 is not needed first. Script: `py qa/linux/vbox.py gate`.

## Global Constraints
- Firefox missing or ended without a window: the page opens in CareOS's own browser, the log says why.
- One Firefox: later addresses go to the running one.
- A Settings switch; the choice is per user (`~/.shell`).
- Files shows no Linux tree (already so: the native file system has no /linux).
- CRLF files stay CRLF; no 6-digit hex colours in gui code; GitHub identity, no Claude trailers.

## Review Focus
- Many clicks while Firefox starts → one Firefox, no "already running" box, every address opens.
- Text that starts with "-" or holds quotes, spaces, `&`, `%`, UTF-8 → never an option for Firefox, never cut in half.
- Log-out or a user switch while Firefox starts → nothing opens for the next user.
- Closing Firefox and opening it at once → it comes back, no error box.
- A file name with spaces, `#`, `?` or `%` in Files → that page, not another.

### Task 1: `gui/weburl.c/.h` (pure), test `tests/host/test_weburl.c`
- `bool weburl_from_text(const char *in, char *out, u32 cap)`: http(s) as it is with blanks escaped; a host ("careos.org/x", "10.0.2.2:80", "localhost:3000") as typed; everything else `https://duckduckgo.com/?q=` + escaped. false: empty or too long.
- `bool weburl_from_path(const char *path, char *out, u32 cap)`: `file:///careos` + the path, every byte escaped but `A-Za-z0-9-._~/`.
### Task 2: `gui/webopen.c/.h`, wired into every caller
- `u32 webopen_firefox(void)` (its number, 0: not there), `bool webopen_is_firefox(void)` (there and chosen), `void webopen(const char *text)` ("" = the browser itself), `bool webopen_file(const char *path)`, `void webopen_new_window(void)`, `bool webopen_starting(void)`, `void webopen_tick(void)`.
- Callers: `shell_launch`, `wl_prog_start`, search (history, web), Pip/CareFlow, Care scripts, `fassoc` (.html, .htm).
- Shelf: the browser's pin is Firefox's icon and window, its mark breathes while it starts. Home: one tile, not two. Search keeps "CareOS Browser".
- QA: `browser TEXT`, `openfile PATH`, `native N` in wl_qa.c; scripts br_start, br_many, br_fall, br_logout, br_again, br_file, br_pref.
### Task 3: Settings > Default apps > Web browser (Firefox / CareOS), per user, says so when Firefox is not there.
### Task 4: VirtualBox with real keyboard and mouse events; review; full round.
