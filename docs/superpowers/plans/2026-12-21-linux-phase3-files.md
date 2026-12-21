# Linux phase 3: disk-backed files and the /linux guest root — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Linux programs see a real Debian root (`/linux` disk) through a new disk-backed file layer with a page cache, synthesized /proc /dev /sys /etc and in-memory /tmp, and Debian's `python3 -c "print('hi')"` runs from the CareOS terminal.

**Architecture:** A second ext2 disk (label `CareOS-Linux`, 4 KiB blocks) built on the host from pinned Debian trixie packages. In the kernel: an instance-based ext2 reader (`kernel/fs/ext2v.c`, host-tested), a page cache (`kernel/fs/pcache.c`) whose frames are mapped straight into Linux processes, and a guest VFS (`kernel/linux/lx_vfs.c`) of refcounted nodes, a mount table keyed by canonical path, and a component-by-component path walk with symlinks. Filesystems: the disk (read-only this phase), tmpfs, devfs, procfs, sysfs, synthesized /etc files, and `/careos` (the native CareOS VFS, read-only) so phase 1–2 test programs keep running.

**Tech Stack:** freestanding C kernel (WSL `make`), Python 3 + dpkg-deb + mke2fs on the host, QEMU/KVM selftest.

**Spec:** `docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md` (sections 2 "Files read from disk on demand", 3, Phases → 3).

## Global Constraints

