# Linux compatibility, phase 1 ("Linux hello") Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Unmodified static x86-64 Linux programs (raw `-nostdlib`, glibc `-static-pie`, and static-pie busybox) run on CareOS from the terminal with `linux <path> [args...]`, output shown in the terminal.

**Architecture:** Linux programs enter the kernel with `syscall`; a new entry stub turns that into the same interrupt frame `int 0x80` produces (vector 0x81) and goes through the existing `isr_common_stub`/`iretq` path, so scheduling, fault handling and `registers_t` are reused and no GDT change is needed. Tasks get a personality (CAREOS/LINUX); each personality may only use its own entry. New code lives in `kernel/linux/`: an ELF planner + initial-stack builder (pure, host-tested), an exec function that creates the task, a per-process memory-region table (eager frames in this phase), and the syscall table.

**Tech Stack:** freestanding C kernel built in WSL Ubuntu (`make`), host unit tests (`make host-test`), guest tests built with WSL `gcc` (glibc `-static-pie`, `-nostdlib`), QEMU headless with serial for verification.

**Spec:** `docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md` (this plan = its Phase 1; phases 2–9 get their own plans).

## Global Constraints

- Linux programs are any x86-64 ELF **without** the `CARE\x01` stamp in `e_ident[8..12]` (`sdk/stamp.py`); stamped binaries keep using `int 0x80` and the CareOS ABI unchanged.
- A LINUX task that executes `int 0x80`, or a CAREOS task that executes `syscall`, is killed with serial line `[linux] wrong syscall entry from <name>, killed`.
- Errors are Linux `-errno` values (Linux numbering, e.g. ENOENT 2, EBADF 9, ENOMEM 12, EFAULT 14, EINVAL 22, ENOTTY 25, ENOSYS 38).
- Unimplemented syscall: return `-ENOSYS` and log once per number: `[linux] unimplemented syscall <nr> (<name or ?>) from <prog>`.
- No Linux kernel source copied (GPL); man pages/docs for semantics only.
- Native apps, Weave and the existing QA scenarios must keep working; `make host-test` stays green except the known pre-existing failures (careui build, ui_glyph abort).
- Build products and downloads stay on D:; commits use the owner's GitHub identity, no Claude trailers.

## Phase-1 limits (deliberate; later phases lift them)

- Only `ET_DYN` (PIE / static-pie) and `ET_EXEC` whose segments all lie at or above 0x80_0000_0000. Non-PIE binaries linked at 0x400000 collide with the kernel identity map in PML4[0] and are refused with `[linux] <prog>: non-PIE binary at 0x400000 not supported yet`. Debian builds PIE by default, so this rarely matters.
- `PT_INTERP` (dynamic linking) refused: `[linux] <prog>: dynamic programs need phase 2`.
- No fork/exec/threads/signals delivery; memory frames allocated eagerly at mmap/brk time; files are read-only and come from the existing CareOS VFS with the guest root = CareOS root (the `/linux` root is phase 3).
- Runs through the native-run I/O plumbing: stdin = the input string, stdout/stderr = the captured output buffer, 30 s budget.

## Review Focus

1. A Linux program that faults (NULL deref, bad pointer passed to `write`) must kill only that program and print a line, never take the kernel down — test `fault_null` (Task 3) and `efault_write` (Task 5).
2. Running Linux programs back to back must not leak frames (page tables in PML4 1..255 freed) — test: run `hello_glibc` 50 times, `pmm_free_count()` before/after equal within 16 frames (Task 5).
3. A native CareOS program run right after a Linux one still works (FS base and personality reset on task reuse) — test: `native run hello` after `linux hello_glibc` (Task 5).
4. Huge or hostile ELF headers (phnum 0xFFFF, p_offset past EOF, overlapping segments, entry outside any segment) are refused, not crashed on — host tests in Task 2.
5. `mmap` with sizes near the limits (0, unaligned, 2^47) and `brk` shrinking/growing back return the Linux error or address, never corrupt the region table — host tests in Task 4.

---

## File Structure

