# CareOS syscall audit and permission model

Interface: `INT 0x80`, number in RAX, args RBX, RCX, RDX, RSI, RDI, result in RAX
(negative = -errno). Implementation: `kernel/syscall.c`; credentials and access
checks: `kernel/cred.c`, `include/cred.h`.

## Common checks (all syscalls)

| Check | Where | Notes |
|---|---|---|
| Syscall number range / NULL slot | `syscall_handler` | -EINVAL, logged to audit trail |
| 64-bit register holds a 32-bit parameter | `FIT32()` in each wrapper | Added: previously `(u32)` silently truncated (0x1_0000_0001 became 1). Now -EINVAL |
| User pointer validity | `user_range_ok` -> `paging_user_range_ok` | Walks the caller's live page tables; requires User (and RW when kernel writes) at every level; rejects wrap-around (`virt+len<virt`); kernel identity map is not user-accessible, so kernel addresses fail by construction |
| User string copy | `copy_str_from_user` | Page-at-a-time validation before each byte; bounded by buffer; -EFAULT/-EINVAL |
| Kernel-task caller | `user_range_ok` returns false when CR3==0 | |
| Credentials | `cred_of_current()` | NULL = trusted kernel task; ring-3 task without credentials = "nobody", caps 0 (fails closed) |

## Per-syscall table

| # | Name | Args | Validation / permission checks |
|---|---|---|---|
| 1 | exit | status | none needed; status truncated to i32 |
| 2 | read | fd, buf, count | fd < FD_MAX and open; fd/count fit 32 bits; buf != NULL; buf range validated **writable** (also for STDIN); file fds: opened-for-read flag, node still a file, **R mode-bit re-check at use time** (catches chmod after open); length clamped to remaining file size, offset checked against size |
| 3 | write | fd, buf, count | fd/count fit 32 bits; buf validated readable (also STDOUT/STDERR); stdout capture bounded by `output_cap`, -ENOSPC when full; file fds: opened-for-write flag, **W mode-bit re-check**, size capped at `FS_FILE_MAX_BYTES`, reserve checked before copy. Note: writes always append (offset ignored) |
| 4 | open | path, flags, mode | path copied via `copy_str_from_user` (<=255 bytes); process must be "prepared" with a home; absolute paths only; flags in {0,1,3}; **capability**: CAP_FS_HOME or CAP_FS_SYSTEM required; own-home vs `/System` read-only policy (existing); **manifest allow-list** (`cred_fs_path_ok`); **mode bits** on target (R or W) and search (x) on every ancestor dir; O_CREAT additionally requires write+search on the parent, parent inside home, rejects `.`/`..`; new file owned by caller, mode = (mode or 0666) & ~umask (default umask 022); legacy root-owned nodes inside the caller's own home are adopted by the caller on first touch; FD table exhaustion -EMFILE |
| 5 | close | fd | range + open check; fds 0-2 are no-ops |
| 6 | sleep | ms | fits 32 bits; **clamped to 60 s** (was unbounded) |
| 7 | getpid | - | none |
| 8 | brk | addr | returns -ENOSYS (no fake heap) |
| 9 | gettime | - | none |
| 10 | yield | - | none |
| 11 | abi_version | - | returns packed (major<<16)|minor |
| 12 | abi_features | mask | returns supported features (mask & supported) |
| 13 | gethome | buf, size | copy_to_user of the process home path; -EINVAL if size too small |
| 14 | getuid | - | returns real uid |
| 15 | getgid | - | returns real gid |
| 16 | access | path, mode | mode <= 7; path copied/validated; only own home and `/System` are probeable (other homes -> EACCES, no existence leak); write probe only in own home; manifest allow-list; mode-bit check |
| 17 | chmod | path, mode | mode <= 0777; target must be inside caller's home; manifest allow-list (write); caller must own the node or hold CAP_DAC_OVERRIDE; persisted to ext2 inode |
| 18 | chown | path, uid, gid | uid/gid <= 0xFFFF (ext2 16-bit); requires CAP_CHOWN (admin accounts only); persisted to ext2 |
| 19 | log | level, msg | message copied byte-wise through copy_from_user; level clamped by klog |
| 20 | dmesg | buf, cap, max_level | copy_to_user of formatted log text |
| 21 | ipc | op, a..d | multiplexed pipes/sockets/queues/shm/bus/signals/spawn (kernel/ipc.c) |
| 22-26 | audio open/write/close/volume/ctl | see include/audio_mixer.h | open requires CAP_AUDIO; write buffer validated readable |
| 27 | crash_test | a | CRASH_TEST builds only: ring-0 fault inside a syscall |
| 32-38 | notify/dialog/screenshot/mixer | see sdk/include/care_ui_abi.h | dispatched to syscall_ext() (kernel/syscall_ui.c) |

