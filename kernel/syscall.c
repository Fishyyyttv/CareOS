/* =============================================================================
 * CareOS - kernel/syscall.c
 * System-call interface via INT 0x80 for x86_64
 * ============================================================================= */
#include "kernel.h"
#include "native.h"
#include "ipc.h"
#include "klog.h"
#include "lowmap.h"
#include "audio_mixer.h"
#include "crash.h"
#include "../sdk/include/careos_abi.h"

/* ── File descriptor table ─────────────────────────────────────────────────── */
#define FD_MAX      32
#define FD_STDIN     0
#define FD_STDOUT    1
#define FD_STDERR    2

typedef struct {
    bool       open;
    char       path[FS_PATH_MAX];
    u32        offset;
    u32        flags;
    u8         kind;      /* IPC_K_* : pipe/socket endpoint (0 = file or stdio) */
    u8         nonblock;
    i16        obj;
} fd_entry_t;

typedef struct {
    fd_entry_t fds[FD_MAX];
    const char *input;
    u32 input_offset;
    char *output;
    u32 output_cap, output_len;
    char home[64];
    bool prepared;
} process_io_t;
static process_io_t process_io[MAX_TASKS];
static process_io_t *current_io(void) {
    u32 id = task_current()->id;
    return &process_io[id && id <= MAX_TASKS ? id - 1 : 0];
}
#define fd_table (current_io()->fds)

int syscall_fd_count(int tid) {
    int n = 0;
    if (tid < 0 || tid >= MAX_TASKS) return 0;
    for (int i = 3; i < FD_MAX; i++) if (process_io[tid].fds[i].open) n++;
    return n;
}
void syscall_release(int tid) {
    audio_release_task(tid + 1);   /* task id = slot + 1 */
    if (tid >= 0 && tid < MAX_TASKS) kmemset(&process_io[tid], 0, sizeof(process_io[tid]));
    cred_release(tid);
}
void syscall_prepare(int tid, const char *input, char *out, u32 cap, const char *home) {
    if (tid < 0 || tid >= MAX_TASKS) return;
    syscall_release(tid);
    process_io_t *p = &process_io[tid];
    p->input = input ? input : "";
    p->output = out; p->output_cap = cap;
    if (out && cap) out[0] = '\0';
    kstrncpy(p->home, home ? home : "", sizeof(p->home) - 1);
    for (u32 i = 0; i < 3; i++) p->fds[i].open = true;
    p->prepared = true;
    { u32 uid = user_current_uid(); user_t *u = (user_t *)user_get_by_uid(uid);
      cred_init_task(tid, uid, u ? u->gid : uid); }
}

static void fd_init(void) {
    kmemset(fd_table, 0, sizeof(fd_table));
    fd_table[FD_STDIN].open  = true;
    fd_table[FD_STDOUT].open = true;
    fd_table[FD_STDERR].open = true;
}

static int fd_alloc(void) {
    for (int i = 3; i < FD_MAX; i++)
        if (!fd_table[i].open) return i;
    return -1;
}

/* ── Error codes ────────────────────────────────────────────────────────────── */
#define EBADF    9
#define ENOENT   2
#define ENOMEM  12
#define EINVAL  22
#define EMFILE  24
#define EFAULT  14

/* ── User-pointer validation helpers ──────────────────────────────────────── */
/*
 * These used to be a range guess: `addr >= 0x400000 && len <= 0x3FFFFFFF - addr`.
 * That accepted every kernel address from 4MB to 1GB, so a ring-3 task could
 * hand a kernel pointer to read()/write() and get an arbitrary kernel
 * read/write primitive -- the identity map is present in every process's PML4,
 * so the kernel dereferencing it would succeed rather than fault.
 *
 * Validation is now done against the calling task's actual page tables:
 * a page is only accepted if the User bit (and the RW bit, when the kernel is
 * going to write) is set at all four levels. Because the kernel's identity map
 * omits PDE_USER, kernel addresses are rejected by construction rather than by
 * a hardcoded range that has to be kept in sync with the memory layout.
 *
 * INT 0x80 does not switch CR3, so the current task's page tables are the ones
 * live on the CPU: what we validate is exactly what the subsequent kmemcpy
 * dereferences.
 */