- Create `kernel/linux/lx.h` — shared types/prototypes for the Linux layer.
- Create `kernel/linux/lx_elf.c` — pure: validate a Linux ELF and compute a load plan.
- Create `kernel/linux/lx_stack.c` — pure: build the initial process stack (argv/envp/auxv).
- Create `kernel/linux/lx_mm.c` — per-process region table (pure core + kernel glue for frames).
- Create `kernel/linux/lx_exec.c` — create a Linux task from a VFS file.
- Create `kernel/linux/lx_entry.c` — `syscall` MSR setup, entry stub, vector-0x81 handler, dispatch table, ENOSYS logging.
- Create `kernel/linux/lx_sys_proc.c`, `lx_sys_mem.c`, `lx_sys_file.c` — syscall implementations by group.
- Create `kernel/linux/lx_run.c` — the `linux` terminal command and selftest runner.
- Create `tests/linux/*.c`, `tests/linux/build.sh` — guest test programs.
- Create `tests/host/test_lx_elf.c`, `test_lx_stack.c`, `test_lx_mm.c`.
- Create `qa/linux/run.sh` — build a selftest ISO and run it in QEMU, print the `[linux-test]` lines.
- Modify `include/kernel.h` (tcb fields), `kernel/scheduler.c` (FS base switch, user rsp, task reuse reset), `kernel/paging.c` (`paging_free_dir` frees PML4 1..255), `kernel/syscall.c` (personality check, exported fd helpers), `kernel/native.c` (`careos-linux:` boot modules), `kernel/kernel.c` (init + selftest hook), `shell/shell.c` and `apps/app_terminal.c` (`linux` command), `Makefile` (sources, host tests, `linux-tests`, `LINUX_SELFTEST`, GRUB modules), `iso/boot/grub/grub.cfg` generation.

---

### Task 1: Guest test programs reach the CareOS VFS

**Files:**
- Create: `tests/linux/build.sh`, `tests/linux/exit42.c`, `tests/linux/hello_raw.c`, `tests/linux/lxt.h`
- Modify: `kernel/native.c` (`native_boot_import`), `Makefile` (target `linux-tests`, GRUB module lines when `LINUX_TESTS=1`)

**Interfaces:**
- Produces: files `/System/linux/<name>` in the VFS for every `tests/linux/<name>.c`; boot module label format `careos-linux:<name>`; `tests/linux/lxt.h` with raw-syscall helpers `lxt_write(int fd, const void *p, long n)`, `lxt_exit(int code)` (inline asm `syscall`) for `-nostdlib` tests.

- [ ] **Step 1:** Write `tests/linux/exit42.c` (`-nostdlib -static-pie`, `_start` calls `lxt_exit(42)`) and `hello_raw.c` (writes `hello raw\n` to fd 1, exits 0) using `lxt.h`.
- [ ] **Step 2:** Write `tests/linux/build.sh`: builds each `tests/linux/*.c` into `tests/linux/bin/<name>`; files whose first line is `// nostdlib` get `-nostdlib -static-pie -fno-stack-protector -O2`, others `-static-pie -O2`. Run in WSL: `bash tests/linux/build.sh` → `file tests/linux/bin/exit42` reports `static-pie linked`.
- [ ] **Step 3:** In `native_boot_import`, accept module labels `careos-linux:<name>` (ELF magic + `ELFCLASS64` + `EM_X86_64` only, no CARE stamp required, size ≤ `FS_FILE_MAX_BYTES`), writing them to `/System/linux/<name>` and logging `[linux] imported <name>`.
- [ ] **Step 4:** Makefile: `linux-tests` runs `tests/linux/build.sh`; with `LINUX_TESTS=1` the ISO build copies `tests/linux/bin/*` into the ISO and adds one `module2 /boot/linux/<name> careos-linux:<name>` line each to the generated grub.cfg.
- [ ] **Step 5:** Verify: `make LINUX_TESTS=1` then boot in QEMU headless (`qa/linux/run.sh` skeleton: build, run QEMU with `-serial file:`, 60 s timeout). Expected serial: `[linux] imported exit42` and `[linux] imported hello_raw`.
- [ ] **Step 6:** Commit `linux: guest test programs imported from boot modules`.

### Task 2: ELF load plan and initial stack (pure, host-tested)

