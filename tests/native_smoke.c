/* Only runs with the explicit native-selftest GRUB command line. */
#include "native.h"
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
void native_selftest(void) {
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
    expect(native_run("/System/apps/crash", "", output, sizeof output) == 142, "user page fault contained");
    expect(native_run("/System/apps/invalid", "", output, sizeof output) == 134, "invalid opcode contained");
    expect(native_run("/System/apps/spin", "", output, sizeof output) == 124, "run timeout");
    expect(native_run("sdkhello", "", output, sizeof output) == 0, "run after crash and timeout");
    expect(native_remove("sdkhello") == 0 &&
           native_run("sdkhello", "", output, sizeof output) == -1, "uninstall");
    expect(native_install("/System/apps/hello", "persisthello") == 0, "install for reboot");
    serial_write("[native-test] ALL PASSED\n");
    outl(0xf4, 0);
    for (;;) __asm__ volatile("cli; hlt");
}