static bool user_range_ok(const void *ptr, u64 len, bool for_write) {
    u64 cr3 = task_current_cr3();
    /* cr3 == 0 marks a kernel task, which has no user address space and has no
     * business passing user pointers into these helpers. */
    if (cr3 == 0) return false;
    if (task_personality() == TASK_PERS_LINUX) {      /* fill or un-share the pages first; another thread's fork may share them again meanwhile */
        extern int lx_fault_in(u64 addr, u64 len, bool write);
        for (u32 tries = 0; tries < 32; tries++) {
            if (lx_fault_in((u64)ptr, len, for_write) != 0) return false;
            if (paging_user_range_ok((pde_t *)cr3, (u64)ptr, len, for_write)) return true;
        }
        return false;
    }
    return paging_user_range_ok((pde_t *)cr3, (u64)ptr, len, for_write);
}

/* lowmap.h: a program built for one address */
#define SEEN(p) low_in(task_current_cr3(), (u64)(p))

int copy_from_user(void *dst, const void *user_src, u32 len) {
    user_src = (const void *)SEEN(user_src);
    if (!user_range_ok(user_src, (u64)len, false)) return -(int)EFAULT;
    kmemcpy(dst, user_src, len);
    return 0;
}

int copy_to_user(void *user_dst, const void *src, u32 len) {
    user_dst = (void *)SEEN(user_dst);
    if (!user_range_ok(user_dst, (u64)len, true)) return -(int)EFAULT;
    kmemcpy(user_dst, src, len);
    return 0;
}

/*
 * Copy a NUL-terminated string in from user space. The length is not known up
 * front, so validate one page at a time as the scan crosses into it -- never
 * read a byte that has not been proven user-accessible first. Returns the
 * length copied, or -EFAULT for an unmapped page and -EINVAL if the string is
 * longer than the caller's buffer.
 */
static int copy_str_from_user(char *dst, const char *user_src, u32 max) {
    if (!dst || !user_src || max == 0) return -(int)EINVAL;

    user_src = (const char *)SEEN(user_src);
    u64 addr = (u64)user_src;
    u64 checked_upto = 0;   /* exclusive end of the validated region */

    for (u32 i = 0; i < max; i++) {
        u64 at = addr + i;
        if (at >= checked_upto) {
            u64 page = at & ~0xFFFULL;
            if (!user_range_ok((const void *)page, PAGE_SIZE, false))
                return -(int)EFAULT;
            checked_upto = page + PAGE_SIZE;
        }
        dst[i] = user_src[i];
        if (dst[i] == '\0') return (int)i;
    }
    return -(int)EINVAL;    /* no terminator within max */
}

/* ── Syscall implementations ───────────────────────────────────────────────── */

static i32 sys_exit(i32 status) {
    task_exit_with_status(status);
}

static i32 sys_read(u32 fd, char *buf, u32 count) {
    if (fd >= FD_MAX || !fd_table[fd].open) return -(i32)EBADF;
    if (!count) return 0;
    if (!buf) return -(i32)EINVAL;
    /* The kernel writes into buf, so demand a writable user mapping. STDIN was
     * previously exempt from validation even though it writes to buf too. */
    if (!user_range_ok(buf, count, true)) return -(i32)EFAULT;
    if (fd_table[fd].kind)   /* pipe / socket (also a redirected stdin) */
        return ipc_fd_read(fd_table[fd].kind, fd_table[fd].obj, fd_table[fd].nonblock, buf, count);

    if (fd == FD_STDIN) {
        process_io_t *p = current_io();
        if (p->prepared) {
            u32 n = 0;
            while (n < count && p->input[p->input_offset])
                buf[n++] = p->input[p->input_offset++];
            return (i32)n;
        }
        u32 n = 0;
        while (n < count) {
            while (!keyboard_haschar()) task_yield();
            char c = keyboard_getchar();
            buf[n++] = c;
            if (c == '\n') break;
        }
        return (i32)n;
    }

    if (fd <= 2 || (fd_table[fd].flags & 1)) return -(i32)EBADF;
    fs_node_t *node = vfs_resolve_path(fd_table[fd].path);
    if (!node || node->type != FS_FILE) return -(i32)EBADF;
    if (!vfs_enforce(node, ACC_R)) return -13;
    if (!vfs_load(node)) return -5;
    if (!node->data || fd_table[fd].offset >= node->size) return 0;
    u32 avail = node->size - fd_table[fd].offset;
    if (avail == 0) return 0;
    u32 n = count < avail ? count : avail;
    kmemcpy(buf, node->data + fd_table[fd].offset, n);
    fd_table[fd].offset += n;
    return (i32)n;
}

