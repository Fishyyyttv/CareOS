# Linux Phase 5: Wayland Bridge Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Linux program that speaks Wayland (`weston-simple-shm`, then `gtk3-demo`) shows as a CareOS window with working mouse, keyboard, resize, menus and clipboard, while the desktop keeps running.

**Architecture:** The compositor is a pure C core (`gui/wl/wl_core.c`: wire format, objects, surfaces, xdg-shell, seat, data device) that knows neither sockets nor windows; it talks through a small table of callbacks. Two backends use it: a host harness on real Linux sockets (`tests/host/wl_host.c`), against which Debian's own GTK programs run in a chroot of the Linux disk's tree, and the CareOS glue (`gui/wl/wl_careos.c`) on in-kernel AF_UNIX sockets and `gui/wm.c` windows. The CareOS side is pumped by the desktop task, so the compositor needs no locks. Linux runs become independent sessions, so a windowed program runs in the background.

**Tech Stack:** Freestanding C kernel, WSL host tests, Debian trixie clients, QEMU/KVM.

**Spec:** docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md, sections 4 (Display) and phase 5.

## Global Constraints

- Server socket: `/run/user/<uid>/wayland-0`; `XDG_RUNTIME_DIR=/run/user/<uid>`, `WAYLAND_DISPLAY=wayland-0`, `GDK_BACKEND=wayland`.
- Each `xdg_toplevel` is a normal CareOS window: frame and title, Shelf entry, focus, move, resize (sends `configure`), close (sends `close`), minimize/maximize, content scale.
- Globals: `wl_compositor`, `wl_subcompositor`, `wl_shm`, `wl_output`, `xdg_wm_base`, `wl_seat`, `wl_data_device_manager`, `zxdg_decoration_manager_v1`, `org_kde_kwin_server_decoration_manager`; plus `wp_viewporter` and `wp_cursor_shape_manager_v1`.
- The keymap comes from CareOS's keyboard layout (US, UK, DE, Dvorak).
- No Linux kernel code; protocol numbers are generated from the MIT-licensed protocol files.
- A client is never trusted: a bad message, size, offset or fd ends that client with `wl_display.error`, never the desktop.
- Native apps, Weave and all existing tests keep working. Big files on D:. Owner's git identity, no trailers.

## Review Focus

1. A client that dies, or is killed, with windows, popups, buffers and descriptors open: its windows close, no frame or heap leak, the desktop stays up. (Task 3)
2. A client that shrinks its memory file after creating a pool, or gives offsets/strides that overflow: refused or drawn blank, never read outside the file. (Task 2, Task 3)
3. A client that stops reading, or floods requests: the desktop stays smooth; the client is dropped once 1 MiB waits for it. (Task 2)
4. The window closes, minimizes, changes Flow, or the user logs out while the program is busy: nothing hangs; log-out ends the user's Linux programs. (Task 3)
5. A key held while focus moves away (Alt+Tab, clicking another window): the program sees it released, no stuck modifier or repeat. (Task 4)

---

### Task 1: Linux programs run in the background

**Files:** Modify `kernel/linux/lx_run.c`, `lx_proc.c`, `lx.h`, `lx_entry.c`, `lx_sys_file.c`, `lx_poll.c`; Create `kernel/linux/lx_timer.c`; Test `tests/linux/bg_test.c`, `tests/linux/memfd_test.c`, `tests/linux/timer_test.c`, selftest rows.

**Interfaces — Produces:**
- `int linux_start(const char *name, int argc, char **argv, const char *const *env_extra, u32 *session)`: 0 or the codes `linux_run` gives; returns at once.
- `bool linux_session_alive(u32 session)`, `void linux_session_kill(u32 session)`, `void linux_kill_all(void)`, `u32 linux_session_of(u32 pid)`.
- `lx_proc_t.session` (inherited by fork/clone); `lx_run_end(u32 session)` touches only that session.
- System calls `memfd_create` (319) with `F_ADD_SEALS`/`F_GET_SEALS`, `timerfd_create/settime/gettime` (283/286/287), `alarm` (37), `setitimer/getitimer` (38/36, ITIMER_REAL).

