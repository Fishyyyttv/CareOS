# CHANGES: CareUI toolkit, app manifests, app lifecycle

All new logic is freestanding/pure C so it builds in the kernel/apps and in host tests.

## Added
- `careui/careui.{c,h}`, `careui_font.h`, `gen_font.py`: CareUI native widget toolkit. No libc, no heap (all widgets in a caller-owned `cu_ctx`, 128 widget pool). Widgets: label, button (primary/secondary/ghost/danger), text field (password mode), list, checkbox, slider, tabs, menubar + popup menus, scroll view, vbox/hbox, spacer. Dark/light themes matching `gui/theme.c`. Tab/Shift-Tab focus ring, Space/Enter activation, arrow keys, text editing, Esc closes menus. Event loop `cu_run` with backend callbacks. Lifecycle events: `CU_EV_QUIT` (with veto hook `cu_on_quit`), `CU_EV_PAUSE`/`CU_EV_RESUME` (suppresses redraw while paused), `CU_EV_THEME`.
- `apps/appmanifest.{c,h}`: TOML-subset parser for `app.toml` (`[app]` id/name/version/executable/icon/file_types, `[permissions]` bool or dotted keys or `allow=[...]`, `[window]` title/size/min size/resizable/single_instance/background). Validation with line-numbered errors.
- `apps/applife.{c,h}`: lifecycle state machine over an injectable process-ops table: launch (focuses if already running), focus, pause (apps without background permission), background, graceful quit with forced kill after a grace period, crash detection and restart prompt (`al_restart_answer`), exit codes.
- Tests: `tests/host/test_appmanifest.c`, `test_applife.c`, `test_careui.c`.
- `build_host_tests.sh` (ASan/UBSan runner; `-Icareui` added) and Makefile `HOST_TESTS += appmanifest applife careui`.

## Verification
`./build_host_tests.sh appmanifest applife careui` in WSL Ubuntu with `-Wall -Wextra -fsanitize=address,undefined`: all three print OK, no warnings/sanitizer reports. test_careui covers layout bounds, painting, click/keyboard activation, focus ring, disabled/hidden skipping, text field editing and overflow clamping, checkbox, slider clamping, list selection, popup menu, pause/resume/quit veto/theme events, pool exhaustion, tiny surface.

## Not verified
Full kernel `make` cannot run in this copy: it lacks `boot/` (and `web/third_party`), unrelated to these changes. The new modules are not yet wired into the kernel launcher or a sample app (no `app.toml` consumers yet).
# Crash isolation (Ring-3 fault recovery, process cleanup, panic screen)

## What changed
- kernel/crash.c, include/crash.h (new): ring-3 faults map to POSIX signals
  (#DE->SIGFPE, #UD->SIGILL, #GP/#PF/#SS->SIGSEGV, #AC->SIGBUS); the faulting task is
  recorded (signal, vector, CR2, RIP, error code) in the task and a 16-entry crash log,
  and exits with status 128+signal. Only that process dies.
- Ring-0 faults taken while a user task is current (inside its syscall) kill that task
  instead of the machine; NMI/double fault/MCE and idle-context faults still panic.
- Kernel panic screen: kernel_panic() and unhandled exceptions/kernel page faults now call
  crash_panic(): red framebuffer screen + serial dump (message, task, vector, error code,
  CR0/2/3/4, all GPRs, RIP/RSP, page-fault decode, stack words). Re-entrancy guarded.
- Process cleanup: parent_id tracked per task; launcher receives SIGCHLD on child exit
  (task_consume_sigchld); task_kill records SIGKILL; reaping frees address space, kernel
  stack, fds, and runs registered cleanup hooks once (crash_cleanup_register) for windows/IPC.
- gdt_idt.c, memory.c, paging.c, scheduler.c, syscall.c, Makefile (kernel/crash.c; CRASH_TEST=1
  adds test-only syscall 27 that faults in ring 0). scheduler.c line endings normalised to LF.
- Tests: tests/native/{divzero,gpf,stackovf,kwrite,fdleak,kfault0,kfault1}.c,
  tests/native_smoke.c, tests/run_native.py (QEMU timeout raised 90s->420s; TCG is slow).

## Verified
WSL `python3 tests/run_native.py`: host tests plus QEMU suite "ALL PASSED" and
"PERSISTENCE PASSED". Covers SIGSEGV/SIGILL/SIGFPE/#GP/stack overflow/kernel-page write
contained with correct exit codes and crash records, SIGCHLD to parent, no frame/heap leak
after a crash with open fds, ring-0 #GP and #PF in a syscall killing only the task, and
continued normal launches afterwards.
Not verified: the panic screen was not inspected visually (code path only compiled).
# CHANGES: syscall validation, file permissions, capability hooks

Base: CareOS_v9. Details and per-syscall table: docs/SYSCALL_AUDIT.md.

## Built
- include/cred.h, kernel/cred.c (new): per-task credentials (uid/gid/euid/egid/umask),
  capability mask (CAP_DAC_OVERRIDE, CHOWN, FS_HOME, FS_SYSTEM, NET, AUDIO, ADMIN),
  manifest path allow-list (cred_fs_allow), narrow-only cred_set_caps, mode-bit
  vfs_access / vfs_access_path (ancestor x), vfs_chmod/vfs_chown, owner assignment,
  and a serial + 32-entry denial audit trail ("[perm] deny ...").
  Kernel tasks (cr3 == 0) are trusted; ring-3 tasks without creds fail closed as "nobody".
- kernel/syscall.c: creds created in syscall_prepare, freed in syscall_release;
  new syscalls getuid, getgid, access, chmod, chown (SYSCALL_MAX 16);
  64-bit register args that do not fit 32 bits are rejected (-EINVAL) instead of truncated;
  sys_sleep capped at 60 s; invalid syscall numbers audited; open/read/write
  check capabilities, mode bits and manifest paths; legacy root-owned nodes inside the
  caller's home are adopted on first touch. Page-table based user pointer validation
  (already present in v9) is kept.
- kernel/vfs.c, include/kernel.h: fs_node_t gained uid/gid; vfs_mkfile/mkdir/write/read/delete enforce.
- kernel/ext2.c/.h: uid/gid/mode loaded from inode; ext2_set_attrs persists them.
- Makefile: kernel/cred.c added.
- tests/host/test_cred.c + tests/host/stub/kernel.h: host unit test of cred.c.

## Verified
- WSL Ubuntu `make kernel/kernel.elf` links cleanly (needs DOOM1.WAD present).
- Host test passes under ASan/UBSan:
  gcc -fsanitize=address,undefined -Itests/host/stub -Iinclude tests/host/test_cred.c kernel/cred.c
  (owner/group/other bits, DAC override, exec needs x bit, ancestor traverse, narrow-only caps,
  path-boundary allow-list, read-only rules, chown requires CAP_CHOWN, kernel task trusted).
- NOT verified: booting in QEMU / running ring-3 tasks against the new syscalls.

## Notes
- Some lines in syscall.c had line endings normalised (CRLF->LF) so the patch is noisy;
  use `patch -p1 --ignore-whitespace` or diff with --strip-trailing-cr to review.
- Limitations: homefs ownership not persisted (ext2 only); single gid; net/audio caps are hooks
  (no socket/audio syscalls yet).