static i32 sys_write(u32 fd, const char *buf, u32 count) {
    if (fd >= FD_MAX || !fd_table[fd].open) return -(i32)EBADF;
    if (!count) return 0;
    if (!buf) return -(i32)EINVAL;
    /* Read-only access to buf is enough here, but STDOUT/STDERR must not be
     * exempt: echoing an unvalidated pointer to the terminal leaked kernel
     * memory to whoever could read the screen. */
    if (!user_range_ok(buf, count, false)) return -(i32)EFAULT;
    if (fd_table[fd].kind)   /* pipe / socket (also a redirected stdout) */
        return ipc_fd_write(fd_table[fd].kind, fd_table[fd].obj, fd_table[fd].nonblock, buf, count);

    if (fd == FD_STDOUT || fd == FD_STDERR) {
        process_io_t *p = current_io();
        if (p->prepared && p->output && p->output_cap) {
            u32 room = p->output_cap - 1 - p->output_len;
            u32 n = count < room ? count : room;
            kmemcpy(p->output + p->output_len, buf, n);
            p->output_len += n; p->output[p->output_len] = '\0';
            return n ? (i32)n : -28; /* ENOSPC, never silently claim lost output */
        }
        for (u32 i = 0; i < count; i++) terminal_putchar(buf[i]);
        return (i32)count;
    }

    if (fd <= 2 || !(fd_table[fd].flags & 1)) return -(i32)EBADF;
    fs_node_t *node = vfs_resolve_path(fd_table[fd].path);
    if (!node || node->type != FS_FILE) return -(i32)EBADF;
    if (!vfs_enforce(node, ACC_W)) return -13;
    if (node->size >= FS_FILE_MAX_BYTES) return -(i32)EINVAL;
    u32 space = FS_FILE_MAX_BYTES - node->size;
    u32 n = count < space ? count : space;
    if (!vfs_load(node)) return -5;
    if (vfs_file_reserve(node, node->size + n) != 0) return -(i32)EINVAL;
    kmemcpy(node->data + node->size, buf, n);
    u32 old_size = node->size;
    int written = vfs_write(node, node->data, old_size + n);
    if (written < 0 || (u32)written < old_size) return -5;
    fd_table[fd].offset = node->size;
    return (i32)((u32)written - old_size);
}

/* Legacy nodes (homefs, pre-permission ext2 images) are all root-owned. Inside
 * the caller's own home subtree they belong to the caller by definition, so
 * adopt them on first touch instead of locking users out of their own files. */
static void adopt_legacy_in_home(process_io_t *p, fs_node_t *n, const char *canonical) {
    cred_t *c = cred_of_current();
    u32 hlen = (u32)kstrlen(p->home);
    if (!c || n->uid != 0 || c->euid == 0) return;
    if (kstrncmp(canonical, p->home, hlen) || (canonical[hlen] && canonical[hlen] != '/')) return;
    n->uid = c->euid; n->gid = c->egid;
    if (n->inode_num) ext2_set_attrs(n->inode_num, n->permissions, n->uid, n->gid);
}

