/* Only runs with the explicit native-selftest GRUB command line. */
#include "native.h"
#include "crash.h"
#include "ipc.h"
extern bool native_test_requested(void);
static bool contains(const char *s, const char *needle) {
    for (; *s; s++) if (!kstrncmp(s, needle, kstrlen(needle))) return true;
    return false;
}
static void expect(bool ok, const char *name) {
    serial_write(ok ? "[native-test] PASS " : "[native-test] FAIL ");
    serial_write(name); serial_write("\n");
    if (!ok) { outl(0xf4, 1); for (;;) __asm__ volatile("cli; hlt"); }
}
static void crash_expect(const char *app, int sig, u32 vec) {
    crash_info_t ci;
    bool ok = crash_log_get(0, &ci) && ci.exit_signal == sig && ci.vector == vec &&
              ci.exit_code == 128 + sig && !ci.kernel_mode && !kstrcmp(ci.name, app);
    serial_write("[native-test] crash record for "); serial_write(app); serial_write("\n");
    expect(ok, "crash reason recorded (signal/vector/status)");
}
void native_selftest(void) {
    if (ipc_test_requested()) {   /* GRUB cmdline "ipc-selftest": IPC suite only */
        expect(user_login("user", "CareOS123") == 0, "test account login");
        ipc_selftest();
    }
    if (!native_test_requested()) return;
    serial_write("[native-test] starting\n");
    expect(user_login("user", "CareOS123") == 0, "test account login");
    char output[4096];
    if (vfs_resolve_path("/home/user/bin/persisthello")) {
        expect(native_run("persisthello", "", output, sizeof output) == 0 &&
               contains(output, "separately compiled"), "installed ELF survives reboot");
        serial_write("[native-test] PERSISTENCE PASSED\n");
        outl(0xf4, 0);
        for (;;) __asm__ volatile("cli; hlt");
    }
    expect(native_run("/System/apps/hello", "", output, sizeof output) == 0 &&
           contains(output, "separately compiled"), "ELF output and exit");
    expect(native_run("/System/apps/wc", "one two\nthree\n", output, sizeof output) == 0 &&
           contains(output, "2 lines, 3 words, 14 bytes"), "stdin word count");
    const char *script =
        "var installed = app_install(\"/System/apps/hello\", \"sdkhello\");\n"
        "print installed; print app_run(\"sdkhello\");\n";
    expect(care_lang_exec_buf(script, kstrlen(script), output, sizeof output) == 0 &&
           contains(output, "separately compiled"), "Care Language install and launch");
    expect(native_install("/System/apps/hello", "sdkhello") == -8, "duplicate install refused");
    expect(native_install("/System/apps/hello", "../bad") == -1, "install path traversal refused");
    expect(native_run("/etc/motd", "", output, sizeof output) < 0, "non-executable refused");
    for (u32 i = 0; i < 48; i++)
        expect(native_run("sdkhello", "", output, sizeof output) == 0, "repeat launch/reap");
    int check_status = native_run("/System/apps/check", "", output, sizeof output);
    char status_text[16]; kitoa(check_status, status_text, 10);
    serial_write("[native-test] ABI check exit: "); serial_write(status_text); serial_write("\n");
    expect(check_status == 37 &&
           contains(output, "ABI checks passed"), "file IO, bad pointers, BSS and exit status");
    /* -- crash isolation: exit status is 128+signal; reason recorded; parent
     *    (this task) gets SIGCHLD; memory/fds are reclaimed. */
    (void)task_consume_sigchld();
    expect(native_run("/System/apps/crash", "", output, sizeof output) == 139, "user page fault contained (SIGSEGV)");
    crash_expect("crash", CRASH_SIGSEGV, 14);
    expect(task_consume_sigchld(), "parent notified (SIGCHLD) after crash");
    expect(native_run("/System/apps/invalid", "", output, sizeof output) == 132, "invalid opcode contained (SIGILL)");
    crash_expect("invalid", CRASH_SIGILL, 6);
    expect(native_run("/System/apps/divzero", "", output, sizeof output) == 136, "divide by zero contained (SIGFPE)");
    crash_expect("divzero", CRASH_SIGFPE, 0);
    expect(native_run("/System/apps/gpf", "", output, sizeof output) == 139, "privileged insn #GP contained");
    crash_expect("gpf", CRASH_SIGSEGV, 13);
    expect(native_run("/System/apps/stackovf", "", output, sizeof output) == 139, "user stack overflow contained");
    expect(native_run("/System/apps/kwrite", "", output, sizeof output) == 139, "ring-3 write to kernel page refused");
    crash_expect("kwrite", CRASH_SIGSEGV, 14);
    {
        /* Leak check: crash a process holding open fds; heap and frames must
         * return to their pre-launch level. */
        u32 frames0 = pmm_free_count(), heap0 = (u32)kmem_used();
        expect(native_run("/System/apps/fdleak", "", output, sizeof output) == 139, "crash with open fds contained");
        expect(pmm_free_count() == frames0, "no physical frames leaked by crash");
        expect((u32)kmem_used() == heap0, "no kernel heap leaked by crash");
        expect(crash_log_total() >= 7, "crash log recorded");
    }
#ifdef CAREOS_CRASH_TEST
    expect(native_run("/System/apps/kfault0", "", output, sizeof output) == 139, "kernel #GP in syscall kills only the task");
    { crash_info_t ci; expect(crash_log_get(0, &ci) && ci.kernel_mode && ci.vector == 13, "kernel fault flagged as ring-0"); }
    expect(native_run("/System/apps/kfault1", "", output, sizeof output) == 139, "kernel #PF in syscall kills only the task");
    { crash_info_t ci; expect(crash_log_get(0, &ci) && ci.kernel_mode && ci.vector == 14, "kernel #PF flagged as ring-0"); }
#endif
    serial_write("[native-test] crash isolation checks done\n");
    expect(native_run("/System/apps/spin", "", output, sizeof output) == 124, "run timeout");
    expect(native_run("sdkhello", "", output, sizeof output) == 0, "run after crash and timeout");
    expect(native_remove("sdkhello") == 0 &&
           native_run("sdkhello", "", output, sizeof output) == -1, "uninstall");
    expect(native_install("/System/apps/hello", "persisthello") == 0, "install for reboot");
    serial_write("[native-test] ALL PASSED\n");
    outl(0xf4, 0);
    for (;;) __asm__ volatile("cli; hlt");
}
