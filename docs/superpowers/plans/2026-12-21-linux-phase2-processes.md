# Linux layer phase 2: real processes — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Linux programs on CareOS get real processes: demand paging, fork with copy-on-write, exec, wait, threads, futexes, signals, pipes and readiness polling, higher task limits, and dynamically linked glibc programs. Busybox shell pipelines work from the CareOS terminal, and a pthreads stress test passes.

**Architecture:**
- **Processes and threads:** a Linux *process* object (`lx_proc_t`: pid, parent, children, exit status, cwd, exe) owns three shared, refcounted parts: an *address space* (`lx_vm_t`: regions + page directory), a *file table* (`lx_files_t`) and *signal handlers* (`lx_sighand_t`). Each CareOS task running Linux code is a *thread* (`lx_thread_t`, reached from `tcb->lx`). `clone` decides which parts are shared and which are copied.
- **Page faults:** faults in Linux tasks go to `lx_fault()` first. It fills pages on demand and breaks copy-on-write sharing, and it falls back to delivering SIGSEGV.
- **Signals:** delivered on the way back to ring 3 (syscall exit, fault, IRQ) by rewriting the `registers_t` frame into a standard Linux `rt_sigframe`.

**Tech Stack:**
- Freestanding C kernel (CareOS), x86-64.
- Guest tests built with WSL gcc and glibc: static-pie, plus dynamic PIE in Task 7.
- QEMU/KVM selftest harness `qa/linux/run.sh`.
- Host unit tests (`make build/host/test_*`).

**Spec:** `docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md` (Design §1–2, Phases: item 2 "Real processes").

## Global Constraints