static i32 sys_open(const char *path, u32 flags, u32 mode) {
    if (!path) return -(i32)EINVAL;

    /* `path` was previously handed straight to vfs_resolve_path, letting a
     * ring-3 task point the kernel's string walk at any address it liked.
     * Copy it in through validated pages first and resolve the kernel copy. */
    char kpath[256];
    int n = copy_str_from_user(kpath, path, sizeof kpath);
    if (n < 0) return (i32)n;

    process_io_t *p = current_io();
    cred_t *cr = cred_of_current();
    if (!p->prepared || !p->home[0] || flags > 3 || flags == 2 || kpath[0] != '/') return -13;
    /* Capability gate: the filesystem as a whole is a manifest permission. */
    if (cr && !(cr->caps & (CAP_FS_HOME | CAP_FS_SYSTEM))) {
        cred_audit_deny("open", "no filesystem capability"); return -13;
    }

    /* Canonical node paths prevent ../ escapes. Writes stay in this account's
     * home; reads also allow the OS-provided /System examples. */
    u32 hlen = (u32)kstrlen(p->home);
    fs_node_t *node = vfs_resolve_path(kpath);
    if (!node && (flags & 2)) {
        char *slash = kstrrchr(kpath, '/');
        if (!slash || !slash[1]) return -22;
        char name[FS_NAME_MAX];
        if (kstrlen(slash + 1) >= sizeof name) return -22;
        kstrcpy(name, slash + 1); *slash = '\0';
        fs_node_t *parent = vfs_resolve_path(kpath);
        char canonical[FS_PATH_MAX];
        if (!parent || parent->type != FS_DIR) return -2;
        vfs_get_path(parent, canonical, sizeof canonical);
        if (kstrncmp(canonical, p->home, hlen) ||
            (canonical[hlen] && canonical[hlen] != '/') ||
            !kstrcmp(name, ".") || !kstrcmp(name, "..")) return -13;
        if (!(cr ? cr->caps & CAP_FS_HOME : 1)) { cred_audit_deny("open", "create without CAP_FS_HOME"); return -13; }
        if (cred_fs_path_ok(cr, canonical, true)) { cred_audit_deny("open", "manifest path (create)"); return -13; }
        adopt_legacy_in_home(p, parent, canonical);
        if (vfs_access_path(cr, parent, ACC_W | ACC_X)) { cred_audit_deny("open", "parent dir not writable"); return -13; }
        node = vfs_mkfile(parent, name);
        if (node && cr) {            /* honour requested mode, minus umask */
            node->permissions = (mode & 0777 ? mode & 0777 : 0666) & ~cr->umask & 0777;
            if (node->inode_num) ext2_set_attrs(node->inode_num, node->permissions, node->uid, node->gid);
        }
    }
    if (!node) return -(i32)ENOENT;
    if (node->type != FS_FILE) return -21;
    char canonical[FS_PATH_MAX];
    vfs_get_path(node, canonical, sizeof canonical);
    bool own = !kstrncmp(canonical, p->home, hlen) && canonical[hlen] == '/';
    if (!own && ((flags & 1) || kstrncmp(canonical, "/System/", 8))) return -13;
    if (cr) {
        u32 need = own ? CAP_FS_HOME : CAP_FS_SYSTEM;
        if (!(cr->caps & need)) { cred_audit_deny("open", "capability missing"); return -13; }
        if (cred_fs_path_ok(cr, canonical, flags & 1)) { cred_audit_deny("open", "manifest path"); return -13; }
        if (own) adopt_legacy_in_home(p, node, canonical);
        if (vfs_access_path(cr, node, (flags & 1) ? ACC_W : ACC_R)) {
            cred_audit_deny("open", "mode bits"); return -13;
        }
    }

    int fd = fd_alloc();
    if (fd < 0) return -(i32)EMFILE;

    kmemset(&fd_table[fd], 0, sizeof fd_table[fd]);
    fd_table[fd].open   = true;
    kstrcpy(fd_table[fd].path, canonical);
    fd_table[fd].offset = 0;
    fd_table[fd].flags  = flags;
    return fd;
}

/* Resolve a user path for stat-like calls; returns node or NULL, sets *err. */
static fs_node_t *user_path_node(const char *upath, char *canonical, int *err) {
    char kpath[256];
    int n = copy_str_from_user(kpath, upath, sizeof kpath);
    if (n < 0) { *err = n; return NULL; }
    process_io_t *p = current_io();
    if (!p->prepared || kpath[0] != '/') { *err = -13; return NULL; }
    fs_node_t *node = vfs_resolve_path(kpath);
    if (!node) { *err = -(int)ENOENT; return NULL; }
    vfs_get_path(node, canonical, FS_PATH_MAX);
    *err = 0;
    return node;
}