**Files:**
- Create: `kernel/linux/lx.h`, `kernel/linux/lx_elf.c`, `kernel/linux/lx_stack.c`, `tests/host/test_lx_elf.c`, `tests/host/test_lx_stack.c`
- Modify: `Makefile` (`HT_SRC_lx_elf`, `HT_SRC_lx_stack`, append to `HOST_TESTS`)

**Interfaces:**
- Produces (in `lx.h`):
  - `#define LX_PIE_BASE 0x0000555555554000ULL`, `#define LX_STACK_TOP 0x00007ffffffff000ULL`, `#define LX_STACK_SIZE (8ULL << 20)`, `#define LX_USER_MIN 0x0000008000000000ULL` (first address outside PML4[0]), `#define LX_USER_MAX 0x0000800000000000ULL`.
  - `typedef struct { u64 vaddr, memsz, filesz, offset; u32 prot; } lx_seg_t;` (`prot` = `LX_PROT_R 1 | LX_PROT_W 2 | LX_PROT_X 4`)
  - `typedef struct { u64 base, entry, phdr_vaddr, brk_start; u16 phnum, phentsize; u32 nseg; lx_seg_t seg[16]; } lx_plan_t;`
  - `int lx_elf_plan(const u8 *data, u64 size, lx_plan_t *out);` → 0, or `LX_E_NOTELF -1`, `LX_E_CAREOS -2` (stamped), `LX_E_INTERP -3`, `LX_E_LOWADDR -4`, `LX_E_BAD -5`.
  - `bool lx_is_linux_elf(const u8 *data, u64 size);` (ELF64, x86-64, not CARE-stamped).
  - `typedef struct { u64 type, val; } lx_auxv_t;`
  - `int lx_stack_build(u8 *img, u64 img_size, u64 top_uva, const char *const *argv, const char *const *envp, const lx_auxv_t *aux, u32 naux, const u8 random16[16], const char *execfn, u64 *out_rsp);` — writes into `img` (the top `img_size` bytes of the stack, `img[img_size-1]` ↔ `top_uva-1`); returns 0 or -1 if it does not fit.

- [ ] **Step 1: Write failing host tests** `test_lx_elf.c`:
  - `plan_static_pie`: a hand-built ET_DYN with two PT_LOADs (vaddr 0 and 0x1000) → `base == LX_PIE_BASE`, `seg[1].vaddr == LX_PIE_BASE + 0x1000`, `entry == LX_PIE_BASE + e_entry`, `brk_start` = page-aligned end of highest segment.
  - `reject_interp` (PT_INTERP present → `LX_E_INTERP`), `reject_careos_stamp` (→ `LX_E_CAREOS`), `reject_low_exec` (ET_EXEC at 0x400000 → `LX_E_LOWADDR`), `reject_bad`: phnum 0xFFFF, p_offset+filesz > size, filesz > memsz, overlapping segments, entry outside every segment, more than 16 PT_LOADs, vaddr+memsz overflow → each `LX_E_BAD`.
  `test_lx_stack.c`:
  - `stack_layout`: argv {"prog","a"}, envp {"X=1"}, 3 aux entries → at `rsp`: argc 2, argv[0] points at "prog" inside the image, argv[2]==0, envp[0] "X=1", envp[1]==0, auxv contains given entries plus `AT_RANDOM`(25) pointing at the 16 random bytes and `AT_EXECFN`(31) at execfn, terminated by `AT_NULL`; `rsp % 16 == 0`.
  - `stack_too_small`: img_size 64 → returns -1.
- [ ] **Step 2:** Run `make host-test` → the two new tests fail to build/link (functions missing).
- [ ] **Step 3:** Implement `lx_elf_plan`, `lx_is_linux_elf` in `lx_elf.c` and `lx_stack_build` in `lx_stack.c`. No kernel includes beyond `types`/`kstring` so they build under `-DHOST_TEST`.
- [ ] **Step 4:** `make host-test` → new tests PASS.
- [ ] **Step 5:** Commit `linux: ELF load plan and initial stack builder`.

### Task 3: `syscall` entry, personalities, exec, exit/write

