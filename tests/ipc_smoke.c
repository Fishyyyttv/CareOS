/* IPC boot self-test. Runs only with the GRUB command line "ipc-selftest".
 * Exercises pipes, message queues, local sockets, shared memory, the event
 * bus and signals through the kernel-level API, including blocking hand-offs
 * between two kernel tasks and timeouts. Results go to the serial port. */
#include "ipc.h"

static bool g_req;
void ipc_note_cmdline(const char *cmd) {
    if (!kstrncmp(cmd, "ipc-selftest", 12)) g_req = true;
}
bool ipc_test_requested(void) { return g_req; }

static int g_fail;
static void expect(bool ok, const char *name) {
    serial_write(ok ? "[ipc-test] PASS " : "[ipc-test] FAIL ");
    serial_write(name); serial_write("\n");
    if (!ok) g_fail++;
}

/* helper task: writes into a pipe / queue / socket after a delay */
static int g_pipe, g_q;
static volatile int g_helper_done;
static void helper_task(void) {
    u32 t0 = timer_ms();
    while (timer_ms() - t0 < 60) task_yield();
    ipc_pipe_write(g_pipe, "hello", 5, IPC_FOREVER);
    ipc_msg_t m; kmemset(&m, 0, sizeof m); m.type = 7; m.len = 3; kmemcpy(m.data, "abc", 3);
    ipc_mq_send(g_q, &m, IPC_FOREVER);
    int c = ipc_sock_connect("selftest.sock", 1000);
    if (c >= 0) { ipc_sock_write(c, "ping", 4, IPC_FOREVER); ipc_sock_unref(c); }
    g_helper_done = 1;
    task_exit();
}