static i32 sys_getuid(void) { cred_t *c = cred_of_current(); return c ? (i32)c->uid : 0; }
static i32 sys_getgid(void) { cred_t *c = cred_of_current(); return c ? (i32)c->gid : 0; }

/* access(path, mode): mode is a mask of 4=r 2=w 1=x (0 = existence). */
static i32 sys_access(const char *upath, u32 mode) {
    if (mode > 7) return -(i32)EINVAL;
    char canonical[FS_PATH_MAX]; int err;
    fs_node_t *node = user_path_node(upath, canonical, &err);
    if (!node) return err;
    cred_t *cr = cred_of_current();
    process_io_t *p = current_io();
    u32 hlen = (u32)kstrlen(p->home);
    bool own = !kstrncmp(canonical, p->home, hlen) && (canonical[hlen] == '/' || !canonical[hlen]);
    bool sys = !kstrncmp(canonical, "/System/", 8);
    if (!own && !sys) return -13;                       /* do not leak other homes */
    if ((mode & ACC_W) && !own) return -13;
    if (cred_fs_path_ok(cr, canonical, mode & ACC_W)) return -13;
    return vfs_access_path(cr, node, mode);
}

static i32 sys_chmod(const char *upath, u32 mode) {
    if (mode > 0777) return -(i32)EINVAL;
    char canonical[FS_PATH_MAX]; int err;
    fs_node_t *node = user_path_node(upath, canonical, &err);
    if (!node) return err;
    cred_t *cr = cred_of_current();
    process_io_t *p = current_io();
    u32 hlen = (u32)kstrlen(p->home);
    if (kstrncmp(canonical, p->home, hlen) || (canonical[hlen] && canonical[hlen] != '/')) {
        cred_audit_deny("chmod", "outside home"); return -13;
    }
    if (cred_fs_path_ok(cr, canonical, true)) { cred_audit_deny("chmod", "manifest path"); return -13; }
    adopt_legacy_in_home(p, node, canonical);
    int rc = vfs_chmod(node, mode);
    if (rc) cred_audit_deny("chmod", "not owner");
    return rc;
}

static i32 sys_chown(const char *upath, u32 uid, u32 gid) {
    char canonical[FS_PATH_MAX]; int err;
    fs_node_t *node = user_path_node(upath, canonical, &err);
    if (!node) return err;
    if (uid > 0xFFFF || gid > 0xFFFF) return -(i32)EINVAL;   /* ext2 i_uid/i_gid are 16 bit */
    int rc = vfs_chown(node, uid, gid);                        /* requires CAP_CHOWN */
    if (rc) cred_audit_deny("chown", "CAP_CHOWN required");
    return rc;
}

static i32 sys_close(u32 fd) {
    if (fd >= FD_MAX || !fd_table[fd].open) return -(i32)EBADF;
    if (fd_table[fd].kind) {
        u8 k = fd_table[fd].kind; int o = fd_table[fd].obj;
        fd_table[fd].kind = 0; fd_table[fd].open = false; fd_table[fd].nonblock = 0;
        ipc_fd_release(k, o);
        return 0;
    }
    if (fd <= 2) return 0;
    fd_table[fd].open = false;
    fd_table[fd].path[0] = '\0';
    return 0;
}

static i32 sys_sleep(u32 ms) {
    if (ms > 60000u) ms = 60000u;   /* a task may not park itself for days */
    timer_wait(ms);
    return 0;
}

static i32 sys_getpid(void) {
    task_t *t = task_current();
    return t ? (i32)t->id : 1;
}

static i64 sys_brk(u64 addr) {
    (void)addr;
    return -38; /* ENOSYS: do not return an unmapped fake heap address. */
}

static i32 sys_gettime(void) {
    return (i32)timer_ms();
}

static i32 sys_yield(void) {
    task_yield();
    return 0;
}

/* ── ABI 1.1: version / feature negotiation / home directory (11..13) ─────── */
#define CAREOS_SUPPORTED_FEATURES  (CARE_FEAT_STDIO | CARE_FEAT_FILES | CARE_FEAT_CLOCK | CARE_FEAT_SCHED | \
                                    CARE_FEAT_ABI_QUERY | CARE_FEAT_HOME)