**Files:**
- Create: `kernel/linux/lx_entry.c`, `kernel/linux/lx_exec.c`, `kernel/linux/lx_sys_proc.c`, `kernel/linux/lx_run.c`
- Modify: `include/kernel.h` (tcb), `kernel/scheduler.c`, `kernel/paging.c`, `kernel/syscall.c`, `kernel/kernel.c`, `shell/shell.c`, `apps/app_terminal.c`, `Makefile`
- Test: `tests/linux/fault_null.c` (`// nostdlib`, writes `*(volatile int*)0 = 1`)

**Interfaces:**
- Consumes: `lx_elf_plan`, `lx_stack_build`, `lx_plan_t` (Task 2); `/System/linux/*` (Task 1).
- Produces:
  - tcb fields: `u8 personality` (`TASK_PERS_CAREOS 0`, `TASK_PERS_LINUX 1`), `u64 fs_base`, `u64 user_rsp`, `void *lx` (per-process Linux state, `lx_proc_t *`).
  - `void lx_init(void);` — sets EFER.SCE (MSR 0xC0000080 bit 0), STAR (0xC0000081) = `(u64)0x08 << 32` (kernel CS; return is via `iretq`, so STAR[63:48] is unused), LSTAR (0xC0000082) = `lx_syscall_stub`, FMASK (0xC0000084) = 0x47700 (clear IF, TF, DF, AC, NT). Registers vector 0x81 handler `lx_syscall_handler(registers_t *)`.
  - `lx_syscall_stub` (asm): with IF already clear, `mov %rsp, lx_user_rsp_scratch(%rip)`, load `kernel_tss.rsp0` into `%rsp`, push `$0x23`, the saved user rsp, `%r11`, `$0x1B`, `%rcx`, `$0`, `$0x81`, `jmp isr_common_stub`. (Single-CPU: user tasks only run on the BSP.) Expose `kernel_tss` (or a getter-free global `u64 lx_kstack_top`) to the stub.
  - `lx_syscall_handler`: kill if `personality != LINUX`; `sti`; `nr = r->rax`; args `r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9`; `r->rax = lx_dispatch(nr, ...)`.
  - `typedef i64 (*lx_sys_fn)(u64,u64,u64,u64,u64,u64);` `extern const lx_sys_fn lx_table[LX_NSYS];` with `LX_NSYS 335`; `const char *lx_sys_name(u64 nr);`
  - `typedef struct lx_proc lx_proc_t;` (defined in `lx.h`: region table from Task 4, brk, exe path, argv copy).
  - `int lx_exec_vfs(fs_node_t *f, const char *const *argv, const char *const *envp, int session);` → tid or negative `LX_E_*`/`-ENOMEM`.
  - `int linux_run(const char *path, int argc, char **argv, const char *input, char *out, u32 cap);` → exit status, 124 on 30 s timeout, negative on load failure; `void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap);` prints output then `[exit N]` when N≠0, or the load error text.
  - `i32 syscall_user_write(u32 fd, const char *ubuf, u32 n);` and `i32 syscall_user_read(u32 fd, char *ubuf, u32 n);` exported from `kernel/syscall.c` (wrap the static `sys_write`/`sys_read`) for fds 0–2.

