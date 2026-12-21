/* CareOS kernel/linux/lx_run.c -- `linux <program> [args...]` in the terminal,
 * and the boot selftest (LINUX_SELFTEST=1). Phase 1 runs a Linux program the
 * way `native run` runs a CareOS one: stdin is a string, stdout/stderr are
 * captured, and the caller waits (30 s at most). */
#include "lx.h"
#include "native.h"

void syscall_ui_cleanup(int tid);
#define LX_RUN_BUDGET_MS 30000u

static bool s_running;

/* Bare names live in /System/linux. The absolute path becomes the program's
 * /proc/self/exe, which glibc requires to start with '/'. */
static fs_node_t *resolve(const char *path, char *full) {
    if (path[0] == '/') kstrncpy(full, path, FS_PATH_MAX - 1);
    else if (kstrlen(path) + 15 < FS_PATH_MAX) ksprintf(full, "/System/linux/%s", path);
    else return 0;
    full[FS_PATH_MAX - 1] = 0;
    return vfs_resolve_path(full);
}

int linux_run(const char *name, int argc, char **argv, const char *input, char *out, u32 cap) {
    if (out && cap) out[0] = '\0';
    if (s_running) return -1000;
    static char path[FS_PATH_MAX];
    fs_node_t *f = resolve(name, path);
    if (!f) return LX_E_NOTELF - 1000;
    static const char *const envp[] = { "HOME=/", "PATH=/System/linux", "TERM=dumb", "LANG=C.UTF-8", 0 };
    const char *av[33];
    int n = 0;
    for (; n < argc && n < 32; n++) av[n] = argv[n];
    av[n] = 0;
    s_running = true;
    u64 fl; __asm__ volatile ("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    int tid = lx_exec_vfs(f, path, av, envp, (int)user_current_uid());
    if (tid >= 0) syscall_prepare(tid, input ? input : "", out, cap, "");
    if (fl & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (tid < 0) { s_running = false; return tid - 1000; }

    u32 start = timer_ms();
    bool timed_out = false;
    while (!task_has_exited(tid)) {
        if (timer_ms() - start >= LX_RUN_BUDGET_MS) { task_kill(tid); timed_out = true; break; }
        task_yield();
    }
    int rc = timed_out ? 124 : task_exit_status(tid);
    syscall_ui_cleanup(tid);
    task_reap(tid);
    s_running = false;
    return rc;
}

static void append(char *out, u32 cap, const char *s) {
    u32 n = (u32)kstrlen(out);
    while (*s && n + 1 < cap) out[n++] = *s++;
    out[n] = '\0';
}

void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap) {
    (void)cwd;
    if (argc < 2) { kstrncpy(out, "usage: linux <program> [args...]\n", cap - 1); return; }
    char buf[4096];
    int rc = linux_run(argv[1], argc - 1, argv + 1, "", buf, sizeof buf);
    out[0] = '\0';
    if (rc <= -1000) {
        append(out, cap, "linux: "); append(out, cap, argv[1]); append(out, cap, ": ");
        append(out, cap, rc == -1000 ? "another Linux program is running" : lx_exec_error(rc + 1000));
        append(out, cap, "\n");
        return;
    }
    append(out, cap, buf);
    if (rc) { char t[32]; ksprintf(t, "[exit %d]\n", rc); append(out, cap, t); }
}

#ifdef CAREOS_LINUX_SELFTEST
static void report(const char *name, int rc, const char *out) {
    char t[96]; ksprintf(t, "[linux-test] %s: exit %d\n", name, rc); serial_write(t);
    const char *p = out;
    while (*p) {
        serial_write("[linux-test]   ");
        while (*p && *p != '\n') { char c[2] = {*p++, 0}; serial_write(c); }
        serial_write("\n");
        if (*p) p++;
    }
}
#endif

void linux_selftest(void) {
#ifdef CAREOS_LINUX_SELFTEST
    static char out[4096];
    fs_node_t *dir = vfs_resolve_path("/System/linux");
    serial_write("[linux-test] starting\n");
    for (u32 i = 0; dir && i < dir->child_count; i++) {
        fs_node_t *c = dir->children[i];
        if (!c || c->type != FS_FILE) continue;
        if (!kstrncmp(c->name, "x_", 2) || !kstrcmp(c->name, "busybox")) continue;
        char path[FS_PATH_MAX]; ksprintf(path, "/System/linux/%s", c->name);
        char *argv[1] = { path };
        int rc = linux_run(path, 1, argv, "abc\n", out, sizeof out);
        report(c->name, rc, out);
    }
    if (vfs_resolve_path("/System/linux/busybox")) {   /* a real-world program: busybox applets */
        static const struct { const char *name, *input; int argc; const char *argv[4]; } bb[] = {
            { "bb-echo", "",          3, { "busybox", "echo", "hi" } },
            { "bb-ls",   "",          3, { "busybox", "ls", "/System" } },
            { "bb-cat",  "",          3, { "busybox", "cat", "/System/install-native.cl" } },
            { "bb-sh",   "",          4, { "busybox", "sh", "-c", "echo a; pwd; echo $((2+3))" } },
            { "bb-wc",   "1\n2\n3\n", 3, { "busybox", "wc", "-l" } },
        };
        for (u32 i = 0; i < sizeof bb / sizeof bb[0]; i++) {
            char *argv[4];
            for (int k = 0; k < bb[i].argc; k++) argv[k] = (char *)bb[i].argv[k];
            int rc = linux_run("busybox", bb[i].argc, argv, bb[i].input, out, sizeof out);
            report(bb[i].name, rc, out);
        }
    }
    {   /* frames must come back after many runs (paging_free_dir of PML4 1..255) */
        char *argv[1] = { (char *)"/System/linux/x_leak" };
        u32 before = pmm_free_count();
        for (int i = 0; i < 50; i++) linux_run(argv[0], 1, argv, "", out, sizeof out);
        u32 after = pmm_free_count();
        char t[80]; ksprintf(t, "[linux-test] leak: %u %u\n", before, after); serial_write(t);
    }
    int rc = native_run("/System/apps/hello", "", out, sizeof out);
    report("native-hello", rc, out);
    serial_write("[linux-test] done\n");
#endif
}