static i64 sys_abi_version(void) { return CAREOS_ABI_VERSION; }

static i64 sys_abi_features(u64 requested) {
    u32 supported = CAREOS_SUPPORTED_FEATURES;
    return requested ? (i64)((u32)requested & supported) : (i64)supported;
}

/* Copies this process's home directory (NUL-terminated) to buf; returns its
 * length without the NUL. Fails with -EINVAL if size is too small. */
static i64 sys_gethome(char *buf, u64 size) {
    process_io_t *p = current_io();
    u32 len = (u32)kstrlen(p->home);
    if (!buf || size < (u64)len + 1) return -(i64)EINVAL;
    int rc = copy_to_user(buf, p->home, len + 1);
    return rc < 0 ? (i64)rc : (i64)len;
}

/* ── IPC glue (kernel/ipc.c) ───────────────────────────────────────────────── */
int copy_str_from_user_k(char *dst, const char *user_src, u32 max) {
    return copy_str_from_user(dst, user_src, max);
}
int syscall_fd_install(u8 kind, int obj) {
    int fd = fd_alloc();
    if (fd < 0) return -(int)EMFILE;
    kmemset(&fd_table[fd], 0, sizeof fd_table[fd]);
    fd_table[fd].open = true; fd_table[fd].kind = kind; fd_table[fd].obj = (i16)obj;
    return fd;
}
bool syscall_fd_lookup(u32 fd, u8 *kind, int *obj, bool *nonblock) {
    if (fd >= FD_MAX || !fd_table[fd].open || !fd_table[fd].kind) return false;
    *kind = fd_table[fd].kind; *obj = fd_table[fd].obj; *nonblock = fd_table[fd].nonblock != 0;
    return true;
}
void syscall_fd_set_nonblock(u32 fd, bool nb) {
    if (fd < FD_MAX && fd_table[fd].open) fd_table[fd].nonblock = nb;
}
/* Close every pipe/socket endpoint a dying task still holds. */
void syscall_task_exit_cleanup(int idx) {
    if (idx < 0 || idx >= MAX_TASKS) return;
    process_io_t *p = &process_io[idx];
    for (int i = 0; i < FD_MAX; i++) {
        if (p->fds[i].open && p->fds[i].kind) {
            u8 k = p->fds[i].kind; int o = p->fds[i].obj;
            p->fds[i].kind = 0; p->fds[i].open = false;
            ipc_fd_release(k, o);
        }
    }
}
bool syscall_home_of(int idx, char *out, u32 cap) {
    if (idx < 0 || idx >= MAX_TASKS || !process_io[idx].prepared || !process_io[idx].home[0]) return false;
    kstrncpy(out, process_io[idx].home, cap - 1); out[cap - 1] = '\0';
    return true;
}
/* Set up a freshly loaded child: same home as its parent; stdin/stdout may be
 * wired to the parent's pipe/socket fds (shared, ref-counted endpoints). */
int syscall_spawn_prepare(int child_idx, int parent_idx, int in_fd, int out_fd) {
    if (child_idx < 0 || child_idx >= MAX_TASKS || parent_idx < 0 || parent_idx >= MAX_TASKS) return -(int)EINVAL;
    process_io_t *par = &process_io[parent_idx];
    if ((in_fd >= FD_MAX) || (out_fd >= FD_MAX)) return -(int)EBADF;
    if ((in_fd >= 0 && !(par->fds[in_fd].open && par->fds[in_fd].kind)) ||
        (out_fd >= 0 && !(par->fds[out_fd].open && par->fds[out_fd].kind))) return -(int)EBADF;
    char home[64];
    kstrncpy(home, par->home, sizeof home - 1); home[sizeof home - 1] = '\0';
    syscall_prepare(child_idx, "", NULL, 0, home);
    process_io_t *c = &process_io[child_idx];
    if (in_fd >= 0)  { c->fds[0] = par->fds[in_fd];  ipc_fd_ref(c->fds[0].kind, c->fds[0].obj); }
    if (out_fd >= 0) { c->fds[1] = par->fds[out_fd]; ipc_fd_ref(c->fds[1].kind, c->fds[1].obj); }
    return 0;
}

