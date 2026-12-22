# Linux layer, phase 6: Firefox — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: superpowers:executing-plans (native: one session, one fresh review at the end).

**Goal:** Firefox ESR runs as a CareOS window, browses the real web, takes typing, scrolling, tabs and downloads, and keeps its profile across a restart.

**Architecture:** The kernel gets the calls Firefox was found to need (found by running it early). The Linux disk becomes writable through a small ext2 writer under the existing page cache; `/home` moves from memory onto it. `~/Downloads` is a bridge to CareOS's own Downloads.

**Tech Stack:** C kernel, Debian trixie `firefox-esr`, QEMU/KVM harness in `qa/linux`.

**Spec:** `docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md` (phase 6, sections 2, 3, 5).

## Global Constraints

- "Native CareOS VFS is untouched in this project."
- "larger downloads are written to the Linux disk instead (`Downloads/large/`) and a CareOS notification says where."
- "One Firefox instance; later URLs are passed to it."
- "Every phase must keep native apps, Weave and the existing QA scenarios working."
- Firefox does not become the default browser here (phase 7, own gate).
- Nothing in this phase helps a page tell itself from a bot check: no such workarounds.
- Big files on D:.

## Review Focus

- The machine loses power while Firefox writes: the disk mounts again and nothing outside the files being written is lost.
- The Linux disk fills up: programs hear "no space", nothing else breaks, deleting gives the space back.
- A download with a name CareOS already has, larger than 16 MB, or stopped half way.
- Memory runs out with several tabs: Firefox or a tab dies, not the desktop.
- Two CareOS users: neither reads the other's profile.

---

### Task 1: What Firefox asked for (done while trying it)

**Files:** `kernel/linux/lx_futex.c`, `lx_lock.c` (new), `lx_entry.c`, `lx_sys_mem.c`, `lx_vm.c`, `lx_mm.c`, `lx_sys_file.c`, `lx_fs_tmp.c`, `lx_sys_proc.c`, `kernel/scheduler.c`, `gui/wl/wl_xdg.c`, `wl_careos.c`; tests `tests/linux/shared_test.c`, `lock_test.c`, `tests/host/test_wl_core.c`.

- [x] Wake-ups between processes through shared memory; shared memory without a file stays shared after fork
- [x] File locks (process ranges, open-file ranges, flock)
- [x] GS base per thread; 32-bit arguments cleaned at the entrance; `madvise` gives memory back; address space alone costs nothing; `mremap` moves
- [x] A window whose first picture is a 1×1 placeholder
- [x] `qa/linux/wl.sh firefox ffwiki`: about:support and a Wikipedia article draw

### Task 2: A writable Linux disk

**Files:** `kernel/fs/ext2v.c` (reader, stays pure), new `kernel/fs/ext2w.c` (writer, pure over the block interface), `kernel/fs/pcache.c`, `kernel/fs/lxdisk.c`, `kernel/linux/lx_fs_disk.c`; test new `tests/host/test_ext2w.c`, new `tests/linux/disk_write_test.c`.

**Interfaces (ext2w.h):** `ext2w_mount(v)` (checks the clean flag; after an unclean stop rebuilds the bitmaps and counts from the inodes), `ext2w_alloc_inode`, `ext2w_free_inode`, `ext2w_write(v, in, off, buf, n)`, `ext2w_truncate(v, in, size)`, `ext2w_put_inode(v, in)`, `ext2w_dir_add(v, dir, name, ino, type)`, `ext2w_dir_del(v, dir, name)`, `ext2w_sync(v)`, `ext2w_unmount(v)`; 0 or -errno.

Order on disk: contents, then the inode, then the name; removal the other way round. So a power cut leaves lost space at worst, and the check at the next start takes it back.

- [ ] Host test: random create/write/truncate/rename/link/delete against a model, `e2fsck -fn` clean after a sync; disk full; double and triple indirect
- [ ] Host test: the block log cut at every point: after `ext2w_mount`, `e2fsck -fn` is clean and synced files are whole
- [ ] Dirty pages in the page cache, written by a task of their own (within 5 s), by `fsync`, and at shutdown; clean pages and unused nodes are given back when memory is short
- [ ] `MAP_SHARED` writes reach the file (SQLite's WAL index)
- [ ] Guest test: all of the above from programs, and a second start sees it

### Task 3: A home that stays

**Files:** `kernel/linux/lx_fs_synth.c` (mounts), `lx_run.c`, new `kernel/linux/lx_fs_dl.c`; test `qa/linux/desk/ffkeep.txt`, `tests/linux/downloads_test.c`.

- [ ] `/home/<user>` on the Linux disk, mode 0700, owned by the user; `/tmp`, `/run`, `/dev/shm` stay in memory
- [ ] `~/Downloads`: files written there show in CareOS's Downloads once complete; over 16 MB, or no room there: `Downloads/large/` on the Linux disk and a notification
- [ ] Clean unmount at shutdown and restart
- [ ] Two starts of the machine: history and a bookmark from the first are there in the second

### Task 4: Everyday browsing

**Files:** `gui/wl/wl_careos.c`, launcher, `tools/linux-root/*`; tests `qa/linux/desk/ff*.txt`.

- [ ] Colour emoji and Chinese/Japanese/Korean fonts in the image
- [ ] Clicking Firefox while it runs opens a window in it, and a URL goes to it
- [ ] Typing in the address bar, a link, back, a new tab, scrolling, a menu
- [ ] YouTube, GitHub, a Next.js and a Vite site
- [ ] Frame rate while scrolling Wikipedia, start time, memory: measured and written down
- [ ] A microsecond clock (animations now see 4 ms steps)

### Task 5: Review, one fix pass, all suites, spec "Done" line, memory note