- Errors are returned the Linux way: `-errno` with Linux errno numbers. Unimplemented calls return `-ENOSYS` and are logged once per number (`[linux] unimplemented syscall N (name) from <prog>`).
- Native CareOS programs, the native VFS and the int 0x80 ABI keep working unchanged. Every guest-test run also runs `native-hello`, which must print its normal output with `exit 0`.
- A Linux program can never take down the kernel. Faults inside a Linux program end up as a signal to that program, or kill it, and the system continues.
- Memory: keep the phase-1 reserve (`LX_RESERVE_FRAMES`, 256 MiB stays free for CareOS). Running Linux programs back to back must return free frames to their starting count, within 16 frames.
- User tasks run on the BSP only (as today). SMP scheduling of user threads is phase 9.
- File access stays read-only over the CareOS VFS, with CareOS permission checks (phase-1 review fix). `/linux`, the page cache and writable files are phase 3.
- Large downloads and build caches go on D: (`D:\careos_work\linux-root\`), never C:.
- Selftest runs (`qa/linux/run.sh`) finish in about a minute. The harness stops early on `[linux-test] done`.

## Review Focus

1. **Copy-on-write after fork:**
   - A child writes while the parent reads. Both exit in either order. A frame is never freed twice or leaked.
   - Free frames return to baseline after many fork/exit cycles.
   - Test: `fork_test` and the selftest leak loop (Tasks 3 and 4).
2. **A hostile `rt_sigreturn` frame:**
   - A `ucontext` edited by the program (CS=0x08, RFLAGS IOPL=3, non-canonical RIP) must never return to ring 0 or raise IOPL. A bad RIP ends as SIGSEGV for the program, not a kernel fault.
   - Test: `signal_test` "evil sigreturn" case (Task 2).
3. **Thread exit races:**
   - A thread exits while siblings block in `futex`/`wait4`/pipe `read`.
   - `exit_group` while threads are blocked.
   - The run's 30 s budget kills a 50-thread program.
   - No task stays blocked forever, and no kstack or frame leaks.
   - Test: `pthread_test` "exit_group while blocked" case, plus the leak check (Tasks 4 and 5).
4. **Kernel copies into pages not yet present or still shared:**
   - `read()` into a fresh, never-touched `malloc` buffer, and into a COW page after fork, must succeed. An address in no region returns `-EFAULT`.
   - Test: `demand_test` and `fork_test` (Tasks 1 and 3).
5. **Pipe end-of-life and readiness:**
   - A reader blocked when the last writer exits gets EOF.
   - Writing to a pipe whose reader has closed gives `-EPIPE` plus SIGPIPE.
   - `poll`/`epoll` wakeups are never lost (wake before sleep).
   - Test: `pipe_test` (Task 6).

---

### Task 1: Address spaces with demand paging

**Files:**
- Create:
  - `kernel/linux/lx_vm.c`: `lx_vm_t` lifecycle, fault resolution, user-access fault-in.
  - `kernel/pageref.c`: per-frame reference counts.
  - `include/pageref.h`
  - `tests/linux/demand_test.c`
  - `tests/host/test_pageref.c`
- Modify:
  - `kernel/linux/lx.h`
  - `kernel/linux/lx_exec.c`: no eager frames except what the ELF file contents need.
  - `kernel/linux/lx_sys_mem.c`: brk/mmap/mprotect/munmap work on `lx_vm_t`; no populate.
  - `kernel/gdt_idt.c`: page-fault hook.
  - `kernel/syscall.c`: `user_range_ok` fault-in hook for Linux tasks.
  - `kernel/paging.c`: `paging_free_tables(dir)`, which frees table pages only.
  - `Makefile`

**Interfaces:**
- Produces:
  - `typedef struct lx_vm { lx_mm_t mm; pde_t *dir; u32 refs; } lx_vm_t;`
  - `lx_vm_t *lx_vm_new(void)`
  - `lx_vm_t *lx_vm_get(lx_vm_t *)` (refs++)
  - `void lx_vm_put(lx_vm_t *)`: at 0, puts every leaf frame through `page_ref_put`, then `paging_free_tables`.
  - `bool lx_fault(registers_t *r, u64 addr, u64 err)`: true when resolved.
  - `int lx_fault_in(u64 addr, u64 len, bool write)`: 0 or `-LX_EFAULT`.
  - `void page_ref_init(void)`, `void page_ref_get(u32 frame)`, `u32 page_ref_put(u32 frame)` (returns the remaining count, and frees the frame at 0), `u32 page_ref_count(u32 frame)`.
  - PTE software bit 9 = `PTE_LX_COW`.
- Consumes: phase-1 `lx_mm_*` (pure region table) and `lx_can_commit`.

- [ ] **Step 1: Write the failing tests.**

  `tests/host/test_pageref.c` (pageref.c compiles on the host with a stub pmm):
  ```c
  page_ref_init();  u32 f = 1234;
  page_ref_get(f); page_ref_get(f);           CHECK(page_ref_count(f) == 2);
  CHECK(page_ref_put(f) == 1);                CHECK(stub_freed == 0);
  CHECK(page_ref_put(f) == 0);                CHECK(stub_freed == 1);
  CHECK(page_ref_put(f) == 0);                /* underflow is ignored, logged */
  ```

  `tests/linux/demand_test.c` (glibc static-pie):
  ```c
  /* 1 GiB reservation costs (almost) nothing until touched */
  long before = free_kb();                      /* parse "MemFree" fallback: sysinfo().freeram */
  char *p = mmap(0, 1UL<<30, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
  CHECK(p != MAP_FAILED);
  for (long i = 0; i < (1L<<30); i += 64<<20) p[i] = 1;          /* 16 pages touched */
  CHECK(before - free_kb() < 4096);                               /* < 4 MiB used */
  /* deep stack: 4 MiB of recursion (phase 1 mapped only 1 MiB) */
  CHECK(recurse(4096) == 4096);                                   /* 1 KiB frame each */
  /* kernel writes into never-touched memory */
  char *q = malloc(1<<20); CHECK(read(0, q + 512*1024, 4) == 4);  /* stdin "abc\n" */
  CHECK(write(1, (void *)0x10, 1) == -1 && errno == EFAULT);      /* outside every region */
  puts("PASS");
  ```
  `sysinfo` (syscall 99) is implemented in this task. `freeram` = free frames × 4096, `mem_unit` = 1.

- [ ] **Step 2: Run both and watch them fail.**
  - Run: `wsl -d Ubuntu -- bash <scratch>/ht1.sh pageref` (the host-test runner script from phase 1). Expected: build fails (`pageref.h` missing).
  - Run: `wsl.exe -d Ubuntu -u root -- bash /mnt/d/careos_work/linux/qa/linux/run.sh 60`. Expected: `demand_test` fails (`unimplemented syscall 99`, a 1 GiB `mmap` → ENOMEM under the eager commit check, or a stack-overflow SIGSEGV exit 139).

- [ ] **Step 3: Implement.**
  - **`pageref.c`:** `u16` counts for frames below 4 GiB (1 Mi entries, kmalloc'd at `lx_init`). Frames with count 0 are owned by whoever mapped them alone: `page_ref_put` on count 0 or 1 frees.
  - **`lx_fault`:**
    - Look up the region. Not-present and the region allows the access → map a zeroed frame (check `lx_can_commit(PAGE_SIZE)`).
    - Present + write fault + region writable + `PTE_LX_COW` → if `page_ref_count > 1`, copy into a new frame and `page_ref_put` the old one; else clear COW and set RW.
    - Anything else → false.
  - **Fault-in path:** `user_range_ok` in `syscall.c` calls `lx_fault_in` first for LINUX-personality tasks.
  - **Page-fault hook:** the vector-14 hook in `isr_handler` runs before `crash_user_fault` when `task_personality()==LINUX` and CS is ring 3. If `lx_fault` returns false, the task is killed as before (SIGSEGV delivery arrives in Task 2).
  - **Exec:** eagerly maps only the pages that carry file bytes (`filesz`), and leaves the stack's 8 MiB region demand-filled.
  - **mmap/brk:** reserve regions only. Linux overcommit heuristic: `len > pmm_ram_mib() MiB` → ENOMEM (keeps `edge_test` green). A fault below the reserve logs `[linux] out of memory: <prog> killed` and kills the task.
  - **`lx_proc_t`:** holds `lx_vm_t *vm` instead of an embedded `mm`; task teardown calls `lx_vm_put`.

- [ ] **Step 4: Run.**
  - `pageref`. Expected: `test_pageref: ok`.
  - The selftest. Expected:
    - `demand_test: exit 0` with `PASS`.
    - Every phase-1 test still `exit 0` (exit42 42, fault_null 139).
    - The `leak:` numbers are within 16.

- [ ] **Step 5: Commit.** `linux: demand-paged address spaces with frame refcounts`

### Task 2: Signals

**Files:**
- Create:
  - `kernel/linux/lx_signal.c`
  - `tests/linux/signal_test.c`
- Modify:
  - `kernel/linux/lx.h`
  - `kernel/linux/lx_entry.c`: deliver on syscall exit; table entries.
  - `kernel/linux/lx_vm.c`: unresolved fault → SIGSEGV/SIGBUS with `si_addr`.
  - `kernel/gdt_idt.c`: `irq_handler` end, a ring-3 Linux frame → `lx_signal_deliver(r)`; non-page-fault exceptions (#GP, #UD, #DE) → SIGSEGV/SIGILL/SIGFPE through `lx_signal_fault`.
  - `kernel/linux/lx_sys_proc.c`: replace the phase-1 stubs for `rt_sigaction`/`rt_sigprocmask`/`sigaltstack`.

**Interfaces:**
- Produces:
  - `typedef struct { u64 handler, flags, restorer, mask; } lx_sigaction_t;`
  - `lx_sighand_t { u32 refs; lx_sigaction_t act[65]; }`
  - Per-thread `u64 sigmask, pending; stack_t altstack;`
  - Per-process shared pending set.
  - `void lx_signal_send_thread(int tid_task_idx, int sig)`
  - `int lx_signal_send_proc(lx_proc_t *, int sig)`
  - `void lx_signal_deliver(registers_t *r)`: no-op when nothing is deliverable.
  - `bool lx_signal_fault(registers_t *r, int sig, u64 addr)`
  - `bool lx_signal_pending_interrupts(void)`: for EINTR in blocking calls.
  - Syscalls 13, 14, 15 (rt_sigreturn), 127 (rt_sigpending), 128 (rt_sigtimedwait → ENOSYS logged), 130 (rt_sigsuspend), 131, 62 (kill), 200 (tkill), 234 (tgkill).
- Consumes: Task 1's `lx_fault` false path.

**Frame layout (Linux x86-64 `rt_sigframe`, exact):**
- `pretcode` (sa_restorer) at the new rsp.
- Then `ucontext`:
  - `uc_flags` u64, `uc_link` u64.
  - `uc_stack` {sp u64, flags i32, pad, size u64}.
  - `sigcontext`: r8–r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, eflags, u16 cs/gs/fs/ss, err, trapno, oldmask, cr2, fpstate pointer, 8 reserved u64.
  - `uc_sigmask` u64.
- Then `siginfo` (128 bytes: signo, errno, code, then `si_addr` / `si_pid` / `si_uid`).
- Then a 512-byte `fxsave` area, 64-byte aligned.
- Registers on entry:
  - `rsp` satisfies `(rsp + 8) % 16 == 0` at handler entry.
  - `rdi` = sig, `rsi` = &info, `rdx` = &uc, `rax` = 0, `rip` = handler.
- Flags:
  - `SA_SIGINFO`, `SA_RESTORER` (required; otherwise SIGSEGV), `SA_ONSTACK`, `SA_NODEFER`, `SA_RESETHAND`.
  - `SA_RESTART`: an interrupted syscall returning `-EINTR` is restarted by setting rip -= 2 and rax = the original number. The handler saves the original rax in the thread.

**`rt_sigreturn` sanitizing:**
- CS is forced to 0x1B and SS to 0x23.
- RFLAGS keeps only the user-modifiable bits (0x0DD5), plus IF set.
- RIP or RSP non-canonical, or ≥ `LX_USER_MAX` → force SIGSEGV.
- The FPU state is restored with `fxrstor` from a kernel copy, after validating MXCSR against the CPU's mask.

**Default actions:**
- TERM/CORE → `exit_group` with the "killed by signal" status.
- IGN.
- STOP/TSTP/TTIN/TTOU and CONT → ignored and logged once (no job control in phase 2).

- [ ] **Step 1: Write the failing test.** `tests/linux/signal_test.c`, glibc static-pie:
  ```c
  /* handler runs, siginfo is right, mask is restored afterwards */
  sigaction(SIGUSR1, &(struct sigaction){.sa_sigaction=h1,.sa_flags=SA_SIGINFO}, 0);
  raise(SIGUSR1);                                CHECK(got1 == SIGUSR1 && got_pid == getpid());
  /* blocked signals wait until unblocked */
  sigprocmask(SIG_BLOCK, &usr2, 0); raise(SIGUSR2); CHECK(got2 == 0);
  sigprocmask(SIG_UNBLOCK, &usr2, 0);             CHECK(got2 == 1);
  /* SIGSEGV on an alternate stack, recovered with siglongjmp */
  sigaltstack(&(stack_t){.ss_sp=alt,.ss_size=65536}, 0);
  sigaction(SIGSEGV, &(struct sigaction){.sa_sigaction=hsegv,.sa_flags=SA_SIGINFO|SA_ONSTACK}, 0);
  if (!sigsetjmp(jb, 1)) *(volatile int *)8 = 1;   CHECK(segv_addr == 8 && on_alt);
  /* evil sigreturn: the SIGUSR2 handler sets uc->uc_mcontext.gregs[REG_CSGSFS] low 16 bits = 0x08
     and gregs[REG_EFL] |= 0x3000 (IOPL 3), then returns. The kernel sanitizes: */
  raise(SIGUSR2);                                 CHECK((read_cs() & 3) == 3 && (read_rflags() & 0x3000) == 0);
  /* a second handler sets gregs[REG_RIP] = 0x8000000000000000 (non-canonical): the program gets
     SIGSEGV (caught by hsegv above, recovered with siglongjmp), never a kernel fault */
  if (!sigsetjmp(jb, 1)) raise(SIGWINCH);         CHECK(segv_count == 2);
  /* abort() ends with SIGABRT */
  print "PASS" then abort();                      /* selftest expects exit 134 */
  ```
  Exit statuses in `linux_run`: killed by signal N → 128+N.

- [ ] **Step 2: Run the selftest.** Expected: `signal_test` fails (handler never runs: the phase-1 stubs only store) or `unimplemented syscall 234`.

- [ ] **Step 3: Implement** `lx_signal.c` per the layout and rules above, plus the delivery hooks.

- [ ] **Step 4: Run the selftest.** Expected:
  - `signal_test: exit 134` with `PASS` before it.
  - `fault_null: exit 139` still.
  - All earlier tests unchanged; `native-hello: exit 0`.

- [ ] **Step 5: Commit.** `linux: signals (handlers, masks, altstack, sigreturn, kill)`

### Task 3: Processes — fork, exec, wait, one console for the run

**Files:**
- Create:
  - `kernel/linux/lx_proc.c`: process table, clone (process part), execve, wait4, exit, reaping.
  - `kernel/linux/lx_console.c`
  - `tests/linux/fork_test.c`
- Modify:
  - `include/kernel.h` and `kernel/scheduler.c`: `int task_create_frame(const char *name, pde_t *dir, int session, const registers_t *frame)`. It starts a user task that returns to ring 3 with exactly `*frame`. The kstack holds the copied frame, and a small `lx_frame_return` stub does POP_ALL, `add $16,%rsp` and `iretq`.
  - `kernel/linux/lx_exec.c`: split into "build image into a vm" and "start task".
  - `kernel/linux/lx_run.c`: the console object; wait for the run's first process; kill the remaining tasks of the run; reap.
  - `kernel/linux/lx_sys_proc.c`: stdio through the console; `getppid`/pids/pgid/sid.

**Interfaces:**
- Produces:
  - `lx_console_t { u32 refs; const char *in; u32 in_off; char *out; u32 cap, len; }`: stdio fds point at it. Writes append under `cli`, and the console survives the run's tasks via refs.
  - `lx_proc_t *lx_proc_current(void)`
  - `int lx_clone(registers_t *r, u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls)`: the process path here; the thread path in Task 4.
  - `void lx_exit_group(int status_word)`
  - `void lx_reap_dead(void)`
  - Syscalls 56 (clone), 57 (fork), 58 (vfork, implemented as fork + parent waits until the child execs or exits), 59 (execve), 61 (wait4), 247 (waitid, P_PID/P_ALL with WEXITED), 109/121/124/112 (setpgid/getpgid/getsid/setsid), 39/110 (real pid/ppid).
- Rules:
  - **pid:** pid = tgid = the task id of the process's first thread.
  - **Orphans:** a process whose parent has exited is reaped automatically on exit.
  - **SIGCHLD:** sent to the parent on child exit.
  - **execve:**
    - Kills the other threads of the process.
    - Builds the new image in a new vm before dropping the old one, so a failed exec returns an error to the still-intact program.
    - Resets handled signals to default, closes `O_CLOEXEC` fds, and sets the new exe path.
    - Zeroes registers and the FS base.
    - Resolves `/proc/self/exe` to the current exe.
  - **wait4:** status word = `(code & 0xff) << 8` on exit, or the signal number when killed by a signal. `WNOHANG` → 0 when none.
  - **End of a run:** `linux_run` returns when its first process exits. It then sends SIGKILL to every remaining process started by this run (tracked by a run id), waits until they are dead, reaps them, and drops the console.

- [ ] **Step 1: Write the failing test.** `tests/linux/fork_test.c`:
  ```c
  int g = 1; char *h = malloc(4096); h[0] = 'p';
  pid_t c = fork();
  if (c == 0) { g = 2; h[0] = 'c'; printf("child %d\n", g); _exit(7); }
  int st; CHECK(waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 7);
  CHECK(g == 1 && h[0] == 'p');                               /* COW kept the parent's copy */
  for (int i = 0; i < 20; i++) if (!fork()) _exit(i);         /* 20 at once */
  int sum = 0; for (int i = 0; i < 20; i++) { wait(&st); sum += WEXITSTATUS(st); }  CHECK(sum == 190);
  if (!(c = fork())) *(volatile int *)0 = 0;                  /* killed by SIGSEGV */
  CHECK(waitpid(c, &st, 0) == c && WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);
  if (!(c = fork())) { execl("/System/linux/hello_raw", "hello_raw", (char *)0); _exit(99); }
  CHECK(waitpid(c, &st, 0) == c && WEXITSTATUS(st) == 0);     /* its "hello raw" appears in our output */
  char *buf = malloc(64); if (!(c = fork())) { CHECK(read(0, buf, 4) == 4); _exit(buf[0]); }  /* COW page, kernel write */
  CHECK(waitpid(c, &st, 0) == c && WEXITSTATUS(st) == 'a');
  CHECK(waitpid(-1, &st, WNOHANG) == -1 && errno == ECHILD);
  puts("PASS");
  ```
  The selftest also runs `fork_test` 10 times in the leak loop. The leak loop now prints `[linux-test] leak ok` or `[linux-test] LEAK <before> <after>`, judged in the kernel (review minor).

- [ ] **Step 2: Run the selftest.** Expected: `fork_test` fails (`unimplemented syscall 56 (clone)`, glibc's fork).

- [ ] **Step 3: Implement** per the rules above.

- [ ] **Step 4: Run the selftest.** Expected:
  - `fork_test: exit 0` with `child 2`, `hello raw` and `PASS` in the output.
  - `leak ok`.
  - All earlier tests unchanged.

- [ ] **Step 5: Commit.** `linux: processes - fork with COW, execve, wait4, shared console`

### Task 4: Threads and futexes

**Files:**
- Create:
  - `kernel/linux/lx_futex.c`
  - `tests/linux/pthread_test.c`
- Modify:
  - `kernel/linux/lx_proc.c`: the thread path of `lx_clone`; `exit` (60) ends one thread, `exit_group` (231) all of them.
  - `kernel/linux/lx_sys_proc.c`: real `gettid`; `set_tid_address` stores `clear_child_tid`; `set_robust_list` stores the head; `sched_getaffinity` (204) → mask with CPU 0 only, return 8; `sched_yield` (24).
  - `kernel/linux/lx.h`

**Interfaces:**
- Produces:
  - `int lx_futex(u64 uaddr, int op, u32 val, u64 timeout_or_val2, u64 uaddr2, u32 val3)`
  - Waiters keyed by (`lx_vm_t *`, uaddr).
  - Ops: WAIT, WAKE, WAIT_BITSET, WAKE_BITSET, REQUEUE, CMP_REQUEUE, WAKE_OP. `FUTEX_PRIVATE_FLAG` and `FUTEX_CLOCK_REALTIME` are accepted.
  - Timeouts:
    - WAIT takes a relative timespec.
    - WAIT_BITSET takes an absolute one on MONOTONIC (or on REALTIME with the clock flag).
    - Granularity is the timer's ms.
  - The wait re-checks `*uaddr == val` under `cli` before sleeping. That is the lost-wakeup rule.
- Clone thread path:
  - Requires `CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD` (`-EINVAL` otherwise, for flag mixes glibc never uses).
  - Honours `CLONE_SETTLS` (FS base), `CLONE_PARENT_SETTID`, `CLONE_CHILD_SETTID` and `CLONE_CHILD_CLEARTID`.
  - The child starts with the parent's frame, plus rax=0 and rsp=newsp.
- Thread exit:
  - Writes 0 to `clear_child_tid` and wakes 1 waiter there.
  - Walks the robust list (at most 2048 entries): it sets `FUTEX_OWNER_DIED` on held futexes and wakes one waiter for each.
  - The last thread's exit is the process exit.
- `exit_group` and fatal signals: every thread is marked dead and woken out of its block. A blocked thread returns to the syscall exit path and dies there; it never runs user code again.

- [ ] **Step 1: Write the failing test.** `tests/linux/pthread_test.c`, glibc static-pie, `-pthread`:
  ```c
  /* 8 threads x 100000 increments under one mutex */          CHECK(counter == 800000);
  /* condvar producer/consumer, 10000 items through a 16-slot ring */ CHECK(consumed_sum == 49995000);
  /* join returns the thread's value; __thread vars are per thread */ CHECK(ret == (void *)42 && tls_ok);
  /* 500 create+join cycles (stress) */                         CHECK(cycles == 500);
  /* 16 detached threads finish; main waits on a semaphore */   CHECK(done == 16);
  /* exit_group while siblings block: child process with 4 threads blocked in pthread_cond_wait calls exit(3) */
  pid_t c = fork();
  if (!c) { for (int i = 0; i < 4; i++) pthread_create(&w[i], 0, cond_waiter, 0);   /* block forever */
            for (int i = 0; i < 100; i++) sched_yield();                              /* let them block */
            exit(3); }
  CHECK(waitpid(c, &st, 0) == c && WEXITSTATUS(st) == 3);
  puts("PASS");
  ```

- [ ] **Step 2: Run the selftest.** Expected: `pthread_test` fails (clone with `CLONE_VM` → `-EINVAL` from Task 3, so `pthread_create` fails, or `unimplemented syscall 202 (futex)`).

- [ ] **Step 3: Implement.**

- [ ] **Step 4: Run the selftest.** Expected:
  - `pthread_test: exit 0`, `PASS`.
  - The leak loop now also runs `pthread_test` 3 times: `leak ok`.
  - All earlier tests unchanged.

- [ ] **Step 5: Commit.** `linux: threads via clone, futex, robust lists`

### Task 5: Task and fd limits

**Files:**
- Modify:
  - `include/kernel.h`: `MAX_TASKS` 32 → 512.
  - `include/ipc.h` and `kernel/ipc.c`: `wq_t` becomes a bitmap `u64 m[MAX_TASKS/64]`, with the same `wq_*` API.
  - Every `[MAX_TASKS]` array keeps working at 512 (`cpustat`, `cred`, `ipc`, `syscall` `process_io`). Measure BSS growth and keep it ≤ 8 MiB; past that, make `process_io` lazily kmalloc'd.
  - `kernel/linux/lx_sys_file.c`: `lx_files_t { u32 refs; lx_fd_t *fd; u32 cap; }` grows ×2 from 64 up to 1024. `prlimit64` NOFILE reports 1024/1024.
- Create: `tests/linux/limits_test.c`

**Interfaces:**
- Produces: `lx_files_t *lx_files_dup(lx_files_t *)` and `void lx_files_put(lx_files_t *)` (shared with `CLONE_FILES`, copied by fork).
- Consumes: the Task 4 threads.

- [ ] **Step 1: Write the failing test.** `tests/linux/limits_test.c`:
  ```c
  /* 300 threads alive at once, all wait on a barrier, then all join */  CHECK(joined == 300);
  /* 900 fds open at once */
  int n = 0; while (n < 900 && dup(1) >= 0) n++;                       CHECK(n == 900);
  CHECK(getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur == 1024);
  puts("PASS");
  ```

- [ ] **Step 2: Run the selftest.** Expected: `limits_test` fails (`pthread_create` → EAGAIN near thread 30, or `dup` → EMFILE at 64).

- [ ] **Step 3: Implement.** Record the measured BSS growth in the ledger.

- [ ] **Step 4: Run.**
  - The selftest. Expected:
    - `limits_test: exit 0`.
    - All earlier tests unchanged.
    - The desktop still boots: the harness's `QA_LINUX_TERM=1` shot runs with `DONE="terminal shown"`.
  - The full host suite (`qa/linux/hosttests.sh`). Expected: only the pre-existing failures (`test_ui_glyph`, `careui`).

- [ ] **Step 5: Commit.** `kernel: 512 tasks, bitmap wait queues; linux: growable fd tables`

### Task 6: Pipes, readiness and time — busybox pipelines

**Files:**
- Create:
  - `kernel/linux/lx_pipe.c`
  - `kernel/linux/lx_poll.c`: poll, select and epoll over one readiness interface.
  - `tests/linux/pipe_test.c`
- Modify:
  - `kernel/linux/lx_sys_file.c`: fd kinds PIPE_R, PIPE_W, EVENTFD, EPOLL; read/write/close/fstat (S_IFIFO) dispatch; lseek → ESPIPE.
  - `kernel/linux/lx_sys_proc.c`: `nanosleep` (35), `clock_nanosleep` (230), `pause` (34).
  - `tests/linux/get_busybox.sh`: add `CONFIG_FEATURE_PREFER_APPLETS=y` and `CONFIG_FEATURE_SH_STANDALONE=y`, so `sh` runs applets through `/proc/self/exe`. Rebuild with `BB_REBUILD=1` and update `busybox.lock`.
  - `kernel/linux/lx_run.c`: selftest pipelines.
  - `apps/app_terminal.c`: the `linux` command honours double quotes (`linux busybox sh -c "echo a | wc -c"`), using a small quote-aware splitter for that command only.
  - `gui/fassoc.c`: QA hook commands.

**Interfaces:**
- Produces:
  - Pipes:
    - A 64 KiB ring.
    - Blocking and `O_NONBLOCK` (`-EAGAIN`).
    - Writes ≤ 4096 bytes are atomic.
    - Read returns EOF when no writers remain.
    - Write with no readers → SIGPIPE plus `-EPIPE`.
  - Readiness: `u32 lx_fd_poll(lx_fd_t *, wait_entry *)` returning EPOLLIN/OUT/HUP/ERR. Files and stdio are always ready. Wake-ups go through each object's waiter list.
  - Syscalls:
    - 22 pipe, 293 pipe2, 7 poll, 271 ppoll, 23 select, 270 pselect6.
    - 213/291 epoll_create(1), 233 epoll_ctl, 232 epoll_wait, 281 epoll_pwait.
    - 284/290 eventfd(2), 35 nanosleep, 230 clock_nanosleep, 34 pause.
  - Blocking calls return `-EINTR` when a signal is deliverable (Task 2's restart rule applies).

- [ ] **Step 1: Write the failing tests.**

  `tests/linux/pipe_test.c`:
  ```c
  int p[2]; CHECK(pipe(p) == 0);
  if (!fork()) { close(p[0]); write(p[1], "hello", 5); _exit(0); }        /* child writes, exits */
  close(p[1]); char b[8]; CHECK(read(p[0], b, 8) == 5); CHECK(read(p[0], b, 8) == 0);  /* EOF */
  CHECK(pipe(p) == 0); close(p[0]); signal(SIGPIPE, SIG_IGN);
  CHECK(write(p[1], "x", 1) == -1 && errno == EPIPE);
  struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
  CHECK(pipe(p) == 0); struct pollfd f = {p[0], POLLIN};
  CHECK(poll(&f, 1, 100) == 0);                                            /* timeout */
  clock_gettime(CLOCK_MONOTONIC, &t1); CHECK(ms(t0, t1) >= 100 && ms(t0, t1) < 400);
  int ep = epoll_create1(0), ev = eventfd(0, 0);
  epoll_ctl(ep, EPOLL_CTL_ADD, ev, &(struct epoll_event){.events=EPOLLIN,.data.fd=ev});
  if (!fork()) { usleep(50000); uint64_t one = 1; write(ev, &one, 8); _exit(0); }
  struct epoll_event out; CHECK(epoll_wait(ep, &out, 1, 2000) == 1 && out.data.fd == ev);
  /* 1 MiB through a pipe between two processes, checksum equal */      CHECK(sum_in == sum_out);
  puts("PASS");
  ```

  Selftest busybox cases (added to the `bb[]` table):

  | name | command | expected output |
  |------|---------|-----------------|
  | bb-pipe1 | `sh -c "echo hello world \| wc -w"` | `2` |
  | bb-pipe2 | `sh -c "ls /System \| sort -r \| head -n 2"` | `version`, `samples` |
  | bb-pipe3 | `sh -c "for i in 1 2 3; do echo $i; done \| wc -l"` | `3` |
  | bb-pipe4 | `sh -c "grep -c app_ /System/install-native.cl"` | `4` |

- [ ] **Step 2: Run the selftest.** Expected: `pipe_test` fails (`unimplemented syscall 22`/`293`). The bb-pipe cases fail (no pipes; applets not found without `SH_STANDALONE`).

- [ ] **Step 3: Implement.** Rebuild busybox (`BB_REBUILD=1 bash tests/linux/get_busybox.sh`), check it is still static-pie, and update the lock.

- [ ] **Step 4: Run the selftest and the terminal shot.**
  - Selftest. Expected: `pipe_test: exit 0`, all bb-pipe cases `exit 0` with the expected output, `leak ok`, all earlier tests unchanged.
  - Terminal shot:
    - Run: `env SHOT=/mnt/d/careos_work/linux/shots/phase2-pipeline.png DONE="terminal shown" bash .../run.sh 90 QA_LINUX_TERM=1`.
    - The hook's commands become: `linux busybox sh -c "ls /System | sort -r | head -n 3"`, `linux busybox sh -c "echo hello from a pipe | wc -c"`, `linux hello_dyn` (the last one is added in Task 7).
    - Expected: the screenshot shows the pipeline outputs.

- [ ] **Step 5: Commit.** `linux: pipes, poll/select/epoll, eventfd, sleeps; busybox pipelines`

### Task 7: Dynamically linked glibc programs

**Files:**
- Modify:
  - `kernel/linux/lx_elf.c`: PT_INTERP no longer refused. `lx_plan_t` gains `char interp[128]`, and an interp path that is too long or not NUL-terminated → LX_E_BAD.
  - `tests/host/test_lx_elf.c`: replace `reject_interp` with `plan_interp`.
  - `kernel/linux/lx_exec.c`: load the interpreter.
  - `kernel/linux/lx_sys_mem.c` and `kernel/linux/lx_vm.c`: file-backed `MAP_PRIVATE` mappings. A region holds (`fs_node_t *` resolved at mmap time, file offset). A fault copies the bytes from the node's data, and zero-fills past EOF. `MAP_SHARED` of a file with PROT_WRITE → `-EACCES`; read-only `MAP_SHARED` is treated as private.
  - `kernel/native.c`: `careos-linux:lib/<name>` modules import to `/System/linux/lib/<name>`. Dotted names are allowed there; mode 0755.
  - `tools/stage-linux.sh`: stage `tests/linux/bin/lib/*` with `lib/` labels.
  - `tests/linux/build.sh`:
    - Copy, following symlinks, `/lib64/ld-linux-x86-64.so.2` and `/lib/x86_64-linux-gnu/{libc.so.6,libm.so.6}` from WSL into `bin/lib/`.
    - Build files whose first line is `// dynamic` without `-static-pie`.
  - `kernel/linux/lx_run.c`: env gains `LD_LIBRARY_PATH=/System/linux/lib`.
- Create: `tests/linux/hello_dyn.c` (`// dynamic`) and `tests/linux/dyn_pthread.c` (`// dynamic`, `-pthread`).

**Interfaces:**
- Interpreter lookup (phase-2 rule until phase 3's `/linux` root): when `interp` starts with `/lib64/` or `/lib/`, the kernel loads `/System/linux/lib/<basename>`. Other paths load as written.
- Loading:
  - The interpreter (ET_DYN) is loaded at a base picked by `lx_mm_pick` below the mmap area.
- auxv:
  - AT_BASE = interpreter base; AT_ENTRY = the program's entry.
  - AT_PHDR/AT_PHENT/AT_PHNUM: the program's.
  - Execution starts at the interpreter's entry.

- [ ] **Step 1: Write the failing tests.**
  - `test_lx_elf.c` `plan_interp`: a PIE with PT_INTERP `"/lib64/ld-linux-x86-64.so.2"` → `plan(&p) == 0 && !strcmp(p.interp, "/lib64/ld-linux-x86-64.so.2")`. An interp segment with no NUL → `LX_E_BAD`.
  - `hello_dyn.c`: `printf("hello dynamic %s\n", gnu_get_libc_version()); CHECK(getauxval(AT_BASE) != 0); CHECK(sqrt(2.0) > 1.41 && sqrt(2.0) < 1.42 /* libm loaded */); puts("PASS");` (link with `-lm`)
  - `dyn_pthread.c`: 4 threads × 10000 mutex increments → 40000; `PASS`.

- [ ] **Step 2: Run both.**
  - `ht1.sh lx_elf`. Expected: `plan_interp` fails.
  - The selftest. Expected: `hello_dyn: exit -997` (load error LX_E_INTERP, "dynamic programs need phase 2").

- [ ] **Step 3: Implement.**

- [ ] **Step 4: Run.**
  - `lx_elf`. Expected: ok.
  - The selftest. Expected:
    - `hello_dyn: exit 0` with `hello dynamic 2.39` (WSL Ubuntu's glibc version) and `PASS`.
    - `dyn_pthread: exit 0`.
    - `leak ok`.
    - No `unimplemented` lines except ones the ledger rules as harmless (each named).
  - The phase-2 terminal shot from Task 6 Step 4 again. Expected: the shot now also shows `hello dynamic …`.
  - The full host suite. Expected: only the pre-existing failures.

- [ ] **Step 5: Commit**, and record phase 2 as done in the spec's phase list. Commit: `linux: dynamic glibc programs via ld-linux; file-backed private mappings`