/* ── Dispatch table ─────────────────────────────────────────────────────────── */
/* Numbers (unique across all features; mirrored in sdk/include/careos_abi.h):
 *   1-10 core ABI 1.0 | 11-13 ABI 1.1 (version, features, gethome)
 *   14-18 getuid getgid access chmod chown | 19-20 log dmesg | 21 ipc
 *   22-26 audio | 27 crash-test (CRASH_TEST builds only) | 32-38 UI (syscall_ui.c) */
#define SYSCALL_MAX SYS_TABLE_SIZE
typedef i64 (*syscall_fn_t)(u64, u64, u64, u64, u64);

/* 32-bit arguments arrive in 64-bit registers. A bare (u32) cast silently
 * folds 0x100000001 into 1 (fd 1, count 1, ...), so reject values that do not
 * fit instead of truncating them. */
#define FIT32(x) ((x) <= 0xFFFFFFFFull)
#define EINV ((i64)-(i64)EINVAL)

static i64 _exit_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_exit((i32)a); }
static i64 _read_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(a) || !FIT32(c)) return EINV; return sys_read((u32)a, (char*)b, (u32)c); }
static i64 _write_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(a) || !FIT32(c)) return EINV; return sys_write((u32)a, (const char*)b, (u32)c); }
static i64 _open_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(b) || !FIT32(c)) return EINV; return sys_open((const char*)a, (u32)b, (u32)c); }
static i64 _close_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(a)) return EINV; return sys_close((u32)a); }
static i64 _sleep_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(a)) return EINV; return sys_sleep((u32)a); }
static i64 _getpid_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_getpid(); }
static i64 _brk_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_brk(a); }
static i64 _gettime_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_gettime(); }
static i64 _yield_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_yield(); }
static i64 _getuid_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_getuid(); }
static i64 _getgid_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_getgid(); }
static i64 _access_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(b)) return EINV; return sys_access((const char*)a, (u32)b); }
static i64 _chmod_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(b)) return EINV; return sys_chmod((const char*)a, (u32)b); }
static i64 _chown_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(b) || !FIT32(c)) return EINV; return sys_chown((const char*)a, (u32)b, (u32)c); }
static i64 _abiver_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_abi_version(); }
static i64 _abifeat_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_abi_features(a); }
static i64 _gethome_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return sys_gethome((char*)a, b); }
static i64 _log_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(a)) return EINV; return klog_sys_log((u32)a, (const char*)b); }
static i64 _dmesg_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { if (!FIT32(b) || !FIT32(c)) return EINV; return klog_sys_read((char*)a, (u32)b, (u32)c); }
static i64 _ipc_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return ipc_syscall(a, b, c, d, e); }

/* Audio (22..26), see include/audio_mixer.h */
static i64 _aopen_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) {
    if (!cred_current_has_cap(CAP_AUDIO)) return -13;
    return audio_stream_open("app", (u32)a, (u8)b, (u8)c, AUDIO_KIND_APP, (int)task_current()->id);
}
static i64 _awrite_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) {
    u32 len = (u32)c;
    if (!len) return 0;
    if (!user_range_ok((const void *)b, len, false)) return -(i64)EFAULT;
    return audio_stream_write_all((u32)a, (const void *)b, len, 2000);
}
static i64 _aclose_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) { return audio_stream_close((u32)a, true); }
static i64 _avol_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) {
    if (a == AUDIO_H_MASTER) { audio_master_set((u8)(b > 100 ? 100 : b)); return 0; }
    return audio_stream_set_volume((u32)a, (u8)(b > 100 ? 100 : b));
}
static i64 _actl_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) {
    switch (a) {
    case AUDIO_CTL_GET_MASTER: return audio_master_get();
    case AUDIO_CTL_SET_MUTE:   audio_master_set_muted(b != 0); return 0;
    case AUDIO_CTL_GET_MUTE:   return audio_master_muted();
    case AUDIO_CTL_BACKEND:    return (i64)audio_backend();
    case AUDIO_CTL_DRAIN:      return audio_stream_drained((u32)b);
    }
    return -(i64)EINVAL;
}