## Credential model (`cred_t`)

* `uid/gid/euid/egid`, `umask`, `caps` bitmask, optional filesystem allow-list.
* Created in `syscall_prepare()` (called by `native_run` right after
  `elf_load_user`) from the logged-in account; released in `syscall_release()`.
* Admin accounts (`user_is_admin`) get `CAP_ALL`; others `CAP_DEFAULT_USER`
  (FS_HOME | FS_SYSTEM | NET | AUDIO).
* Capabilities: `CAP_DAC_OVERRIDE`, `CAP_CHOWN`, `CAP_FS_HOME`, `CAP_FS_SYSTEM`,
  `CAP_NET`, `CAP_AUDIO`, `CAP_ADMIN`.

### Manifest hooks (for later use by the app loader)

```c
cred_set_caps(tid, CAP_FS_HOME | CAP_AUDIO);   // narrow only: caps &= mask
cred_fs_allow(tid, "/home/alice/Pictures", false); // turns on allow-list; read-only rule
cred_fs_allow(tid, "/home/alice/App", true);       // read-write rule (max 4 rules)
cred_current_has_cap(CAP_NET);                    // call from net/audio entry points
```
Call these between `elf_load_user()` and the first scheduling of the task
(i.e. next to `syscall_prepare` in `native_run`). Network and audio are not
reachable from the syscalls listed above; when socket/audio syscalls are added they
must start with `if (!cred_current_has_cap(CAP_NET)) return -EACCES;`.

## VFS / ext2 enforcement

* `fs_node_t` gained `uid`, `gid`; `permissions` holds the 9 rwx bits.
* ext2 nodes load uid/gid/mode from the inode (`i_uid`, `i_gid`, `i_mode & 0777`);
  `ext2_set_attrs()` writes them back. New nodes get the creator as owner.
* `vfs_access()`: owner / group / other class selection, root-style override via
  `CAP_DAC_OVERRIDE` (exec still needs some x bit). `vfs_access_path()` also
  demands x on all ancestors.
* `vfs_enforce()` is called inside `vfs_mkfile`, `vfs_mkdir`, `vfs_write`,
  `vfs_read`, `vfs_delete`. It is a no-op for kernel tasks (GUI, shell,
  drivers), so existing desktop code is unaffected; ring-3 tasks are always
  checked even if a new syscall forgets to.
* Limitation: the in-memory `/home` homefs image does not persist owner/mode
  (only ext2 does); after reboot those nodes are root-owned and are adopted by
  the home owner on first access. Group membership is single-gid (no
  supplementary groups).

## Audit trail
`cred_audit_deny(syscall, reason)` logs `[perm] deny <syscall>: <reason>` to the
serial port and keeps a 32-entry ring (`cred_audit_count()`).

## Known gaps / findings
* `sys_write` to a file always appends; `offset` is tracked but there is no
  lseek, so read-modify-write is impossible (functional gap, not security).
* `sys_open` with O_CREAT leaves an empty file behind if `fd_alloc` then fails
  (-EMFILE). Minor.
* `process_io`/cred tables are indexed by scheduler slot; a user task not
  started via `native_run` has no credentials and runs as "nobody" (cannot open
  anything), which is intentional.
* Kernel-mode code paths (shell, GUI apps, browser) bypass these checks by
  design; they enforce their own account rules (`account_rules.c`).
* No supplementary groups, no setuid, no sticky bit, no directory-listing
  syscall to filter by permission.