- [ ] Step 1: Failing guest tests, passing on real Linux first. `memfd_test`: write/ftruncate/mmap shared between fork; `F_SEAL_SHRINK` makes `ftruncate` smaller EPERM; `F_SEAL_WRITE` makes write EPERM; `/proc/self/fd` name not required. `timer_test`: one-shot 50 ms timerfd readable at 40..200 ms, periodic count ≥ 3 after 100 ms at 25 ms, epoll wakes on it, EAGAIN when non-blocking, disarm; `alarm(1)` delivers SIGALRM; `setitimer` periodic fires ≥ 3 times.
- [ ] Step 2: Selftest rows `bg-start` (start `x_sleeper`, then a foreground `linux_run` succeeds while it lives, then kill: gone within 1 s), `bg-two` (two at once, killing one leaves the other). Run `qa/linux/check.sh`; expected: these rows FAIL.
- [ ] Step 3: Implement. A kernel task `linuxd` reaps and ends finished sessions every 20 ms; a background session's console output goes to serial as `[linux-out]`.
- [ ] Step 4: `check.sh` all green, leak line equal. Commit.

### Task 2: The compositor core, against real programs on this PC

**Files:** Create `gui/wl/wl_core.h`, `gui/wl/wl_core.c`, `gui/wl/wl_xdg.c`, `gui/wl/wl_seat.c`, `gui/wl/wl_int.h`, `gui/wl/wl_keymap.c`, `gui/wl/wl_proto.h` (generated by `tools/wlgen.py`), `tests/host/wl_host.c`, `tests/host/test_wl_core.c`, `qa/linux/wlhost.sh`.

**Interfaces — Produces (`wl_core.h`):**
- `typedef struct wl_client wl_client_t; typedef struct wl_top wl_top_t;`
- `struct wl_ops { i64 (*send)(void *io, const u8 *b, u32 n, void **fds, u32 nfds); void (*fd_drop)(void *fd); u64 (*fd_size)(void *fd); bool (*fd_read)(void *fd, u64 off, void *to, u32 n); void *(*fd_text)(const char *s, u32 n); void (*top_new)(wl_top_t *); void (*top_gone)(wl_top_t *); void (*top_changed)(wl_top_t *, u32 what); void (*popup_changed)(void); void (*clip_offer)(...); void (*cursor)(...); u32 (*now)(void); };`
- `wl_client_t *wl_client_new(void *io); void wl_client_input(wl_client_t *, const u8 *, u32 n, void **fds, u32 nfds); bool wl_client_flush(wl_client_t *); void wl_client_free(wl_client_t *);`
- `wl_top_configure(top, w, h, flags)`, `wl_top_close(top)`, `wl_top_draw(top, u32 *px, stride, w, h)`, `wl_popups_draw(...)`, `wl_frame_done(ms)`.
- Seat: `wl_pointer_move/button/wheel/leave`, `wl_key(code, down)`, `wl_mods(...)`, `wl_kbd_focus(top)`.
- `const char *wl_keymap(u32 layout, u32 *len)`.

- [ ] Step 1: `test_wl_core.c` failing cases: registry lists every global with its version; bind to unknown name is an error; a message split at every byte boundary parses the same; bad size, bad object, bad opcode, wrong version, missing fd each end the client with an error event; `create_pool` size > file, buffer offset+stride*height overflow; attach/damage/commit draws exact pixels; buffer released once; frame callback fires once; subsurface order, position, synchronised commit; viewport crop/scale; toplevel first configure before any attach; popup placement with flip/slide/resize at the edges; popup grab dismissed by an outside click; output queue over 1 MiB drops the client; 200 000 fuzzed messages under ASan leave no memory behind.
- [ ] Step 2: Implement the core until `./build/host/test_wl_core` says `ok`.
- [ ] Step 3: `wlhost.sh`: runs the harness and, in a chroot of the linux-root tree, `weston-simple-shm`, `gtk3-demo`, `gtk3-widget-factory` with `WAYLAND_DISPLAY`; scripted pointer and keys; saves PNGs. Expected: non-blank, correct windows; typing appears; a menu opens and picks.
- [ ] Step 4: Commit.

