# Linux Phase 4: Sockets Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Linux programs get sockets: AF_UNIX with fd passing, and AF_INET TCP/UDP with DNS, so Debian's `curl https://example.com` works.

**Architecture:** A new TCP/UDP engine (`net/inet.c`) is a pure state machine: segments go in through `inet_input`, come out of `inet_output`, time is an argument, and nothing in it blocks. The kernel glue (`net/inet_glue.c`) moves segments between it and the NIC whenever anyone polls the network, and loops local ones back at once. `kernel/linux/lx_sock.c` is the Linux socket layer (AF_UNIX itself, AF_INET over the engine); sockets are fds of a new kind, `LX_FD_SOCK`. The native stack (`net/net.c` sockets, used by Weave) keeps its behaviour.

**Tech Stack:** freestanding C kernel, host tests (`make build/host/test_*`), guest tests (`tests/linux`), QEMU/KVM selftest (`qa/linux/check.sh`), Debian trixie packages.

**Spec:** `docs/superpowers/specs/2026-12-20-linux-compat-firefox-design.md` (section 6; phase 4)

## Global Constraints

- Phase goal (spec): "AF_UNIX (with fd passing), AF_INET/6 TCP+UDP, DNS via generated resolv.conf. `curl https://example.com` (Debian curl) works."
- "AF_UNIX stream/datagram/seqpacket with SCM_RIGHTS and SCM_CREDENTIALS, socketpair, non-blocking + epoll readiness."
- "The stack must carry dozens of concurrent connections without the stalls seen in net/tls.c with concurrent Weave requests."
- "Every phase must keep native apps, Weave and the existing QA scenarios working."
- One lock: interrupts off. User tasks and the network task run on one CPU. No user copy, disk read or wait happens under it.
- Guest memory limits hold: kernel buffers for sockets are bounded per socket.
- `check.sh` stays under its 180 s timeout; the leak line stays flat; unimplemented-syscall count stays 0.

## Decisions

- **D1** The native stack is not migrated. Engine ports: 1–49151 plus ephemerals 32768–49151; native ephemerals stay 49152+.
- **D2** No IPv6: CareOS has none. `socket(AF_INET6)` gives EAFNOSUPPORT, exactly as Linux booted with `ipv6.disable=1`; programs fall back to IPv4.
- **D3** AF_NETLINK gives EAFNOSUPPORT (glibc handles this).
- **D4** O_NONBLOCK of a socket lives in the socket, not the fd, so dup'd and passed fds agree.
- **D5** Buffers: TCP receive 128 KiB (window scale 2), send 64 KiB; UDP 64 datagrams; AF_UNIX 208 KiB per receiver.
- **D6** No Nagle delay: small writes go out at once whether or not TCP_NODELAY is set.
- **D7** Outgoing UDP past 1472 bytes on the wire gives EMSGSIZE (no IP fragments); loopback carries up to 65507.

## Review Focus

- A server that closes right after its last byte, or sends FIN past a lost segment: the reader gets every byte, then EOF (Task 1 `fin_after_gap`).
- A receiver that stops reading: the sender blocks or gets EAGAIN and resumes when it reads; no loss, no spin (Task 1 `zero_window`, Task 5 `slow_reader`).
- An fd closed and reopened as a different socket with the same number while in an epoll set (Task 3 `epoll_fd_reuse`).
- Sockets passed over themselves, or left in flight when the process dies: no leak, no kernel stack overflow (Task 2 `inflight`).
- Network missing or refused: connect fails with the right errno in bounded time instead of hanging (Task 4 `refused`, `unreachable`).

---

### Task 1: The TCP/UDP engine

**Files:** Create `net/inet.h`, `net/inet.c`, `tests/host/test_inet.c`. Modify `Makefile` (kernel source list; `HOST_TESTS += inet`).

**Interfaces — Produces** (all called with the lock held; errors are negative Linux errno):