- [ ] **Step 1:** tcb fields + scheduler: on every switch to a task write MSR_FS_BASE (0xC0000100) with `t->fs_base`; `task_user_trampoline` enters user mode with `t->user_rsp` when non-zero (else `USER_STACK_TOP`) and all general registers zero; `task_create_user` zeroes the new fields (task-slot reuse must not inherit LINUX personality or FS base).
- [ ] **Step 2:** `paging_free_dir` frees user page tables and frames for PML4 indices 1..255 (not only `USER_PML4_INDEX`), keeping the "shared IPC frames are unmapped first" behaviour.
- [ ] **Step 3:** `syscall_handler` (int 0x80): if the current task is LINUX → kill with the Global-Constraints line.
- [ ] **Step 4:** `lx_entry.c` (`lx_init`, stub, handler, table with `exit` 60 and `exit_group` 231 → `task_exit` with status, `write` 1 → `syscall_user_write` for fd 1/2 after `paging_user_range_ok`, ENOSYS logging) and `lx_exec.c` (plan, map segments with eager frames and correct RW flag, map an `LX_STACK_SIZE` stack below `LX_STACK_TOP`, build the stack with `lx_stack_build` writing into the mapped frames, auxv: AT_PHDR 3, AT_PHENT 4, AT_PHNUM 5, AT_PAGESZ 6=4096, AT_BASE 7=0, AT_FLAGS 8=0, AT_ENTRY 9, AT_UID 11, AT_EUID 12, AT_GID 13, AT_EGID 14, AT_PLATFORM 15 → "x86_64", AT_HWCAP 16 = CPUID.1:EDX, AT_CLKTCK 17=100, AT_SECURE 23=0, AT_RANDOM 25, AT_HWCAP2 26=0, AT_EXECFN 31; random bytes from the kernel RNG; personality LINUX; `user_rsp` set). `lx_init()` called from `kernel_main` next to `syscall_init()`.
- [ ] **Step 5:** `lx_run.c` + `linux` command in `shell/shell.c` and `apps/app_terminal.c` (same pattern as `native`); `argv[0]` of the program = the path. With `LINUX_SELFTEST=1` (Makefile → `-DCAREOS_LINUX_SELFTEST`) `kernel_main` runs every `/System/linux/*` whose name does not start with `x_` and prints `[linux-test] <name>: exit <N>` plus the program output, then `[linux-test] done`.
- [ ] **Step 6:** Extend `qa/linux/run.sh` to build `LINUX_TESTS=1 LINUX_SELFTEST=1 QA_AUTOLOGIN=1` and print the `[linux-test]` lines. Expected: `exit42: exit 42`; `hello_raw: exit 0` with output `hello raw`; `fault_null:` killed with a page-fault line and the system continues to `[linux-test] done`.
- [ ] **Step 7:** Verify existing behaviour: in the same boot run `native run hello` (selftest hook calls it after the Linux tests) → its normal output; `make host-test` unchanged.
- [ ] **Step 8:** Commit `linux: syscall entry, personalities, exec, exit/write`.

### Task 4: Memory: region table, brk, mmap, munmap, mprotect

**Files:**
- Create: `kernel/linux/lx_mm.c`, `kernel/linux/lx_sys_mem.c`, `tests/host/test_lx_mm.c`, `tests/linux/mem_test.c` (`// nostdlib`)
- Modify: `kernel/linux/lx.h`, `kernel/linux/lx_exec.c`, `Makefile`

**Interfaces:**
- Produces (`lx.h`):
  - `typedef struct { u64 start, end; u32 prot, flags; } lx_region_t;` `typedef struct { lx_region_t r[256]; u32 n; u64 mmap_top, brk_start, brk_cur; } lx_mm_t;` (sorted by start; `mmap_top` starts at `LX_STACK_TOP - LX_STACK_SIZE - 0x10000000`, allocation grows down).
  - Pure: `u64 lx_mm_pick(lx_mm_t *mm, u64 hint, u64 len, bool fixed);` → address or `LX_MAP_FAIL` (~0); `int lx_mm_insert(lx_mm_t *mm, u64 start, u64 end, u32 prot, u32 flags);` (splits/replaces overlaps); `int lx_mm_remove(lx_mm_t *mm, u64 start, u64 end, void (*unmap_page)(void *ctx, u64 va), void *ctx);` `int lx_mm_protect(lx_mm_t *mm, u64 start, u64 end, u32 prot);`
  - Syscalls: `brk` 12, `mmap` 9 (MAP_PRIVATE|MAP_ANONYMOUS only, with/without MAP_FIXED / MAP_FIXED_NOREPLACE; fd-backed → `-ENODEV` this phase), `munmap` 11, `mprotect` 10 (updates PTE RW; exec bit ignored), `madvise` 28 → 0.