- Commits: `git -c user.name=xF1shy -c user.email=fishyfishyflops@gmail.com commit`, no Claude trailers.
- Downloads and the built image live on D: (`D:\careos_work\linux-root\`), never C:. Plain `make` stays fast and offline; the root is built only by `make linux-root`.
- Debian packages from official Debian (stable = trixie, amd64), versions pinned in `tools/linux-root/packages.lock` (name, version, sha256); copyright files kept under `/usr/share/doc`. No maintainer scripts run.
- The image: ext2, 4 KiB blocks, volume label `CareOS-Linux`, ~1.5 GiB (sparse).
- Native CareOS VFS, `careos.img`, the CareOS ABI and native apps unchanged in behaviour. The native ext2 mount must never pick the Linux disk.
- No Linux kernel code copied in.
- Every phase-1/2 selftest line in `qa/linux/expect.txt` keeps passing; leak line stays flat.
- Selftest: `MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu -u root -- bash /mnt/d/careos_work/linux/qa/linux/check.sh`; host tests: `wsl -d Ubuntu --cd /mnt/d/careos_work/linux -- bash qa/linux/hosttests.sh` (pre-existing failures test_ui_glyph and careui only).

## Rulings made while planning (each also goes to the ledger)

- P1. **The Linux disk is mounted read-only in phase 3.** Writable places are tmpfs (`/tmp`, `/run`, `/dev/shm`, `/home/<user>`). ext2 write support (and the disk-backed home the spec places at `/linux/home/<user>`) comes before the Firefox phase, which is the first thing that needs it. Cost if wrong: nothing a program writes survives a reboot until then.
- P2. **One guest namespace for every Linux process** (the spec's "per-process root" realised as one root for all guests; no chroot syscall). Cost: none until a guest needs chroot.
- P3. **No page-cache or inode-cache eviction in phase 3.** Disk inodes, once looked up, stay cached; cached pages stay. Cost: memory grows with what guests read; Firefox (≈300 MB of libraries) needs eviction, added in the Firefox-prep work.
- P4. **The CareOS VFS appears to guests at `/careos` (read-only).** Phase-1/2 test programs run from `/careos/System/linux/<name>`; dynamic ones use the disk's own `ld-linux` and libc (the WSL libs in `/System/linux/lib` stop being staged; `LD_LIBRARY_PATH` goes). Without the Linux disk, static programs still run and dynamic ones fail with "its dynamic loader is missing". Cost: dynamic selftests need the disk attached (QA always attaches it).
- P5. **The Linux disk's own ext2 code is new (`ext2v`), not the native driver made multi-volume.** The native driver is 1300 lines of global state with a journal tied to `careos.img`; refactoring it risks user data. Cost: two ext2 readers to keep correct.
- P6. Paths in the guest layer are up to `LX_PATH_MAX` 1024 bytes (Linux allows 4096). Cost: ENAMETOOLONG on deeper paths.

## Review Focus

1. Path walk edge cases: trailing slash on a file (ENOTDIR), `..` after a symlinked directory (physical, not lexical), absolute symlinks resolving inside the guest root, symlink loops (ELOOP after 40), `..` at `/` and across mount points, empty path, AT_SYMLINK_NOFOLLOW on the last component. → `vfs_test` (Task 4).
2. Two threads/processes faulting the same uncached file page at once, and a fault that sleeps on disk I/O while a sibling unmaps the region. → `mmap_file_test` (Task 5).
3. 64-bit sizes and offsets, sparse files (holes read as zeroes), files ≥ 4 GiB, slow vs fast symlinks, htree (dir_index) directories with thousands of entries. → `vfs_test` fixtures (Tasks 1, 4) and ext2v host tests (Task 2).
4. The native CareOS disk is never touched by the new layer, and the native ext2 mount never selects the Linux disk even when it enumerates first (AHCI/VirtualBox). → Task 3 test with the Linux disk on the first port.
5. Memory: a large file read or mapped twice is cached once; the leak loop stays flat with the new layer (nodes, fds, regions holding file references). → leak loop gains `vfs_test` + `mmap_file_test` (Tasks 4, 5).

---

### Task 1: Debian root builder and the second disk in QA

**Files:**
- Create: `tools/linux-root/build.sh`, `tools/linux-root/resolve.py`, `tools/linux-root/packages.txt`, `tools/linux-root/packages.lock`, `tools/linux-root/overlay/` (files copied over the tree), `qa/linux/check-root.sh`
- Modify: `Makefile` (target `linux-root`), `qa/linux/run.sh` (attach the disk as virtio), `.gitignore`

**Interfaces:**
- Produces: `D:\careos_work\linux-root\careos-linux.img`; `make linux-root` (re)builds it; `run.sh` attaches it with `-drive file=…,format=raw,if=virtio` when present (copied to `/root/cs/careos-linux.img` when newer).
- Test fixtures in the image under `/opt/careos-test/`: `big` (sparse, 5 GiB, bytes `"FAR"` at offset 4 GiB + 4096), `hello.txt` ("hello from the linux disk\n"), `chain1 → chain2 → hello.txt` (relative symlinks), `abs → /opt/careos-test/hello.txt`, `loop1 ↔ loop2`, `longlink` (a slow symlink, target > 60 bytes), `dirlink → /usr/share`, `many/` (3000 empty files `f0000`…`f2999`, so the dir is htree-indexed).

- [ ] **Step 1: Write `qa/linux/check-root.sh`** — given the image, asserts with `debugfs -R` and `dumpe2fs -h`: label `CareOS-Linux`, block size 4096, no incompat features beyond `filetype`, `/usr/bin/python3` and `/usr/bin/ls` exist, `/lib64/ld-linux-x86-64.so.2` resolves, `/etc/ld.so.cache` exists, every fixture above exists, `many` has the `I` (indexed) flag, each Debian package's `/usr/share/doc/<pkg>/copyright` exists.
- [ ] **Step 2: Run it** — Expected: FAIL (no image).
- [ ] **Step 3: Implement the builder.** `packages.txt` lists roots: `python3-minimal python3 coreutils bash busybox libc-bin ca-certificates`. `resolve.py` fetches `dists/trixie/main/binary-amd64/Packages.xz` (cached), resolves `Depends`/`Pre-Depends` (first alternative that exists, `Provides` for virtuals, `:any` stripped), skips packages marked `Essential: yes` only if not needed by the closure (keep the closure honest — no implicit essentials), writes the lock. `build.sh` downloads `.deb`s into `D:\careos_work\linux-root\debs` (sha256 checked against the lock), extracts with `dpkg-deb -x` into `/root/cs/linux-root/tree`, applies `overlay/` (usr-merge links `bin lib lib64 sbin → usr/…` when a package did not ship them, empty `proc dev sys tmp run home`, `etc/os-release` stays Debian's), runs `ldconfig -r tree`, creates fixtures, then `mke2fs -t ext2 -b 4096 -L CareOS-Linux -d tree -E root_owner=0:0 img 1536M` and copies the image to D: sparse. Builder runs as root in WSL (ownership 0:0 from extraction).
- [ ] **Step 4: Run `make linux-root` then `check-root.sh`** — Expected: PASS. Then `bash qa/linux/check.sh` — Expected: all expected results (the disk is attached but nothing reads it yet).
- [ ] **Step 5: Commit** `linux: Debian trixie guest root image (make linux-root) attached in QA`.

### Task 2: ext2v — an instance-based, read-only ext2 reader

**Files:**
- Create: `include/ext2v.h`, `kernel/fs/ext2v.c`, `tests/host/test_ext2v.c`
- Modify: `Makefile` (object), `qa/linux/hosttests.sh` / `build_host_tests.sh` (new test; it makes its fixture image with `mke2fs -d` at test time)

**Interfaces:**
- Produces (pure; block reads go through a callback so the host test reads a file):
  ```c
  typedef int (*ext2v_read_fn)(void *ctx, u64 byte_off, u32 len, void *buf);
  typedef struct ext2v ext2v_t;                    /* opaque: geometry + BGD table copy */
  typedef struct { u32 ino; u16 mode; u16 links; u32 uid, gid; u64 size; u32 atime, mtime, ctime; u32 flags; u32 block[15]; u32 blocks512; } ext2v_inode_t;
  int  ext2v_open(ext2v_read_fn rd, void *ctx, ext2v_t **out, char label[17]);  /* 0 or -errno (EINVAL bad magic, ENOTSUP unknown incompat) */
  int  ext2v_inode(ext2v_t *v, u32 ino, ext2v_inode_t *out);
  i64  ext2v_read(ext2v_t *v, const ext2v_inode_t *in, u64 off, void *buf, u32 len);   /* holes read as 0; stops at size */
  int  ext2v_bmap(ext2v_t *v, const ext2v_inode_t *in, u64 lblock, u64 *pblock);     /* 0 = hole */
  int  ext2v_lookup(ext2v_t *v, const ext2v_inode_t *dir, const char *name, u32 len, u32 *ino);  /* -ENOENT */
  int  ext2v_readdir(ext2v_t *v, const ext2v_inode_t *dir, u64 *cookie, char name[256], u32 *ino, u8 *type);  /* 1 entry, 0 end */
  int  ext2v_readlink(ext2v_t *v, const ext2v_inode_t *in, char *buf, u32 cap);   /* fast + slow */
  u32  ext2v_block_size(const ext2v_t *v);
  ```
- [ ] **Step 1: Write `test_ext2v.c`** — builds a 64 MiB image (4 KiB blocks, label `T`) from a temp tree with a 5 GiB sparse file (marker at 4 GiB + 4096), a 70-byte-target symlink, a 10-byte symlink, a 3000-entry dir, a file of 1 MiB + 7 bytes; asserts label, sizes (64-bit), marker read at 4 GiB+4096, holes read zero, both readlinks, lookup of `f2999` and of a missing name (-ENOENT), readdir count 3002 (with `.`/`..`), reading across indirect/double-indirect block boundaries matches the source bytes, 1 KiB-block image also reads.
- [ ] **Step 2: Run** — Expected: FAIL to compile (no ext2v).
- [ ] **Step 3: Implement** `kernel/fs/ext2v.c` (direct/ind/dind/tind maps, `i_size_high` for regular files, dir scan skipping inode-0 records so htree internal blocks are passed over).
- [ ] **Step 4: Run host tests** — Expected: test_ext2v PASS; others unchanged.
- [ ] **Step 5: Commit** `fs: ext2v, an instance-based ext2 reader with 64-bit sizes`.

### Task 3: finding the Linux disk, the page cache, and a sleeping lock

**Files:**
- Create: `include/pcache.h`, `kernel/fs/pcache.c`, `kernel/fs/kmutex.c` (+ decl in `include/kernel.h`)
- Modify: `drivers/storage/blk.c` (`blk_primary` skips a device whose ext2 label is `CareOS-Linux`), `kernel/kernel.c` (call `lxdisk_init()` after `blk_init_all`), `qa/linux/run.sh` (`LXDISK_FIRST=1` puts the Linux disk on the first port)

**Interfaces:**
- Produces:
  ```c
  typedef struct { volatile int owner; taskset_t waiters; } kmutex_t;   /* sleeps; never taken with interrupts off */
  void kmutex_lock(kmutex_t *m); void kmutex_unlock(kmutex_t *m);
  ext2v_t *lxdisk_volume(void);                  /* NULL when no CareOS-Linux disk */
  /* Page cache: one frame per (key, page index). The cache holds one page_ref;
   * pc_get returns the frame with one more reference, owned by the caller. */
  typedef int (*pc_fill_fn)(void *obj, u64 index, u8 *page);   /* fill 4 KiB (zeroes past EOF) */
  u32  pc_get(u64 key, u64 index, pc_fill_fn fill, void *obj); /* frame or ~0u (I/O error / no memory) */
  void pc_stats(u64 *pages, u64 *hits, u64 *misses);
  ```
  Fills happen with interrupts on under one kmutex per key bucket; lookups take interrupts off only for the hash walk.
- [ ] **Step 1: Selftest lines first** — in `linux_selftest`, before the program list: `[linux-test] disk <label> <block size>` and a page-cache check (`pc_get` of inode `/opt/careos-test/hello.txt` page 0 twice: same frame, `hits` +1, content matches) printing `[linux-test] pcache 0`. Add to `expect.txt`: `disk CareOS-Linux 4096`, `pcache 0`.
- [ ] **Step 2: Run check.sh** — Expected: FAIL on the two new lines.
- [ ] **Step 3: Implement** kmutex, `lxdisk_init` (scan `blk_get(i)` superblocks at byte 1024, label at offset 120), `blk_primary` skip, pcache (hash 4096 buckets, entries kmalloc'd, frames from `pmm_alloc_frame` + `page_ref_get`, DMA straight into the frame through `blk_read` ≤ 128 sectors).
- [ ] **Step 4: Run check.sh, and once with `LXDISK_FIRST=1`** — Expected: all expected results both times; serial shows the native `[ext2] mounted` on `careos.img` geometry (1 KiB blocks), not the Linux disk.
- [ ] **Step 5: Commit** `fs: find the CareOS-Linux disk; page cache; kmutex`.

### Task 4: the guest VFS — nodes, mounts, path walk; disk and /careos filesystems; read-side syscalls

**Files:**
- Create: `kernel/linux/lx_vfs.h`, `kernel/linux/lx_vfs.c` (nodes, mounts, walk), `kernel/linux/lx_fs_disk.c`, `kernel/linux/lx_fs_careos.c`, `tests/linux/vfs_test.c`
- Modify: `kernel/linux/lx.h` (`lx_fd_t.node` becomes `lx_node_t *`, `path[LX_PATH_MAX]`; `proc->cwd`/`exe` LX_PATH_MAX), `kernel/linux/lx_sys_file.c` (every call through the walk), `kernel/linux/lx_run.c` (bare names → `/careos/System/linux/<n>`, else guest `PATH` `/usr/local/bin:/usr/bin:/bin`; env drops `LD_LIBRARY_PATH`; `PATH` as above), `tests/linux/build.sh` + `tools/stage-linux.sh` (stop staging `lib`), `qa/linux/expect.txt`

**Interfaces:**
- Produces:
  ```c
  #define LX_PATH_MAX 1024
  enum { LX_NT_REG = 1, LX_NT_DIR, LX_NT_LNK, LX_NT_CHR, LX_NT_FIFO, LX_NT_SOCK };
  typedef struct lx_node lx_node_t;
  typedef struct {
      i64  (*read)(lx_node_t *, u64 off, void *kbuf, u64 n);
      i64  (*write)(lx_node_t *, u64 off, const void *kbuf, u64 n);           /* NULL: EROFS / EINVAL */
      int  (*lookup)(lx_node_t *dir, const char *name, u32 len, lx_node_t **out);   /* out held */
      int  (*readdir)(lx_node_t *dir, u64 *cookie, char name[256], u64 *ino, u8 *dtype);  /* 1 entry, 0 end */
      int  (*readlink)(lx_node_t *, char *buf, u32 cap);                         /* length */
      u32  (*getpage)(lx_node_t *, u64 index);       /* frame with one ref for the caller, ~0u on error */
      void (*release)(lx_node_t *);                  /* refs hit 0 */
      /* write-side ops (create, mkdir, unlink, rename, truncate, symlink, setattr) added in Task 6 */
  } lx_node_ops_t;
  struct lx_node { u32 refs; u8 type; u32 mode, uid, gid, nlink; u64 size, ino, dev, rdev; i64 atime, mtime, ctime;
                   bool shared_ok; const lx_node_ops_t *ops; void *priv; };
  lx_node_t *lx_node_hold(lx_node_t *); void lx_node_put(lx_node_t *);
  int  lx_mount(const char *canon_path, lx_node_t *root);         /* the root of guest "/" is mounted at "/" */
  #define LX_WALK_NOFOLLOW 1   /* last component not followed */
  #define LX_WALK_PARENT   2   /* stop at the parent; *last gets the final name */
  int  lx_walk(const char *base_canon, const char *path, u32 flags, lx_node_t **out, char canon[LX_PATH_MAX], char *last);
  int  lx_node_access(lx_node_t *n, u32 want);                    /* mode bits vs the caller's cred; uid 0 passes */
  ```
  The walk keeps the canonical path built so far and a stack of held nodes; `..` pops it (physical), a symlink splices its target into the remaining path (absolute → restart at guest root), 40 follows → ELOOP, search permission checked on every directory, mounts looked up by canonical path after every component.
- Consumes: `ext2v_*` (Task 2), `lxdisk_volume`, `pc_get` (Task 3). Disk nodes: one per inode number in an inode cache (P3); `getpage` = `pc_get(key=(dev<<32)|ino, …)`. `/careos` nodes wrap `fs_node_t *` (`vfs_access_path` for permissions; `getpage` copies `data` into a new frame).
- [ ] **Step 1: Write `tests/linux/vfs_test.c`** (static) — on `/opt/careos-test`: reads `hello.txt` through `chain1` and `abs`; `readlink("longlink")` and `readlink("chain1")`; `open("loop1")` → ELOOP; `open("hello.txt/")` → ENOTDIR; `stat("dirlink/..")` has the inode of `/usr` (physical `..`); `chdir("/opt/careos-test/dirlink"); getcwd` → `/usr/share`; `lstat("abs")` is S_IFLNK, `stat("abs")` S_IFREG with size 26; `pread(big, 3, 4GiB+4096)` = "FAR", `pread` in a hole = zeroes, `fstat(big).st_size` = 5 GiB; `getdents64` over `many` returns 3002 entries with names `f0000`…`f2999` each once; `openat(dirfd, "../careos-test/hello.txt")`; `/careos/System/linux` is listable; `stat("/")` and `stat("/..")` same inode. Prints `vfs_test 0` on success, the failing check's line number otherwise.
- [ ] **Step 2: Add `vfs_test 0` to expect.txt; run check.sh** — Expected: FAIL (`vfs_test` missing or wrong results), and the dynamic tests FAIL with "dynamic loader is missing" once staging of `lib` is dropped (this is the RED for the runner path change).
- [ ] **Step 3: Implement** lx_vfs, the disk and /careos filesystems, and port `open/openat/close/read/pread64/lseek/fstat/newfstatat/stat/lstat/getdents64/getcwd/chdir/fchdir/faccessat/access/readlinkat/readlink` to nodes; exec lookup through the walk (Task 5 replaces image loading; here exec still reads the whole file into a kernel buffer via `ops->read` so programs run).
- [ ] **Step 4: Run check.sh** — Expected: all expected results including `vfs_test 0`; `hello_dyn`/`dyn_pthread` run on Debian's ld-linux. Add `vfs_test` to the leak loop; leak line flat.
- [ ] **Step 5: Commit** `linux: guest VFS with mounts and symlinks; the Linux disk at / and CareOS at /careos`.

### Task 5: exec and mmap through the page cache

**Files:**
- Modify: `kernel/linux/lx_elf.c` + `lx.h` (`lx_elf_plan(const u8 *hdr, u64 hdr_len, u64 file_size, lx_plan_t *)`, same for `_base`), `tests/host/test_lx_elf.c`, `kernel/linux/lx_exec.c`, `kernel/linux/lx_mm.c` (file reference hook), `tests/host/test_lx_mm.c`, `kernel/linux/lx_vm.c` (fault maps cache frames; I/O outside the address-space lock), `kernel/linux/lx_sys_mem.c`, `kernel/linux/lx_proc.c` (fork copies regions → hook)
- Create: `tests/linux/mmap_file_test.c`

**Interfaces:**
- Produces: `lx_mm_t` gains `void (*file_ref)(void *file, int delta)`; every region that starts or stops pointing at a file calls it (insert +1, split +1, merge −1, remove −1, `lx_mm_copy` for fork +1 each). Region `file` is a held `lx_node_t *` (replaces phase-2 ruling 26's bare pointer).
- Fault on a file page: under the lock find region/offset and see the PTE absent → drop the lock, `getpage` (may sleep on I/O) → retake, re-check region still maps that node at that offset and PTE still absent → map the frame (private: read-only + `PTE_LX_COW`, write fault copies; shared on a `shared_ok` node: as the region allows) else drop the frame.
- Exec: headers read with `ops->read` (first 64 KiB) → plan; whole-page parts of each segment's file range become file-backed private regions; the boundary page (file bytes then zeroes) and the bss are anonymous, the boundary page's file bytes copied eagerly; interpreter found with `lx_walk` from guest root.
- `mmap` of a file: any node with `getpage`; `MAP_SHARED|PROT_WRITE` allowed when `shared_ok` (tmpfs, Task 6), EACCES otherwise.
- [ ] **Step 1: Write `mmap_file_test.c`** (dynamic) — maps `/opt/careos-test/hello.txt` private twice: same bytes; writes to one mapping, the other and a fresh `read()` unchanged; bytes past EOF in the page are 0; a mapping at file offset 4 GiB of `big` sees "FAR"; 8 threads touch the same uncached page of `big` (offset 3 GiB) at once, all see zeroes, no crash; one thread `munmap`s while another is faulting a page of the same region (loop 200×), no crash; forked child reads the mapping. Host tests: `test_lx_elf` for header-only plans (file_size > hdr_len), `test_lx_mm` counts file refs through insert/split/merge/remove/copy (net 0 at the end).
- [ ] **Step 2: Run host tests and check.sh** — Expected: FAIL (new signature; mmap_file_test missing / wrong).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run both** — Expected: PASS; `pc_stats` printed in the leak line (`pcache <pages>`) shows the leak loop does not grow it after the first round. Add `mmap_file_test` to the loop.
- [ ] **Step 5: Commit** `linux: exec and mmap map page-cache frames; file regions hold their node`.

### Task 6: tmpfs and the write side

**Files:**
- Create: `kernel/linux/lx_fs_tmp.c`, `tests/linux/tmpfs_test.c`
- Modify: `lx_vfs.h` (write ops), `lx_sys_file.c`, `kernel/linux/lx_entry.c` (table), the write path for regular fds (`lx_sys_write`, `writev`, `pwrite64`)

**Interfaces:**
- Produces: ops `create(dir, name, mode, out)`, `mkdir`, `unlink(dir, name)`, `rmdir`, `rename(odir, oname, ndir, nname, flags)`, `symlink(dir, name, target)`, `truncate(n, size)`, `setattr(n, mode/uid/gid/times)`. tmpfs stores pages as owned frames (so `getpage` returns the file's own frame and `shared_ok` = true). Mounts: `/tmp`, `/run`, `/dev/shm`, `/home/<user>` (P1), each a fresh tmpfs. Disk and /careos return EROFS for every write op.
- Syscalls: `open/openat` with `O_CREAT|O_EXCL|O_TRUNC|O_APPEND|O_WRONLY|O_RDWR`, `write/writev/pwrite64` to files, `ftruncate/truncate`, `unlink/unlinkat/rmdir`, `mkdir/mkdirat`, `rename/renameat/renameat2`, `symlink/symlinkat`, `chmod/fchmod/fchmodat`, `utimensat` (sets times), `umask`, `fsync/fdatasync` (0).
- [ ] **Step 1: Write `tmpfs_test.c`** — create/write/read back 1 MiB + 3 in `/tmp`; O_EXCL on existing → EEXIST; O_APPEND appends; ftruncate grows (zeroes) and shrinks; rename over an existing file; unlink while open → still readable, gone from getdents; mkdir/rmdir (ENOTEMPTY); symlink then read through it; `open("/opt/careos-test/x", O_CREAT)` → EROFS; MAP_SHARED|PROT_WRITE on a /dev/shm file: a forked child's write is seen by the parent; `$HOME` is writable.
- [ ] **Step 2: Run** — Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run check.sh** — Expected: all expected results; `tmpfs_test` in the leak loop (it removes what it makes) and the leak line flat.
- [ ] **Step 5: Commit** `linux: tmpfs for /tmp /run /dev/shm and home; file writes`.

### Task 7: synthesized /dev, /proc, /sys and /etc

**Files:**
- Create: `kernel/linux/lx_fs_synth.c` (devfs, procfs, sysfs, etc files), `tests/linux/synth_test.c`

**Interfaces:**
- `/dev`: `null zero full random urandom tty` (char nodes, Linux rdev numbers 1:3 1:5 1:7 1:8 1:9 5:0), `fd → /proc/self/fd`, `stdin/stdout/stderr → /proc/self/fd/0..2`, `shm` (tmpfs from Task 6). `/dev/tty` reads/writes the process console.
- `/proc`: `self → <pid>`, `thread-self`, `<pid>/{exe (link), cwd (link), fd/ (links; pipes as "pipe:[n]"), maps, status (Name, State, Pid, PPid, Uid, Gid, Threads, VmRSS), stat, cmdline, environ (empty), comm, task/}`, `cpuinfo`, `meminfo`, `stat`, `uptime`, `version`, `filesystems`, `mounts`, `sys/kernel/{osrelease,ostype,hostname,pid_max}`, `sys/vm/overcommit_memory`. Text generated at open into a buffer the fd keeps.
- `/sys/devices/system/cpu/{online,possible,present}` ("0"), `cpu0/`.
- `/etc/{passwd,group}` from CareOS users (root + the session user with home `/home/<name>`, shell `/bin/sh`), `hostname`, `hosts`, `resolv.conf` (CareOS DHCP DNS, else 10.0.2.3), `machine-id` (stable, derived from the CareOS install). Mounted over the disk's files.
- `uname()` reports `release` = the same string as `/proc/sys/kernel/osrelease` (6.1.0-careos).
- [ ] **Step 1: Write `synth_test.c`** — reads `/dev/zero` (zeroes), writes to `/dev/null` and `/dev/full` (ENOSPC), `/dev/urandom` 64 bytes not all equal; `readlink("/proc/self/exe")` = its own path; `/proc/self/fd/<n>` names an open file; `/proc/self/maps` lists its own text mapping with the path; `/proc/self/status` has `Pid:\t<getpid()>`; `/proc/cpuinfo` has `processor`; `/proc/meminfo` `MemTotal`; `/sys/devices/system/cpu/online` = "0\n"; `getpwuid(getuid())` (dynamic, via `/etc/passwd`) gives a name and home; `/etc/resolv.conf` has `nameserver`.
- [ ] **Step 2: Run** — Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run check.sh** — Expected: all expected results.
- [ ] **Step 5: Commit** `linux: synthesized /dev /proc /sys and /etc`.

### Task 8: python3 and coreutils from Debian

**Files:**
- Modify: whichever `lx_sys_*.c` the `-ENOSYS` log and failures name; `kernel/linux/lx_run.c` (selftest runs the disk programs), `qa/linux/expect.txt`, spec (phase 3 marked done)

**Interfaces:**
- Expected additions (confirm against the log): `statx`, `fstatfs/statfs` (ext2 magic 0xEF53 / tmpfs 0x01021994), `getxattr/lgetxattr/fgetxattr/listxattr` (`-ENODATA` / empty), `close_range`, `faccessat2`, `getgroups/setgroups`, `sched_getaffinity` (exists), `ioctl(TCGETS)` on non-tty fds → `-ENOTTY`, `getpriority`, `sysinfo` (exists). Every `[linux] unimplemented syscall` line seen while running the commands below is fixed or recorded as a ruling.
- [ ] **Step 1: Selftest commands first** — `linux_selftest` runs (disk present) and prints each exit status: `/usr/bin/python3 -c "print('hi')"` → `[linux-test] python 0` and output line `hi`; `python3 -c "import json,os,re,hashlib; print(json.dumps(sorted(os.listdir('/opt/careos-test'))[:2]))"` → `pyimport 0`; `/usr/bin/ls -l /opt/careos-test` → `ls 0` (output contains `-> hello.txt`); `/usr/bin/cat /opt/careos-test/chain1` → `cat 0`; `/bin/bash -c 'echo $((6*7)) | /usr/bin/wc -c'` → `bash 0` with `3`; `/usr/bin/sha256sum /opt/careos-test/hello.txt` → `sha256 0`. Add those lines (and the `hi` output check) to expect.txt; and `unimplemented: none` (the selftest counts unimplemented-syscall log lines during these runs).
- [ ] **Step 2: Run check.sh** — Expected: FAIL; record which syscalls are missing.
- [ ] **Step 3: Implement what the log and failures demand.**
- [ ] **Step 4: Run check.sh, host tests, and a desktop shot** with the terminal running `linux python3 -c "print('hi')"` (`QA_LINUX_TERM` command list extended) — Expected: all expected results; host suite only the pre-existing failures; screenshot shows `hi`.
- [ ] **Step 5: Mark phase 3 done in the spec; commit** `linux: Debian python3, bash and coreutils run from the /linux disk`.
