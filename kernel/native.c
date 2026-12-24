#include "native.h"
#include "elf_image.h"
#include "ipc.h"
#include "../gui/shellext.h"
void syscall_ui_cleanup(int tid);

static bool running;
static bool boot_test;
bool native_test_requested(void) { return boot_test; }

static bool valid_name(const char *s) {
    u32 n = 0;
    if (!s || !s[0]) return false;
    for (; s[n]; n++) {
        char c = s[n];
        if (n >= 31 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}
static bool home_path(char *path) {
    if (!user_session_active()) return false;
    const char *name = user_current_name();
    if (!name || !*name || kstrlen(name) > 32) return false;
    /* /home is the VFS's persistent subtree, including native apps for root. */
    kstrcpy(path, "/home/"); kstrcat(path, name);
    fs_node_t *home = vfs_resolve_path(path);
    if (!home) {
        fs_node_t *parent = vfs_resolve_path("/home");
        if (parent) home = vfs_mkdir(parent, name);
    }
    return home && home->type == FS_DIR;
}
static fs_node_t *resolve_app(const char *name) {
    if (!name) return NULL;
    if (name[0] == '/') return vfs_resolve_path(name);
    char path[128];
    if (!valid_name(name) || !home_path(path)) return NULL;
    kstrcat(path, "/bin/"); kstrcat(path, name);
    return vfs_resolve_path(path);
}
const char *native_error(int code) {
    switch (code) {
    case -1: return "File not found or invalid name";
    case -2: return "Not a CareOS ABI v1 executable; rebuild its source with the SDK";
    case -3: return "Malformed or unsupported ELF executable";
    case -4: return "Not enough memory or process slots";
    case -5: return "A native program is already running";
    case -6: return "No home directory for the current account";
    case -7: return "Could not save the installed executable";
    case -8: return "That name is already installed; uninstall it first";
    default: return "Native program failed";
    }
}
static int check_app(fs_node_t *f) {
    if (!vfs_load(f)) return -1;
    int rc = elf_image_validate(f->data, f->size, true);
    return rc == -2 ? -2 : rc ? -3 : 0;
}

int native_install(const char *source, const char *name) {
    if (!valid_name(name)) return -1;
    fs_node_t *src = vfs_resolve_path(source);
    int rc = check_app(src);
    if (rc) return rc;
    char path[64];
    if (!home_path(path)) return -6;
    fs_node_t *home = vfs_resolve_path(path);
    fs_node_t *bin = vfs_find(home, "bin");
    if (!bin) bin = vfs_mkdir(home, "bin");
    if (!bin || bin->type != FS_DIR) return -7;
    if (vfs_find(bin, name)) return -8;
    fs_node_t *dst = vfs_mkfile(bin, name);
    if (!dst) return -7;
    if (!vfs_load(src) || vfs_write(dst, (const char *)src->data, src->size) != (int)src->size) {
        vfs_delete(dst); return -7;
    }
    return 0;
}
int native_remove(const char *name) {
    if (!valid_name(name)) return -1;
    fs_node_t *f = resolve_app(name);
    if (!f || f->type != FS_FILE) return -1;
    return vfs_delete(f) == 0 ? 0 : -7;
}

int native_run(const char *path_or_name, const char *input, char *out, u32 cap) {
    if (out && cap) out[0] = '\0';
    if (running) return -5;
    fs_node_t *f = resolve_app(path_or_name);
    int rc = check_app(f);
    if (rc) return rc;
    char home[64] = {0};
    home_path(home);
    u64 flags;
    __asm__ volatile ("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
    running = true;
    int tid = elf_load_user(f, f->name, (int)user_current_uid());
    if (tid >= 0) syscall_prepare(tid, input, out, cap, home);
    if (flags & 0x200) __asm__ volatile ("sti" ::: "memory");
    if (tid < 0) { running = false; return -4; }

    u32 start = timer_ms();
    u32 dlg0 = dialog_wait_ms_total();
    while (!task_has_exited(tid)) {
        if (timer_ms() - start - (dialog_wait_ms_total() - dlg0) >= 5000) { task_kill(tid); break; }
        task_yield();
    }
    rc = timer_ms() - start - (dialog_wait_ms_total() - dlg0) >= 5000 ? 124 : task_exit_status(tid);
    syscall_ui_cleanup(tid);
    task_reap(tid);
    running = false;
    return rc;
}

/* Modules are copied before paging_init can allocate over the bootloader's
 * module pages. The files remain separate from the kernel ELF on the ISO. */
/* Linux guest programs (Linux layer, phase 1): any x86-64 ELF64, no CARE
 * stamp required, written to /System/linux/<name>. */
/* careos-linux:lib/<name>: a shared library for /System/linux/lib (dots allowed, no "..") */
static bool valid_lib_name(const char *s) {
    u32 n = 0;
    if (!s || !s[0] || s[0] == '.') return false;
    for (; s[n]; n++) {
        char c = s[n];
        if (n >= 63 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                         c == '-' || c == '_' || c == '.' || c == '+')) return false;
    }
    return true;
}

static void native_import_linux(const char *name, const u8 *data, u32 bytes, fs_node_t *sys) {
    if (bytes < 16 || bytes > FS_FILE_MAX_BYTES) return;
    bool plain = false, script = data[0] == '#' && data[1] == '!';      /* tools/linux-tools, care-apps */
#ifdef CAREOS_LINUX_SELFTEST
    plain = !kstrcmp(name, "x_ca");                  /* the test server's certificate, not a program */
#endif
    if (!plain && !script && (bytes < 64 || data[0] != 127 || data[1] != 'E' || data[2] != 'L' || data[3] != 'F' ||
        data[4] != 2 || data[5] != 1 || data[18] != 62 || data[19] != 0)) return;
    fs_node_t *dir = vfs_find(sys, "linux");
    if (!dir) dir = vfs_mkdir(sys, "linux");
    if (!dir) return;
    if (!plain && vfs_dir_full(dir)) {
        dir = vfs_find(sys, "linux2");
        if (!dir) dir = vfs_mkdir(sys, "linux2");
        if (!dir) return;
    }
    if (!kstrncmp(name, "lib/", 4)) {
        name += 4;
        fs_node_t *lib = vfs_find(dir, "lib");
        if (!lib) lib = vfs_mkdir(dir, "lib");
        if (!lib) return;
        dir = lib;
    }
    fs_node_t *file = vfs_mkfile(dir, name);
    if (file) file->permissions = plain ? 0644 : 0755;              /* programs: executable by everyone */
    if (file && vfs_write(file, (const char *)data, bytes) == (int)bytes) {
        serial_write("[linux] imported "); serial_write(name); serial_write("\n");
    }
}

void native_boot_import(u64 mbi) {
    if (!mbi) return;
    u32 total = *(const u32 *)(uintptr_t)mbi;
    fs_node_t *sys = vfs_find(vfs_root(), "System");
    if (!sys) sys = vfs_mkdir(vfs_root(), "System");
    fs_node_t *apps = sys ? vfs_find(sys, "apps") : NULL;
    if (!apps && sys) apps = vfs_mkdir(sys, "apps");
    if (!apps) return;
    for (u32 off = 8; off + 8 <= total;) {
        const u32 *tag = (const u32 *)(uintptr_t)(mbi + off);
        u32 type = tag[0], size = tag[1];
        if (!type || size < 8 || size > total - off) break;
        if (type == 1 && size > 8) {
            const char *cmd = (const char *)(tag + 2);
            ipc_note_cmdline(cmd);
            if (size >= 24 && !kstrncmp(cmd, "native-selftest", 15)) boot_test = true;
        }
        if (type == 3 && size > 16 && tag[3] >= tag[2] && tag[3] - tag[2] <= ELF_IMAGE_LIMIT) {
            const char *label = (const char *)(tag + 4);
            u32 len = 0;
            while (len < size - 16 && label[len]) len++;
            if (len < size - 16 && len > 13 && !kstrncmp(label, "careos-linux:", 13) &&
                (valid_name(label + 13) || (!kstrncmp(label + 13, "lib/", 4) && valid_lib_name(label + 17))))
                native_import_linux(label + 13, (const u8 *)(uintptr_t)tag[2], tag[3] - tag[2], sys);
            else if (len < size - 16 && len > 11 && !kstrncmp(label, "careos-app:", 11) && valid_name(label + 11)) {
                const void *data = (const void *)(uintptr_t)tag[2];
                u32 bytes = tag[3] - tag[2];
                if (elf_image_validate(data, bytes, true) == 0) {
                    fs_node_t *file = vfs_mkfile(apps, label + 11);
                    if (file && vfs_write(file, data, bytes) == (int)bytes) {
                        serial_write("[native] imported "); serial_write(label + 11); serial_write("\n");
                    }
                }
            }
        }
        off += (size + 7u) & ~7u;
    }
    const char *script =
        "// Install separate ELF programs without a .care package.\n"
        "print app_install(\"/System/apps/hello\", \"hello\");\n"
        "print app_install(\"/System/apps/wc\", \"wc\");\n"
        "print app_run(\"hello\");\n"
        "print app_run(\"wc\", \"Hello from Care Language!\\n\");\n";
    fs_node_t *demo = vfs_mkfile(sys, "install-native.cl");
    if (demo) vfs_write(demo, script, (u32)kstrlen(script));
}

static void append(char *out, u32 cap, const char *s) {
    u32 n = (u32)kstrlen(out);
    while (*s && n + 1 < cap) out[n++] = *s++;
    out[n] = '\0';
}
/* Shared by the graphical and text terminals. */
void native_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap) {
    if (!out || !cap) return;
    out[0] = '\0';
    int rc = -1;
    bool run = argc >= 3 && !kstrcmp(argv[1], "run");
    if (argc >= 2 && !kstrcmp(argv[1], "list")) {
        char home[128];
        if (home_path(home)) {
            kstrcat(home, "/bin"); fs_node_t *bin = vfs_resolve_path(home);
            if (bin) for (u32 i = 0; i < bin->child_count; i++) {
                if (!check_app(bin->children[i])) {
                    append(out, cap, bin->children[i]->name); append(out, cap, "\n");
                }
            }
        }
        if (!out[0]) append(out, cap, "No native programs installed.\n");
        return;
    }
    if (run || (argc == 4 && !kstrcmp(argv[1], "install"))) {
        const char *arg = argv[2]; char path[FS_PATH_MAX];
        fs_node_t *f = arg[0] == '/' ? vfs_resolve_path(arg) : vfs_find(cwd, arg);
        if (f) { vfs_get_path(f, path, sizeof path); arg = path; }
        if (run) {
            const char *input = "";
            if (argc == 4) {
                fs_node_t *in = argv[3][0] == '/' ? vfs_resolve_path(argv[3]) : vfs_find(cwd, argv[3]);
                if (!in || in->type != FS_FILE) { append(out, cap, "Input file not found\n"); return; }
                input = vfs_file_str(in);
            }
            rc = native_run(arg, input, out, cap);
        } else rc = native_install(arg, argv[3]);
    } else if (argc == 3 && !kstrcmp(argv[1], "remove")) rc = native_remove(argv[2]);
    else {
        append(out, cap, "native install <file> <name>\nnative run <name-or-path> [input-file]\nnative list\nnative remove <name>\nTry: care /System/install-native.cl\n");
        return;
    }
    if (rc < 0) append(out, cap, native_error(rc));
    else if (run) {
        char num[16]; kitoa(rc, num, 10);
        append(out, cap, "\nExit status: "); append(out, cap, num);
    } else append(out, cap, "Done");
    append(out, cap, "\n");
}