### Task 3: Windows on the CareOS desktop

**Files:** Create `gui/wl/wl_careos.c`, `gui/wl/wl_careos.h`, `apps/app_linux.c`; Modify `gui/gui.h` (`APP_LINUX`), `gui/wm.c`, `gui/gui.c` (pump and overlay), `gui/icon.c`, `gui/taskbar.c`, `gui/notify.c`, `gui/fassoc.c`, `kernel/linux/lx_sock.c` (kernel-side ends), `kernel/linux/lx_run.c`, `tools/linux-root/*` (GTK 3, examples, fonts); Test `tests/linux/wl_test.c`, `qa/linux/wl.sh`.

**Interfaces — Consumes:** Task 1 sessions, Task 2 core. **Produces:** `void wl_pump(void)`, `bool wl_session_connected(u32 session)`, `app_linux_draw/close/...`.

- [ ] Step 1: `wl_test.c`, a raw-protocol client (no libraries) that also passes against `wl_host`: draws a known pattern, checks every event, then modes `die` (exits with everything open), `shrink` (truncates its pool), `flood`. Expected before the glue: connect fails.
- [ ] Step 2: Implement the glue. A terminal `linux <prog>` that connects to the compositor goes on in the background and the prompt returns.
- [ ] Step 3: `qa/linux/wl.sh` boots the desktop, starts simple-shm and gtk3-demo, screenshots, and checks window count, pixels, frame rate and the leak line after closing. Log-out ends programs.
- [ ] Step 4: `check.sh`, host suite and `wl.sh` green. Commit.

### Task 4: Mouse, keyboard, resize, cursor

**Files:** Modify `drivers/keyboard.c` (raw key queue), `include/kernel.h`, `gui/wm.c`, `gui/gui.c`, `gui/mouse.c`, `gui/wl/wl_careos.c`; Test `tests/host/test_keyraw.c`, `qa/linux/wl.sh` scenarios.

**Interfaces — Produces:** `typedef struct { u8 code; bool down, repeat; u16 chars; u32 id; } key_raw_t; bool keyboard_raw_take(key_raw_t *); u32 keyboard_char_id(void);` — a press reaches the program only when the desktop did not use its characters.

- [ ] Step 1: Failing tests: scancode to evdev for every key including E0 ones; a key the desktop took is never seen, nor its release; repeat reports are not sent; focus loss releases all.
- [ ] Step 2: Implement; right and middle buttons, wheel, drag outside the window, resize by edge, maximize, content scale, client cursors.
- [ ] Step 3: `wl.sh`: type into a GTK entry, open a combo box and pick, scroll a list, resize; screenshots compared by eye, events by log. Commit.

### Task 5: Clipboard, launching, wrap-up

**Files:** Modify `gui/wl/wl_careos.c`, `kernel/linux/lx_pipe.c` (kernel-side read/write), `gui/launcher.c`; docs: spec phase 5 line.

- [ ] Step 1: Failing tests in `wl_test`: text copied in CareOS is pasted by the client byte for byte (0, 1, 32768 bytes); text offered by the client lands on the CareOS clipboard; a client that never closes or never reads the pipe blocks nobody.
- [ ] Step 2: Implement with `text/plain;charset=utf-8`, `text/plain`, `UTF8_STRING`.
- [ ] Step 3: Home lists the disk's programs that have a `.desktop` file and starts them.
- [ ] Step 4: All suites, spec line, commit.