```c
typedef struct inet_ep inet_ep_t;
#define INET_TCP 6
#define INET_UDP 17
#define INET_IN 1u          /* readiness bits = poll(2) values */
#define INET_OUT 4u
#define INET_ERR 8u
#define INET_HUP 16u
#define INET_RDHUP 0x2000u
void       inet_config(u32 nic_ip);                       /* 0: no network, loopback only */
inet_ep_t *inet_new(int proto, void (*wake)(void *), void *ctx);
void       inet_close(inet_ep_t *e);                      /* the owner lets go; TCP finishes on its own */
int        inet_bind(inet_ep_t *e, u32 ip, u16 port, bool reuse);
int        inet_listen(inet_ep_t *e, u32 backlog);
inet_ep_t *inet_accept(inet_ep_t *l, void (*wake)(void *), void *ctx);
int        inet_connect(inet_ep_t *e, u32 ip, u16 port, u32 now);   /* TCP: -EINPROGRESS */
i64        inet_send(inet_ep_t *e, const void *buf, u32 n);         /* bytes queued, or -EAGAIN... */
i64        inet_recv(inet_ep_t *e, void *buf, u32 n, bool peek);    /* 0 = end */
i64        inet_sendto(inet_ep_t *e, u32 ip, u16 port, const void *buf, u32 n);
i64        inet_recvfrom(inet_ep_t *e, void *buf, u32 n, u32 *ip, u16 *port, bool peek);  /* full datagram length */
int        inet_shutdown(inet_ep_t *e, bool rd, bool wr);
u32        inet_ready(const inet_ep_t *e);
int        inet_take_error(inet_ep_t *e);
void       inet_names(const inet_ep_t *e, u32 *lip, u16 *lport, u32 *rip, u16 *rport);
u32        inet_unread(const inet_ep_t *e);
bool       inet_input(u32 now, u32 src, u32 dst, u8 proto, const u8 *seg, u32 len);  /* false: not ours */
#define INET_LOOP 0
#define INET_WIRE 1
u32        inet_output(u32 now, int where, u8 out[1480], u32 *src, u32 *dst, u8 *proto);  /* 0 = nothing due */
u32        inet_count(int where);
```

- [ ] **Step 1: Write `test_inet.c`** — a link that moves segments between endpoints with chosen loss, duplication and reordering, and one test each:
  `handshake` (connect/accept, names agree), `bulk_clean` (1 MiB each way, bytes equal), `bulk_lossy` (1 MiB at 5% loss + 5% reorder + 2% duplicate, bytes equal, under 120 simulated seconds), `fin_after_gap`, `half_close`, `zero_window` (reader stops for 10 s: sender stores ≤ 192 KiB, then resumes), `refused` (-ECONNREFUSED within one round trip), `syn_timeout` (-ETIMEDOUT between 15 and 130 s), `reset` (-ECONNRESET once, then 0), `close_unread_resets`, `backlog`, `ports` (EADDRINUSE; ephemerals in 32768–49151), `udp` (boundaries, connected filter, drop past 64), `bad_segments` (wrong checksum, short header, bad option length: ignored), `seq_wrap` (initial sequence near 2^32), `no_leak` (every allocation freed after close + TIME_WAIT).
- [ ] **Step 2: Run** `make -s build/host/test_inet` — Expected: fails to build, `net/inet.h` missing.
- [ ] **Step 3: Implement.** RFC 9293 states; out-of-order bytes are written straight into the receive ring with a list of up to 32 ranges; NewReno; RTO per RFC 6298 (min 200 ms, max 60 s, 5 SYN tries, 10 data tries); persist probes; TIME_WAIT 10 s without buffers.
- [ ] **Step 4: Run** the test, also with `-fsanitize=address,undefined` — Expected: `test_inet: ok`.
- [ ] **Step 5: Commit.**

### Task 2: AF_UNIX sockets

**Files:** Create `kernel/linux/lx_sock.c`, `kernel/linux/lx_sock.h`, `tests/linux/unix_test.c`. Modify `lx.h` (LX_FD_SOCK, errnos), `lx_pipe.c` (object dispatch), `lx_sys_file.c` (fcntl, fstat), `lx_sys_proc.c` (ioctl FIONREAD/FIONBIO; old stub goes), `lx_fs_tmp.c` + `lx_vfs.h` (`mknod` op for LX_NT_SOCK), `lx_fs_synth.c` (`/proc/<pid>/fd` shows `socket:[n]`), the syscall table, `lx_proc.c` (`lx_run_end` purges), `expect.txt`.

**Interfaces — Produces:** `lx_sock_t` (`refs` memory, `users` fd entries, `nonblock`, `wq`); syscalls 41–55, 288, 299, 307; `lx_sock_hold/release/poll/read/write/unread`; `lx_sock_purge()`.