- [ ] **Step 1: Failing host tests** `test_lx_mm.c`: `pick_topdown` (two picks return descending, non-overlapping, page aligned); `fixed_replaces` (insert [A,B) then fixed [A+0x1000, A+0x3000) → three regions, middle has new prot); `remove_splits` (remove middle page → two regions, `unmap_page` called once per page in range); `len_zero_and_huge` (len 0 → fail; len 2^47 → fail; unaligned hint rounded); `table_full` (257th disjoint insert → -ENOMEM, table unchanged).
- [ ] **Step 2:** `make host-test` → fail.
- [ ] **Step 3:** Implement pure functions in `lx_mm.c`; kernel glue allocates/zeroes frames for the whole range at mmap/brk time and frees on munmap/exit; `lx_exec` records segments, stack and brk in the table.
- [ ] **Step 4:** `make host-test` → PASS.
- [ ] **Step 5:** `tests/linux/mem_test.c`: brk grow 1 MB/touch/shrink, mmap 8 MB anon write+read pattern, munmap middle then touch outside, mprotect read-only then confirm write of a different page still works; prints `mem ok` and exits 0. `qa/linux/run.sh` → `mem_test: exit 0`, output `mem ok`.
- [ ] **Step 6:** Commit `linux: process memory regions, brk, mmap, munmap, mprotect`.

### Task 5: glibc static-pie programs start and run

**Files:**
- Create: `tests/linux/hello_glibc.c`, `tests/linux/efault_write.c` (`// nostdlib`), `tests/linux/x_leak.c` (`// nostdlib`, exits 0 immediately — used by the leak loop)
- Modify: `kernel/linux/lx_sys_proc.c`, `kernel/linux/lx_entry.c`, `kernel/linux/lx_run.c`

**Interfaces:**
- Produces syscalls: `arch_prctl` 158 (ARCH_SET_FS 0x1002 → `t->fs_base` + wrmsr; ARCH_GET_FS 0x1003), `set_tid_address` 218 (store, return tid), `set_robust_list` 273 → 0, `rseq` 334 → -ENOSYS (silent, no log), `prlimit64` 302 (RLIMIT_STACK 3 → 8 MB, NOFILE 7 → 64/64 (matches `lx_proc_t.fd[64]`, Task 6), others RLIM_INFINITY), `getrandom` 318, `uname` 63 (sysname "Linux", release "6.1.0-careos", machine "x86_64", nodename = CareOS hostname), `clock_gettime` 228 (CLOCK_REALTIME from the RTC base + `timer_ms`, MONOTONIC from `timer_ms`), `gettimeofday` 96, `getpid` 39, `gettid` 186, `getppid` 110, `getuid` 102 / `geteuid` 107 / `getgid` 104 / `getegid` 108 (CareOS user), `rt_sigaction` 13 / `rt_sigprocmask` 14 / `sigaltstack` 131 (store per process, return 0; no delivery yet), `ioctl` 16 (TCGETS 0x5401 on fd 0–2 → -ENOTTY, TIOCGWINSZ 0x5413 → 80x24), `writev` 20, `read` 0 (fd 0 via `syscall_user_read`), `poll` 7 on fds 0–2 → ready.
- [ ] **Step 1:** `hello_glibc.c`: `printf("hello glibc %d\n", 42)`, `malloc` 10 MB and memset, `time(NULL) > 1700000000`, `getpid() > 0`, `uname` sysname "Linux", `fgets` reads one line from stdin and echoes `got: <line>`; prints `PASS` last. `efault_write.c`: `write(1, (void*)8, 10)` must return -14 → exit 0 else 1.
- [ ] **Step 2:** Run `qa/linux/run.sh` (selftest passes input `abc\n` to every program) → `hello_glibc` fails or logs unimplemented syscalls.
- [ ] **Step 3:** Implement the syscalls above until the log has no `unimplemented` lines for these programs.
- [ ] **Step 4:** Selftest additions: run `x_leak` 50 times and print `[linux-test] leak: <frames before> <frames after>`; then `native run hello`.
- [ ] **Step 5:** Verify: `hello_glibc: exit 0` with `hello glibc 42`, `got: abc`, `PASS`; `efault_write: exit 0`; leak line differs by ≤ 16 frames; native hello output normal.
- [ ] **Step 6:** Commit `linux: glibc static programs start (TLS, time, ids, rlimits, stdio)`.

### Task 6: Read-only files from the CareOS VFS