static void selftest_body(void) {
    char buf[64];
    serial_write("[ipc-test] starting\n");

    /* pipes */
    int p = ipc_pipe_new();
    expect(p >= 0, "pipe create");
    expect(ipc_pipe_read(p, buf, 8, 0) == -IPC_EAGAIN, "empty pipe poll -> EAGAIN");
    expect(ipc_pipe_write(p, "abcdef", 6, 0) == 6, "pipe write");
    expect(ipc_pipe_read(p, buf, 4, 0) == 4 && !kstrncmp(buf, "abcd", 4), "pipe read partial");
    ipc_pipe_read(p, buf, 8, 0);   /* drain */
    u32 t0 = timer_ms();
    expect(ipc_pipe_read(p, buf, 8, 50) == -IPC_ETIMEDOUT && timer_ms() - t0 >= 45, "empty pipe timeout");
    ipc_pipe_end_close(p, true);
    expect(ipc_pipe_read(p, buf, 8, 0) == 0, "EOF after writer closed");
    ipc_pipe_end_close(p, false);

    int p2 = ipc_pipe_new();
    ipc_pipe_end_close(p2, false);
    expect(ipc_pipe_write(p2, "x", 1, 0) == -IPC_EPIPE, "write to readerless pipe -> EPIPE");
    ipc_pipe_end_close(p2, true);

    int p3 = ipc_pipe_new();
    static char big[8192]; kmemset(big, 'z', sizeof big);
    int w = ipc_pipe_write(p3, big, sizeof big, 0);
    expect(w > 0 && w < (int)sizeof big, "pipe capacity bounded");
    expect(ipc_pipe_write(p3, big, 1, 0) == -IPC_EAGAIN, "full pipe -> EAGAIN");
    ipc_pipe_end_close(p3, true); ipc_pipe_end_close(p3, false);

    /* message queues */
    int q = ipc_mq_open("selftest.q", true);
    expect(q >= 0, "mq create");
    ipc_msg_t m, o; kmemset(&m, 0, sizeof m);
    m.type = 1; m.len = 2; kmemcpy(m.data, "aa", 2);
    expect(ipc_mq_send(q, &m, 0) == 0, "mq send type 1");
    m.type = 2; kmemcpy(m.data, "bb", 2);
    expect(ipc_mq_send(q, &m, 0) == 0, "mq send type 2");
    expect(ipc_mq_recv(q, &o, 2, 0) == 2 && o.type == 2 && o.data[0] == 'b', "mq typed receive skips older");
    expect(ipc_mq_recv(q, &o, 0, 0) == 2 && o.type == 1, "mq FIFO receive");
    expect(ipc_mq_recv(q, &o, 0, 0) == -IPC_EAGAIN, "empty mq poll");
    int sent = 0; while (ipc_mq_send(q, &m, 0) == 0) sent++;
    expect(sent == 16, "mq bounded at 16");
    expect(ipc_mq_open("selftest.q", false) >= 0, "mq open existing");
    expect(ipc_mq_open("nope.q", false) < 0, "mq open missing fails");
    ipc_mq_close(q); ipc_mq_close(q);
    expect(ipc_mq_unlink("selftest.q") == 0, "mq unlink");

    /* sockets */
    int a, b;
    expect(ipc_sock_pair(&a, &b) == 0, "socketpair");
    expect(ipc_sock_write(a, "hi", 2, 0) == 2 && ipc_sock_read(b, buf, 8, 0) == 2 && buf[0] == 'h', "socketpair a->b");
    expect(ipc_sock_write(b, "yo", 2, 0) == 2 && ipc_sock_read(a, buf, 8, 0) == 2 && buf[0] == 'y', "socketpair b->a");
    ipc_sock_unref(a);
    expect(ipc_sock_read(b, buf, 8, 0) == 0, "socket EOF after peer closed");
    ipc_sock_unref(b);
    expect(ipc_sock_connect("selftest.none", 0) == -IPC_ECONNREFUSED, "connect to unbound -> ECONNREFUSED");

    int srv = ipc_sock_new();
    expect(ipc_sock_bind(srv, "selftest.sock") == 0 && ipc_sock_listen(srv) == 0, "bind+listen");
    int dup = ipc_sock_new();
    expect(ipc_sock_bind(dup, "selftest.sock") == -IPC_EADDRINUSE, "duplicate bind -> EADDRINUSE");
    ipc_sock_unref(dup);

    /* shared memory */
    int s1 = ipc_shm_open("selftest.shm", 2);
    expect(s1 >= 0, "shm create");
    expect(ipc_shm_open("selftest.shm", 0) == s1, "shm open existing returns same id");
    u8 *k = (u8 *)ipc_shm_kptr(s1);
    expect(k != NULL, "shm kernel pointer");
    if (k) { k[0] = 0x5a; k[4096] = 0xa5; expect(k[0] == 0x5a && k[4096] == 0xa5, "shm two pages writable"); }
    ipc_shm_unlink("selftest.shm");

    /* event bus */
    int sub = ipc_bus_subscribe("app.*");
    int sub2 = ipc_bus_subscribe("app.exact");
    expect(sub >= 0 && sub2 >= 0, "bus subscribe");
    expect(ipc_bus_publish("app.exact", "x1", 2) == 2, "publish reaches wildcard + exact");
    expect(ipc_bus_publish("app.other", "x2", 2) == 1, "publish reaches wildcard only");
    expect(ipc_bus_publish("zzz", "x3", 2) == 0, "publish with no subscriber");
    ipc_event_t ev;
    expect(ipc_bus_recv(sub, &ev, 0) == 2 && !kstrncmp(ev.topic, "app.exact", 9) && ev.len == 2, "bus receive in order");
    expect(ipc_bus_recv(sub, &ev, 0) == 2 && !kstrncmp(ev.topic, "app.other", 9), "bus receive second");
    expect(ipc_bus_recv(sub, &ev, 0) == -IPC_EAGAIN, "bus empty poll");
    expect(ipc_bus_recv(sub, &ev, 30) == -IPC_ETIMEDOUT, "bus receive timeout");
    ipc_bus_unsubscribe(sub); ipc_bus_unsubscribe(sub2);
    expect(ipc_bus_publish("app.exact", "x", 1) == 0, "no delivery after unsubscribe");

    /* signals on self */
    int self = task_self_index();
    expect(ipc_kill(self + 1, SIGUSR1) == 0, "kill SIGUSR1 to self");
    expect(ipc_sigwait(1u << SIGUSR1, 0) == SIGUSR1, "sigwait returns pending signal");
    expect(ipc_sigwait(1u << SIGUSR1, 20) == -IPC_ETIMEDOUT, "sigwait timeout when none pending");
    expect(ipc_kill(9999, SIGUSR1) < 0, "kill bad pid fails");

    /* blocking hand-off from a helper kernel task */
    g_pipe = ipc_pipe_new(); g_q = ipc_mq_open("selftest.q2", true);
    int tid = task_create("ipc-helper", helper_task);
    expect(tid > 0, "helper task created");
    t0 = timer_ms();
    expect(ipc_pipe_read(g_pipe, buf, 8, 2000) == 5 && !kstrncmp(buf, "hello", 5), "blocking pipe read woken by writer");
    expect(timer_ms() - t0 >= 40, "reader actually blocked");
    expect(ipc_mq_recv(g_q, &o, 7, 2000) == 3, "blocking mq receive");
    int c = ipc_sock_accept(srv, 2000);
    expect(c >= 0, "blocking accept");
    if (c >= 0) {
        expect(ipc_sock_read(c, buf, 8, 2000) == 4 && !kstrncmp(buf, "ping", 4), "socket data from connecting task");
        ipc_sock_unref(c);
    }
    t0 = timer_ms(); while (!g_helper_done && timer_ms() - t0 < 1000) task_yield();
    expect(g_helper_done, "helper finished");
    ipc_sock_unref(srv);
    ipc_pipe_end_close(g_pipe, true); ipc_pipe_end_close(g_pipe, false);
    ipc_mq_close(g_q); ipc_mq_unlink("selftest.q2");

    expect(ipc_stat(0) == 0 && ipc_stat(2) == 0 && ipc_stat(3) == 0 && ipc_stat(4) == 0, "no leaked objects");

    serial_write(g_fail ? "[ipc-test] FAILED\n" : "[ipc-test] ALL PASSED\n");
    outl(0xf4, g_fail ? 1 : 0);
    for (;;) __asm__ volatile("cli; hlt");
}

/* Must run as a real task: blocking waits need a task slot > 0. */
void ipc_selftest(void) {
    if (task_create("ipc-selftest", selftest_body) <= 0) {
        serial_write("[ipc-test] FAIL cannot create test task\n");
        outl(0xf4, 1);
    }
    for (;;) task_yield();
}