- [ ] **Step 1: Write `unix_test.c`:** `pair_stream`, `pair_dgram`, `pair_seqpacket` (boundaries, MSG_TRUNC, MSG_PEEK), `path_server` (bind makes a socket node, connect, accept, EADDRINUSE on rebind, ECONNREFUSED after close), `abstract`, `rights` (pass a pipe end and a file; use after the sender closes; CLOEXEC flag; MSG_CTRUNC closes what does not fit), `creds` (SCM_CREDENTIALS, SO_PEERCRED), `eof_epipe` (EOF, EPIPE, SIGPIPE, MSG_NOSIGNAL), `nonblock_shared` (F_SETFL on a dup shows on both), `poll_ready`, `blocking` (fork; reader waits for writer), `timeouts` (SO_RCVTIMEO), `perm` (another user's 0600 socket: EACCES), `inflight` (a socket sent over itself; 200-deep chain of sockets in flight, then exit).
- [ ] **Step 2: Run** the selftest — Expected: unix_test fails at its first `socketpair` (EAFNOSUPPORT / ENOSYS).
- [ ] **Step 3: Implement.** Queues of messages with data, credentials and held fd entries. Closing a socket drains iteratively through one pending list, never by recursion.
- [ ] **Step 4: Run** `check.sh` — Expected: `unix_test: exit 0`, all other results unchanged, leak loop (now including unix_test) flat.
- [ ] **Step 5: Commit.**

### Task 3: epoll that event loops can rely on

**Files:** Modify `lx_poll.c`, `lx.h` (waitq gains `gen`, `id`), `lx_pipe.c`. Create `tests/linux/epoll_test.c`.

- [ ] **Step 1: Write `epoll_test.c`:** `edge` (EPOLLET reports once per arrival, again on new data, and never spins on EPOLLOUT), `level`, `oneshot_rearm`, `epoll_fd_reuse` (close + new socket with the same number: not reported, ADD succeeds), `rdhup`, `many` (200 sockets).
- [ ] **Step 2: Run** — Expected: `edge` and `epoll_fd_reuse` fail.
- [ ] **Step 3: Implement:** every wake bumps the queue's `gen`; an edge-triggered item reports when `gen` moved since its last report; items remember the object's `id` and drop when the fd now holds another object.
- [ ] **Step 4: Run** `check.sh` — Expected: green. **Step 5: Commit.**

### Task 4: AF_INET sockets on the real network

**Files:** Create `net/inet_glue.c`, `tests/linux/inet_test.c`, `qa/linux/netserver.py`. Modify `net/net.c` (dispatch to the engine, pump in `net_poll`, network task sleeps 4 ms while the engine has wire endpoints), `drivers/net/e1000.c` (RX ring 256), `lx_sock.c`, `qa/linux/run.sh` (starts and stops `netserver.py`).

**Interfaces — Produces:** `inet_kick()` (loop pump, then the wire if the network is free), `inet_pump_wire()` (network lock held).

- [ ] **Step 1: Write `inet_test.c`:** loopback `tcp_loop` (1 MiB, two processes), `udp_loop`, `refused`, `nonblock_connect` (EINPROGRESS, POLLOUT, SO_ERROR), `sockopts`, `unreachable` (bounded by a timeout), then against `netserver.py` at 10.0.2.2: `host_echo` (1 MiB echoed, equal), `host_parallel` (32 connections, 256 KiB each, equal, all done in 20 s), `host_udp`. `netserver.py` serves TCP echo, a seeded byte stream, UDP echo, and HTTPS with a certificate made per run.
- [ ] **Step 2: Run** — Expected: fails at `socket(AF_INET)`.
- [ ] **Step 3: Implement.** Blocking calls wait on the socket's queue in 20 ms slices and kick the network each time.
- [ ] **Step 4: Run** `check.sh` and the host suite — Expected: green.
- [ ] **Step 5: Commit.**

### Task 5: Debian curl over https

**Files:** Modify `tools/linux-root/packages.txt` (+ `curl`), `packages.lock`, `build.sh` (CA bundle from the ca-certificates package, as its postinst does), overlay `etc/nsswitch.conf`; `lx_run.c` selftest rows; `expect.txt`; `gui/fassoc.c` QA terminal command; the spec's phase 4 line.

- [ ] **Step 1: Add selftest rows:** `curl-https` (`curl -sS --cacert /careos/System/linux/x_ca.pem https://10.0.2.2:18443/hello` prints `hello over tls`), `curl-badca` (same without `--cacert`: exit 60), `curl-dns` (`curl -sS -o /dev/null -w %{http_code} https://example.com` prints 200; reported, but judged only when the QA host itself is online), `py-net` (python `urllib` over the local https), `slow_reader` (`curl --limit-rate`-paced download, bytes equal).
- [ ] **Step 2: Run** — Expected: `curl` not found.
- [ ] **Step 3: Rebuild the image,** then add whatever syscalls the unimplemented count names.
- [ ] **Step 4: Run** `check.sh`, the host suite, a Weave page load in the same boot (native network unharmed), and a terminal screenshot of `linux curl https://example.com`.
- [ ] **Step 5: Mark phase 4 done in the spec; commit.**