**Files:**
- Create: `kernel/linux/lx_sys_file.c`, `tests/linux/files_test.c`
- Modify: `kernel/linux/lx.h` (`lx_proc_t` gains `lx_fd_t fd[64]` and `char cwd[256]`), `kernel/linux/lx_entry.c`

**Interfaces:**
- Produces: `typedef struct { u8 kind; /* 0 free, 1 stdio, 2 file, 3 dir */ fs_node_t *node; u64 off; u32 flags; } lx_fd_t;` fds 0–2 = stdio. Syscalls: `open` 2, `openat` 257 (AT_FDCWD -100; O_RDONLY/O_DIRECTORY/O_CLOEXEC accepted; any write flag → -EROFS 30), `close` 3, `read` 0 (files), `pread64` 17, `lseek` 8, `fstat` 5, `stat` 4, `lstat` 6, `newfstatat` 262 (fill `struct stat` with st_mode S_IFREG/S_IFDIR | CareOS permissions, st_size, st_ino = node address hash, st_nlink 1, st_blksize 4096, times from CareOS if present else 0), `getdents64` 217, `getcwd` 79, `chdir` 80, `access` 21 / `faccessat` 269 / `faccessat2` 439 → map via `vfs_resolve_path`, `readlink` 89 / `readlinkat` 267 (`/proc/self/exe` → exe path; else -EINVAL), `fcntl` 72 (F_GETFD/F_SETFD/F_GETFL → 0/flags).
  Paths: absolute paths resolve directly in the CareOS VFS this phase; relative ones against `cwd` (initial cwd = the terminal's cwd).
- [ ] **Step 1:** `files_test.c` (glibc): `opendir("/System")` lists entries and finds `linux`; `stat("/System/linux/exit42")` is a regular file with size > 0; reads the first 4 bytes of it and checks `\x7fELF`; `open("/nope")` → errno ENOENT; `open("/System/x", O_WRONLY|O_CREAT)` → EROFS; `getcwd` returns "/"; prints `PASS`.
- [ ] **Step 2:** `qa/linux/run.sh` → `files_test` fails.
- [ ] **Step 3:** Implement the file syscalls.
- [ ] **Step 4:** `qa/linux/run.sh` → `files_test: exit 0`, `PASS`.
- [ ] **Step 5:** Commit `linux: read-only file syscalls over the CareOS VFS`.

### Task 7: busybox

**Files:**
- Create: `tests/linux/get_busybox.sh` (fetches/builds a static-pie busybox into `tests/linux/bin/busybox`, cache under `D:\careos_work\linux-root\cache`)
- Modify: whichever `kernel/linux/lx_*.c` the `unimplemented syscall` log points at

**Interfaces:**
- Consumes: everything above. Produces: `/System/linux/busybox` (boot module), verified applets.

- [ ] **Step 1:** `get_busybox.sh`: download Debian stable `busybox-static` (amd64) `.deb`, extract `bin/busybox`; if `file` does not report `static-pie`, instead `apt-get source busybox` (Debian), build with its Debian config plus `CONFIG_STATIC=y`, `CONFIG_PIE=y`, and use that. Record the version and sha256 in `tests/linux/busybox.lock`.
- [ ] **Step 2:** The selftest skips `busybox` in its normal loop and instead runs this fixed list of command lines: `busybox echo hi` → `hi`; `busybox ls /System` → contains `linux`; `busybox cat /System/install-native.cl` → first line `// Install separate ELF programs without a .care package.`; `busybox sh -c 'echo a; pwd; echo $((2+3))'` → `a`, `/`, `5`; `busybox wc -l` with input `1\n2\n3\n` → `3`.
- [ ] **Step 3:** Run `qa/linux/run.sh`; implement each syscall the log reports as unimplemented (within phase-1 limits; anything needing fork/exec is noted, not built) until all five pass.
- [ ] **Step 4:** Manual check in the CareOS terminal under QEMU with a window (or VirtualBox): `linux /System/linux/busybox ls /System` shows the listing; take a screenshot to `D:\careos_work\linux\shots\phase1-busybox.png`.
- [ ] **Step 5:** Commit `linux: static busybox applets run`; update the spec's phase-1 line with what shipped and any syscall found missing for phase 2.