#ifdef CAREOS_CRASH_TEST
/* Test-only: fault in ring 0 from inside a syscall, to prove the kernel kills
 * just the calling task. a==0: non-canonical address (#GP); else unmapped (#PF). */
static i64 _kfault_wrap(u64 a, u64 b, u64 c, u64 d, u64 e) {
    volatile u64 *p = (volatile u64 *)(a ? 0x0000010000000000ULL : 0x0000800000000000ULL);
    *p = 1;
    return 0;
}
#endif

static const syscall_fn_t syscall_table[SYSCALL_MAX] = {
    [0]  = NULL,
    [SYS_EXIT] = _exit_wrap, [SYS_READ] = _read_wrap, [SYS_WRITE] = _write_wrap,
    [SYS_OPEN] = _open_wrap, [SYS_CLOSE] = _close_wrap, [SYS_SLEEP] = _sleep_wrap,
    [SYS_GETPID] = _getpid_wrap, [SYS_BRK] = _brk_wrap, [SYS_GETTIME] = _gettime_wrap,
    [SYS_YIELD] = _yield_wrap,
    [SYS_ABI_VERSION] = _abiver_wrap, [SYS_ABI_FEATURES] = _abifeat_wrap, [SYS_GETHOME] = _gethome_wrap,
    [SYS_GETUID] = _getuid_wrap, [SYS_GETGID] = _getgid_wrap, [SYS_ACCESS] = _access_wrap,
    [SYS_CHMOD] = _chmod_wrap, [SYS_CHOWN] = _chown_wrap,
    [SYS_LOG] = _log_wrap, [SYS_DMESG] = _dmesg_wrap,
    [SYS_IPC] = _ipc_wrap,
    [SYS_AUDIO_OPEN] = _aopen_wrap, [SYS_AUDIO_WRITE] = _awrite_wrap, [SYS_AUDIO_CLOSE] = _aclose_wrap,
    [SYS_AUDIO_VOLUME] = _avol_wrap, [SYS_AUDIO_CTL] = _actl_wrap,
#ifdef CAREOS_CRASH_TEST
    [SYS_CRASH_TEST] = _kfault_wrap,
#endif
};

i64 syscall_ext(u64 nr, u64 a, u64 b, u64 c);
void syscall_handler(registers_t *r) {
    if (task_personality() == TASK_PERS_LINUX) {
        serial_write("[linux] wrong syscall entry from "); serial_write(task_current()->name);
        serial_write(", killed\n");
        task_exit_with_status(128 + 9);
    }
    u64 nr = r->rax;
    if (nr >= 32 && nr <= 38) { r->rax = (u64)syscall_ext(nr, r->rbx, r->rcx, r->rdx); return; }
    if (nr == 0 || nr >= SYSCALL_MAX || !syscall_table[nr]) {
        cred_audit_deny("syscall", "invalid syscall number");
        r->rax = (u64)(-(i64)EINVAL);
        return;
    }
    r->rax = (u64)syscall_table[nr](r->rbx, r->rcx, r->rdx, r->rsi, r->rdi);
}

/* Proper INT 0x80 stub: pushes dummy error + int_no, then enters the shared ISR path */
extern void isr_common_stub(void);
void int80_stub(void);
__asm__(
    ".global int80_stub\n"
    "int80_stub:\n"
    "  pushq $0\n"
    "  pushq $0x80\n"
    "  jmp isr_common_stub\n"
);

void syscall_init(void) {
    fd_init();
    idt_set_gate(0x80, (u32)(uintptr_t)int80_stub, GDT_CODE_SEG, 0xEF);
    register_interrupt_handler(0x80, syscall_handler);
}

/* For the Linux layer (kernel/linux/): stdio of the current process through
 * the same plumbing CareOS programs use (input string / captured output). */
i32 syscall_user_write(u32 fd, const char *ubuf, u32 n) { return sys_write(fd, ubuf, n); }
i32 syscall_user_read(u32 fd, char *ubuf, u32 n) { return sys_read(fd, ubuf, n); }
