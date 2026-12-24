/* CareOS kernel/linux/lx_run.c -- `linux <program> [args...]` in the terminal,
 * and the boot selftest (LINUX_SELFTEST=1). Phase 1 runs a Linux program the
 * way `native run` runs a CareOS one: stdin is a string, stdout/stderr are
 * captured, and the caller waits. linux_start leaves a program running instead,
 * and so does the terminal once a program has a window or takes its time; the
 * task linuxd ends its session when it is done. */
#include "../../net/inet_glue.h"
#include "lx.h"
#include "lx_dl.h"
#include "lx_sound.h"
#include "blk.h"
#include "pcache.h"
#include "pageref.h"
#include "native.h"
#include "cred.h"
#include "pure.h"

void syscall_ui_cleanup(int tid);
const char *const *wl_win_env(void);          /* gui/wl/wl_careos.h: its windows are the desktop's */
bool wl_win_connected(u32 session);
#define LX_RUN_BUDGET_MS 30000u
#define LX_TERM_WAIT_MS  4000u               /* the terminal: below HANG_MS (gui/hang.h) */

static int  s_as_uid = -1;          /* selftest: run as this uid instead of the logged-in user */

/* A path is walked from the guest root; a bare name is looked up in CareOS's
 * /System/linux (as /careos/System/linux), then along PATH. The canonical path
 * becomes the program's /proc/self/exe, which glibc requires to start with '/'.
 * 0 with *out held, or -errno. */
static int resolve(const cred_t *c, const char *name, char *full, lx_node_t **out) {
    if (name[0] == '/' || kstrchr(name, '/')) return lx_walk(c, "/", name, 0, out, full, 0);
    static const char *const dirs[] = { "/careos/System/linux/", "/careos/System/linux2/", "/usr/local/bin/", "/usr/bin/", "/usr/games/", "" };           /* "": what they put into their own ~/.local/bin (npm -g, pip) */
    char own[80] = ""; lx_home_of(c->uid, own, 64); kstrcat(own, "/.local/bin/");
    char *p = (char *)kmalloc(LX_PATH_MAX);
    if (!p) return -LX_ENOMEM;
    int rc = -LX_ENOENT;
    for (u32 i = 0; i < 6 && rc; i++) {
        const char *in = dirs[i][0] ? dirs[i] : own;
        if (kstrlen(in) + kstrlen(name) >= LX_PATH_MAX) { rc = -LX_ENAMETOOLONG; break; }
        ksprintf(p, "%s%s", in, name);
        rc = lx_walk(c, "/", p, 0, out, full, 0);
        if (!rc && (*out)->type != LX_NT_REG) { lx_node_put(*out); rc = -LX_ENOENT; }
        else if (rc && rc != -LX_ENOENT && rc != -LX_ENOTDIR) break;
    }
    kfree(p);
    return rc;
}

/* slot: its place in s_ses, -1 when the caller itself ends the session. */
typedef struct { const char *input; bool admin; const char *cwd; u32 cap, uid, gid, session; int slot; lx_proc_t *root; lx_console_t *con; } run_ctx_t;

#define LX_SESSIONS 32
/* linuxd's; no root yet: about to start. A program that updates itself starts its new self,
 * which goes its own way (setsid), and ends: what it left behind like that has some time to
 * come to the display, and is then what the session stands for. until: ... till when; 0: no matter */
#define LX_HEIR_MS 30000
static struct { u32 id; lx_proc_t *root; bool kill; u32 until; } s_ses[LX_SESSIONS];

/* Runs inside lx_exec_vfs with interrupts off, before the task can be scheduled. */
static void run_ready(int tid, void *p) {
    run_ctx_t *c = (run_ctx_t *)p;
    syscall_prepare(tid, "", 0, 0, "");           /* its output goes through its lx_console_t */
    cred_init_task(tid, c->uid, c->gid);          /* the user it runs as (the selftest may differ) */
    c->root = ((lx_thread_t *)task_slot_lx(tid))->proc;
    c->root->refs++;
    c->root->session = c->session;
    if (c->cwd) kstrncpy(c->root->cwd, c->cwd, sizeof c->root->cwd - 1);
    if (c->slot >= 0) { s_ses[c->slot].root = c->root; c->root->refs++; }      /* whatever happens to us, linuxd ends it */
}

/* The programs that go on by themselves, and the task that looks after them. */
static u32 s_next_session = 1;
static bool s_linuxd;

static void linuxd(void) {
    for (;;) {
        lx_reap_dead();
        for (u32 i = 0; i < LX_SESSIONS; i++) {
            lx_proc_t *root = s_ses[i].root;
            if (!root || (root->state != LX_PS_ZOMBIE && !s_ses[i].kill)) continue;
            if (!s_ses[i].kill) {
                lx_proc_t *heir;
                if (!s_ses[i].until && lx_run_left(s_ses[i].id, &heir)) {
                    if (heir) lx_proc_put(heir);
                    s_ses[i].until = (timer_ms() + LX_HEIR_MS) | 1u;
                    lx_run_shed(s_ses[i].id);
                }
                if (s_ses[i].until && lx_run_left(s_ses[i].id, &heir)) {
                    if (heir) {
                        char t[80]; ksprintf(t, "[linux] session %u goes on with process %u\n", s_ses[i].id, heir->pid); serial_write(t);
                        u64 f = lx_irq_save(); s_ses[i].root = heir; s_ses[i].until = 0; lx_irq_restore(f);
                        lx_proc_put(root);
                        continue;
                    }
                    if ((i32)(s_ses[i].until - timer_ms()) > 0) continue;
                }
            }
            u32 st = root->status;
            bool own = root->state == LX_PS_ZOMBIE;
            lx_run_end(s_ses[i].id);              /* its last helpers go with it */
            char t[80]; ksprintf(t, own ? "[linux] session %u ended, status %u\n" : "[linux] session %u was ended\n", s_ses[i].id, st); serial_write(t);
            u64 f = lx_irq_save();
            s_ses[i].root = 0; s_ses[i].id = 0; s_ses[i].kill = false; s_ses[i].until = 0;
            lx_irq_restore(f);
            lx_proc_put(root);
        }
        u32 until = lx_alarms_tick(timer_ms() + 20);
        task_sleep_until(until ? until : 1);
    }
}
static bool linuxd_up(void) {
    if (!s_linuxd) s_linuxd = task_create("linuxd", linuxd) >= 0;
    return s_linuxd;
}
/* A place among linuxd's sessions, or -1. */
static int reserve(u32 id) {
    int at = -1;
    u64 f = lx_irq_save();
    for (int i = 0; i < LX_SESSIONS && at < 0; i++) if (!s_ses[i].id) { s_ses[i].id = id; at = i; }
    lx_irq_restore(f);
    return at;
}
bool linux_session_alive(u32 id) {
    bool a = false;
    u64 f = lx_irq_save();
    for (u32 i = 0; id && i < LX_SESSIONS; i++) a |= s_ses[i].id == id;
    lx_irq_restore(f);
    return a;
}
void linux_session_kill(u32 id) { for (u32 i = 0; id && i < LX_SESSIONS; i++) if (s_ses[i].id == id) s_ses[i].kill = true; }
void linux_kill_all(void) {
    for (u32 i = 0; i < LX_SESSIONS; i++) if (s_ses[i].id) s_ses[i].kill = true;
    for (u32 t0 = timer_ms(); timer_ms() - t0 < 5000; ) {
        bool any = false;
        for (u32 i = 0; i < LX_SESSIONS; i++) any |= s_ses[i].root != 0;
        if (!any) break;
        task_sleep_until(timer_ms() + 10);
    }
}
u32 linux_session_of(u32 pid) {
    lx_proc_t *p = lx_proc_get(pid);
    u32 s = p ? p->session : 0;
    if (p) lx_proc_put(p);
    return s;
}

/* The home folder is this person's alone. A folder in /home that belongs to this
 * user id under another name, or has this name and another owner, was that of
 * someone who is gone: it is put aside, for root only. */
static void home_ready(const char *home, u32 uid, u32 gid) {
    char *canon = (char *)kmalloc(LX_PATH_MAX), *name = (char *)kmalloc(LX_NAME_MAX + 1), *last = (char *)kmalloc(LX_NAME_MAX + 1);
    lx_node_t *dir = 0;
    const char *own = home + 6;                                       /* after "/home/" */
    if (canon && name && last && !lx_walk(0, "/", "/home", 0, &dir, canon, last)) {
        u64 at = 0, ino; u8 type;
        while (dir->ops->readdir(dir, &at, name, &ino, &type) == 1) {
            lx_node_t *n = 0;
            if (!kstrcmp(name, ".") || !kstrcmp(name, "..") || dir->ops->lookup(dir, name, (u32)kstrlen(name), &n)) continue;
            bool mine = !kstrcmp(name, own);
            if (mine != (n->uid == uid) && n->ops->setattr) {
                lx_attr_t a = { .valid = LX_ATTR_MODE | LX_ATTR_UID | LX_ATTR_GID, .mode = 0700 };
                bool ok = !n->ops->setattr(n, &a);
                if (ok && mine) {
                    char old[80]; ksprintf(old, "%s.old-%u", own, (u32)n->ino);
                    ok = !dir->ops->rename(dir, name, dir, old, 0);
                }
                serial_write(ok ? "[linux] put aside an old home folder\n" : "[linux] an old home folder could not be put aside\n");
            } else if (mine && n->mode != 0700 && n->ops->setattr) {
                lx_attr_t a = { .valid = LX_ATTR_MODE, .mode = 0700 };
                n->ops->setattr(n, &a);
            }
            lx_node_put(n);
        }
        lx_node_put(dir);
    }
    if (canon) kfree(canon);
    if (name) kfree(name);
    if (last) kfree(last);
    lx_vfs_mkdir_owned(home, 0700, uid, gid);
}

/* Find, check and load a program as the logged-in user; 0 with c->root and c->con held, or a linux_run code. */
#define ENV_MAX 24
static int start(run_ctx_t *c, const char *name, int argc, char **argv, const char *const *env, bool own) {
    char *path = (char *)kmalloc(LX_PATH_MAX);
    if (!path) return -LX_ENOMEM - 1000;
    u32 uid = s_as_uid >= 0 ? (u32)s_as_uid : c->admin ? 0 : user_current_uid();
    const user_t *usr = user_get_by_uid(uid);
    u32 gid = usr ? usr->gid : uid;
    lx_node_t *f = 0;
    int e;
    cred_t cr; kmemset(&cr, 0, sizeof cr);
    {   /* exec needs x on the file and search on its directories, as that user */
        cr.valid = true; cr.uid = cr.euid = uid; cr.gid = cr.egid = gid;
        cr.caps = user_is_admin(uid) ? CAP_DEFAULT_ADMIN : CAP_DEFAULT_USER;
        e = resolve(&cr, name, path, &f);
        if (e) { kfree(path); return (e == -LX_ENOENT ? LX_E_NOTELF : e) - 1000; }
        if (f->type != LX_NT_REG) e = -LX_EACCES;
        if (!e) e = lx_node_access(f, &cr, ACC_X);
        if (e) { lx_node_put(f); kfree(path); return e - 1000; }
    }
    /* HOME: /root for root, else /home/<name>, made on first use. */
    char home[64], path_env[sizeof home + 100], home_env[sizeof home + 5], run[32], run_env[sizeof run + 16];
    lx_home_of(uid, home, sizeof home);
    if (uid) home_ready(home, uid, gid);
    lx_dl_start();
    ksprintf(home_env, "HOME=%s", home);
    lx_vfs_mkdir_owned("/run/user", 0755, 0, 0);
    ksprintf(run, "/run/user/%u", uid);
    lx_vfs_mkdir_owned(run, 0700, uid, gid);
    ksprintf(run_env, "XDG_RUNTIME_DIR=%s", run);
    if (!c->admin) lx_sound_start(run, uid, gid);          /* care something: the sound stays with who sits here */
    const char *envp[ENV_MAX + 1] = { home_env, run_env, path_env, "TERM=dumb", "LANG=C.UTF-8", "SHELL=/bin/bash" };
    ksprintf(path_env, "PATH=%s/.local/bin:/usr/local/bin:/usr/bin:/bin:/usr/games:/careos/System/linux", home);
    for (u32 n = 6; env && *env && n < ENV_MAX; ) envp[n++] = *env++;
    const char *av[33 + LX_SCRIPT_MORE]; char *keep = 0;
    int n = 0;
    for (; n < argc && n < 32; n++) av[n] = argv[n];
    av[n] = 0;
    lx_console_t *con = lx_console_new(c->input, c->cap);
    c->slot = -1;
    if (!con || !linuxd_up()) e = -LX_ENOMEM - 1000;
    else if ((e = lx_script(&cr, &f, path, av, &keep))) e -= 1000;
    else {
        con->log = !c->cap;
        c->uid = uid; c->gid = gid;
        u64 fl = lx_irq_save(); c->session = s_next_session++; lx_irq_restore(fl);
        if (own && (c->slot = reserve(c->session)) < 0) e = -LX_EAGAIN - 1000;
        else {
            int tid = lx_exec_vfs(f, path, av, envp, (int)uid, con, run_ready, c);
            e = tid < 0 ? tid - 1000 : 0;
            if (e && c->slot >= 0) s_ses[c->slot].id = 0;
        }
    }
    lx_node_put(f); kfree(path);
    if (keep) kfree(keep);
    if (e && con) lx_console_put(con);
    else c->con = con;
    return e;
}

int linux_start(const char *name, int argc, char **argv, const char *const *env, u32 *session) {
    run_ctx_t c; kmemset(&c, 0, sizeof c);
    task_hold();
    int e = start(&c, name, argc, argv, env, true);
    task_release();
    if (e) return e;
    lx_console_put(c.con); lx_proc_put(c.root);
    if (session) *session = c.session;
    return 0;
}

static void said(lx_console_t *con, char *out, u32 cap) {
    if (!out || !cap) return;
    u64 f = lx_irq_save();
    u32 n = con->len < cap - 1 ? con->len : cap - 1;
    if (con->out) kmemcpy(out, con->out, n);
    out[con->out ? n : 0] = 0;
    lx_irq_restore(f);
}

/* left, if given (the terminal): the program is linuxd's from its first moment,
 * so the hang guard may end us at any point. One that opens a window goes on by
 * itself (*left = WINDOW), one that is still at it after LX_TERM_WAIT_MS too
 * (LATE); out has what it said until then, the rest goes to the log. */
enum { WINDOW = 1, LATE };
static int run(const char *name, int argc, char **argv, const char *input, const char *const *env, char *out, u32 cap, int *left) {
    if (out && cap) out[0] = '\0';
    run_ctx_t c; kmemset(&c, 0, sizeof c); c.input = input; c.cap = cap;
    task_hold();
    int e = start(&c, name, argc, argv, env, left != 0);
    task_release();
    if (e) return e;
    lx_proc_t *root = c.root;

    /* The run ends when its first process does; whatever it left running is killed. */
    u32 t0 = timer_ms();
    bool timed_out = false;
    while (root->state != LX_PS_ZOMBIE) {
        if (left) *left = wl_win_connected(c.session) ? WINDOW : timer_ms() - t0 >= LX_TERM_WAIT_MS ? LATE : 0;
        if (left && *left) break;
        if (!left && timer_ms() - t0 >= LX_RUN_BUDGET_MS) { timed_out = true; break; }
        lx_reap_dead();
        lx_care_tick(false);
        task_yield();
    }
    u32 st = root->status;
    if (!left) lx_run_end(c.session);
    said(c.con, out, cap);
    if (left && *left) { u64 f = lx_irq_save(); c.con->cap = 0; c.con->log = true; lx_irq_restore(f); st = 0; }
    lx_console_put(c.con); lx_proc_put(root);
    if (timed_out) return 124;
    return (st & 0x7f) ? 128 + (int)(st & 0x7f) : (int)((st >> 8) & 0xff);
}

int linux_run(const char *name, int argc, char **argv, const char *input, char *out, u32 cap) {
    return run(name, argc, argv, input, 0, out, cap, 0);
}

int linux_job_start(lx_job_t *j, fs_node_t *cwd, int argc, char **argv, bool admin) {
    char dir[FS_PATH_MAX + 8] = "/careos"; if (cwd) vfs_get_path(cwd, dir + 7, FS_PATH_MAX);
    if (!dir[8]) dir[7] = 0;
    static const char *env[ENV_MAX]; u32 n = 0;
    for (const char *const *e = wl_win_env(); e && *e && n < ENV_MAX - 4; e++) env[n++] = *e;
    static char home[80]; ksprintf(home, "CAREOS_HOME=/careos%s%.40s", user_current_uid() ? "/home/" : "/root", user_current_uid() ? user_current_name() : "");
    env[n++] = home; env[n++] = "PYTHONUNBUFFERED=1"; env[n++] = "COLUMNS=90"; env[n] = 0;      /* the output is read as it comes */
    run_ctx_t c; kmemset(&c, 0, sizeof c); c.cap = 32768; c.admin = admin; c.cwd = dir;
    task_hold();
    int e = start(&c, argv[0], argc, argv, env, true);
    if (!e) c.con->live = true;                           /* it has not run yet */
#ifdef CAREOS_QA_WL
    if (!e) c.con->log = true;                            /* QA: what the Terminal shows is in the serial log too */
#endif
    task_release();
    if (e) return e + 1000;
    j->session = c.session; j->con = c.con; j->root = c.root;
    return 0;
}
u32 linux_job_read(lx_job_t *j, char *buf, u32 cap) {
    if (!j->con || !j->con->len) return 0;
    u64 f = lx_irq_save();
    u32 k = j->con->len < cap ? j->con->len : cap;
    kmemcpy(buf, j->con->out, k); j->con->len -= k; kmemmove(j->con->out, j->con->out + k, j->con->len);
    lx_irq_restore(f);
    return k;
}
bool linux_job_type(lx_job_t *j, const char *s, u32 n, bool eof) {
    if (!j->con) return false;
    u64 f = lx_irq_save();
    bool ok = j->con->nline + n <= sizeof j->con->line;
    if (ok) { kmemcpy(j->con->line + j->con->nline, s, n); j->con->nline += n; j->con->eof |= eof; }
    lx_irq_restore(f);
    return ok;
}
bool linux_job_over(const lx_job_t *j, int *code) {
    if (!j->root || j->root->state != LX_PS_ZOMBIE) return !j->root;
    u32 st = j->root->status;
    *code = (st & 0x7f) ? 128 + (int)(st & 0x7f) : (int)((st >> 8) & 0xff);
    return true;
}
bool linux_job_waiting(const lx_job_t *j) { return j->con && j->con->len; }
bool linux_job_window(const lx_job_t *j) { return wl_win_connected(j->session); }
void linux_job_drop(lx_job_t *j, bool stop) {
    if (!j->con) return;
    u64 f = lx_irq_save();
    j->con->live = false; j->con->cap = 0; j->con->log = true;
    lx_irq_restore(f);
    if (stop) linux_session_kill(j->session);
    lx_console_put(j->con); lx_proc_put(j->root);
    kmemset(j, 0, sizeof *j);
}
bool lxk_disk(void) { return lxdisk_volume() != 0; }
bool linux_program_there(const char *name) {
    char *full = (char *)kmalloc(LX_PATH_MAX); lx_node_t *n = 0;
    if (!full) return false;
    cred_t cr; kmemset(&cr, 0, sizeof cr); cr.valid = true; cr.uid = cr.euid = user_current_uid(); cr.gid = cr.egid = cr.uid; cr.caps = CAP_DEFAULT_USER;
    bool ok = !resolve(&cr, name, full, &n) && n->type == LX_NT_REG && !lx_node_access(n, &cr, ACC_X);
    if (n) lx_node_put(n);
    kfree(full);
    return ok;
}

static void append(char *out, u32 cap, const char *s) {
    u32 n = (u32)kstrlen(out);
    while (*s && n + 1 < cap) out[n++] = *s++;
    out[n] = '\0';
}

/* Split a `linux ...` command line into words. Double or single quotes keep
 * spaces inside one word (`linux busybox sh -c "echo a | wc -c"`); inside
 * double quotes a backslash escapes " and \\. Edits line in place. */
int linux_split_args(char *line, char **argv, int max) {
    int argc = 0;
    char *p = line;
    while (*p && argc < max) {
        while (*p == ' ') p++;
        if (!*p) break;
        char *w = p, *o = p;
        argv[argc++] = w;
        while (*p && *p != ' ') {
            if (*p == '"' || *p == '\'') {
                char q = *p++;
                while (*p && *p != q) {
                    if (q == '"' && *p == '\\' && (p[1] == '"' || p[1] == '\\')) p++;
                    *o++ = *p++;
                }
                if (*p) p++;
            } else *o++ = *p++;
        }
        if (*p) p++;
        *o = 0;
    }
    return argc;
}

void linux_command(fs_node_t *cwd, int argc, char **argv, char *out, u32 cap) {
    (void)cwd;
    if (argc < 2) { kstrncpy(out, "usage: linux <program> [args...]\n", cap - 1); return; }
    char buf[4096];
    int left = 0;
    int rc = run(argv[1], argc - 1, argv + 1, "", wl_win_env(), buf, sizeof buf, &left);
    out[0] = '\0';
    if (rc <= -1000) {
        append(out, cap, "linux: "); append(out, cap, argv[1]); append(out, cap, ": ");
        append(out, cap, lx_exec_error(rc + 1000));
        append(out, cap, "\n");
        return;
    }
    append(out, cap, buf);
    if (rc) { char t[32]; ksprintf(t, "[exit %d]\n", rc); append(out, cap, t); }
    if (left == LATE) { append(out, cap, argv[1]); append(out, cap, " goes on in the background until it is done or you log out\n"); }
}

#ifdef CAREOS_LINUX_SELFTEST
static bool has_text(const char *s, const char *w) {
    u32 n = (u32)kstrlen(w);
    for (; *s; s++) if (!kstrncmp(s, w, n)) return true;
    return false;
}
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

#ifdef CAREOS_LINUX_SELFTEST
/* The Linux disk and the page cache, below the guest file layer. */
static int st_fill(void *obj, u64 index, u8 *page) {
    ext2v_inode_t *in = (ext2v_inode_t *)obj;
    kmemset(page, 0, PAGE_SIZE);
    return ext2v_read(lxdisk_volume(), in, index * PAGE_SIZE, page, PAGE_SIZE) < 0 ? -LX_EIO : 0;
}
static int pcache_selftest(void) {                         /* before any Linux program: nobody else is at the disk */
    ext2v_t *v = lxdisk_volume();
    ext2v_inode_t in;
    u32 ino = EXT2V_ROOT;
    static const char *const path[] = { "opt", "careos-test", "hello.txt" };
    for (u32 i = 0; i < 3; i++)
        if (ext2v_inode(v, ino, &in) || ext2v_lookup(v, &in, path[i], kstrlen(path[i]), &ino)) return __LINE__;
    if (ext2v_inode(v, ino, &in)) return __LINE__;
    u64 h0, h1, m0, m1;
    pc_stats(0, &h0, &m0);
    u32 a = pc_get(0x7E57ULL << 32 | ino, 0, st_fill, &in);
    u32 b = pc_get(0x7E57ULL << 32 | ino, 0, st_fill, &in);
    pc_stats(0, &h1, &m1);
    int rc = 0;
    if (a == PC_FAIL || a != b) rc = __LINE__;
    else if (h1 != h0 + 1 || m1 != m0 + 1) rc = __LINE__;
    else if (kstrncmp((const char *)(uintptr_t)((u64)a * PAGE_SIZE), "hello from the linux disk\n", 26)) rc = __LINE__;
    if (a != PC_FAIL) page_ref_put(a);
    if (b != PC_FAIL) page_ref_put(b);
    return rc;
}
#endif

#ifdef CAREOS_LINUX_SELFTEST
/* CareOS's own network stack at work while a Linux program downloads. */
static volatile bool s_native_stop, s_native_done;
static volatile u32 s_native_ok, s_native_bad;
static void native_fetcher(void) {
    static char resp[2048];
    while (!s_native_stop) {
        int r = http_get("10.0.2.2", 18080, "/hello", resp, sizeof resp);     /* takes the network lock itself */
        if (r > 0 && has_text(resp, "hello over tls")) s_native_ok++; else s_native_bad++;
        task_sleep_until(timer_ms() + 10);
    }
    s_native_done = true;
    task_exit();
}
/* The adapter's neighbours are forgotten every few ms while programs end with connections open. */
static void arp_wiper(void) {
    while (!s_native_stop) { net_arp_flush(); task_sleep_until(timer_ms() + 3); }
    s_native_done = true;
    task_exit();
}
static void lock_holder(void) { net_lock(); s_native_done = true; for (;;) task_sleep_until(timer_ms() + 1000); }
static void lock_lost(void) {                  /* a task killed while it has the network does not keep it */
    s_native_done = false;
    int t = task_create("x_lock", lock_holder);
    for (u32 t0 = timer_ms(); !s_native_done && timer_ms() - t0 < 2000; ) task_sleep_until(timer_ms() + 5);
    bool busy = !net_trylock();
    if (!busy) net_unlock();
    task_kill(t);
    bool got = false;
    for (u32 t0 = timer_ms(); !got && timer_ms() - t0 < 500; ) if (!(got = net_trylock())) task_sleep_until(timer_ms() + 5);
    if (got) net_unlock();
    report("net-lock", t >= 0 && s_native_done && busy && got ? 0 : 1, "");
}
/* One task is in the middle of a disk transfer when another, with interrupts
 * off as in a page fault, wants the disk too: it has to let the first one go on. */
static volatile bool s_disk_held;
static int slow_read(void *ctx, u64 lba, u32 n, void *b) { (void)ctx; (void)lba; (void)n; (void)b; s_disk_held = true; task_sleep_until(timer_ms() + 30); return 0; }
static int quick_read(void *ctx, u64 lba, u32 n, void *b) { (void)ctx; (void)lba; (void)n; (void)b; return 0; }
static blk_dev_t s_slow = { .name = "slow", .sectors = 8, .read = slow_read }, s_quick = { .name = "quick", .sectors = 8, .read = quick_read };
static void disk_holder(void) { u8 b[512]; blk_read(&s_slow, 0, 1, b); s_native_done = true; task_exit(); }
static void disk_lock(void) {
    s_disk_held = s_native_done = false;
    int t = task_create("x_disk", disk_holder), r = -1; u8 b[512];
    for (u32 t0 = timer_ms(); !s_disk_held && timer_ms() - t0 < 2000; ) task_yield();
    if (s_disk_held) { u64 f = lx_irq_save(); r = blk_read(&s_quick, 0, 1, b); lx_irq_restore(f); }
    for (u32 t0 = timer_ms(); !s_native_done && timer_ms() - t0 < 2000; ) task_sleep_until(timer_ms() + 5);
    report("disk-lock", t >= 0 && !r && s_native_done ? 0 : 1, "");
}
/* A timer that ran out and that nobody reads must not keep the others awake. */
static void timer_past(void) {
    lx_event_t *e = lx_event_new(0, false);
    if (!e) { report("timer-past", 1, ""); return; }
    u64 f = lx_irq_save();
    u32 now = timer_ms();
    e->timer = true; lx_timer_arm(e, now - 5);
    lx_timer_soonest(now + 20);                  /* may say "now", once */
    bool ok = lx_timer_soonest(now + 20) == now + 20 && e->count == 1;
    lx_irq_restore(f);
    lx_timer_forget(e); kfree(e);
    report("timer-past", ok ? 0 : 1, "");
}
/* Programs that go on by themselves, beside one that is waited for. */
static bool gone(u32 id, u32 ms) { for (u32 t0 = timer_ms(); linux_session_alive(id); task_sleep_until(timer_ms() + 5)) if (timer_ms() - t0 > ms) return false; return true; }
static void background(void) {
    static char o[256];
    char *sl[1] = { (char *)"x_sleeper" }, *ec[3] = { (char *)"busybox", (char *)"echo", (char *)"beside" }, *no[1] = { (char *)"x_nothing" };
    u32 a = 0, b = 0, c = 0; int bad = 0;
#define WANT(x) do { if (!bad && !(x)) bad = __LINE__; } while (0)
    WANT(linux_start("x_nothing", 1, no, 0, &c) <= -1000 && !c);
    WANT(!linux_start("x_sleeper", 1, sl, 0, &a) && !linux_start("x_sleeper", 1, sl, 0, &b) && a && b && a != b);
    task_sleep_until(timer_ms() + 300);
    WANT(linux_run("busybox", 3, ec, "", o, sizeof o) == 0 && !kstrcmp(o, "beside\n"));
    WANT(linux_session_alive(a) && linux_session_alive(b));
    linux_session_kill(a);
    WANT(gone(a, 1000) && linux_session_alive(b));
    linux_kill_all();
    WANT(gone(b, 100) && !lx_procs_left());
    char *ec1[3] = { (char *)"busybox", (char *)"echo", (char *)"from the background" };
    WANT(!linux_start("busybox", 3, ec1, 0, &c) && gone(c, 3000));      /* one that ends by itself */
#undef WANT
    report("background", bad, "");
}
static void arp_lost(char *out, u32 cap) {
    s_native_stop = s_native_done = false; net_arp_lossy = true;
    if (task_create("x_arp", arp_wiper) < 0) { report("arp-lost", 1, "no task"); return; }
    char *argv[2] = { (char *)"inet_test", (char *)"leave" };
    int rc = linux_run(argv[0], 2, argv, "", out, cap);
    s_native_stop = true; net_arp_lossy = false;
    for (u32 t0 = timer_ms(); !s_native_done && timer_ms() - t0 < 2000; ) task_sleep_until(timer_ms() + 10);
    task_sleep_until(timer_ms() + 1500);         /* the last connections close, now that answers arrive */
    report("arp-lost", rc, out);
}
static void both_stacks(char *out, u32 cap) {
    s_native_stop = s_native_done = false; s_native_ok = s_native_bad = 0;
    if (task_create("x_native", native_fetcher) < 0) { report("both-stacks", 1, "no task"); return; }
    char *argv[3] = { (char *)"/bin/bash", (char *)"-c", (char *)"curl -sSk --limit-rate 4M https://10.0.2.2:18443/big | sha256sum" };
    int rc = linux_run(argv[0], 3, argv, "", out, cap);
    s_native_stop = true;
    for (u32 t0 = timer_ms(); !s_native_done && timer_ms() - t0 < 15000; ) task_sleep_until(timer_ms() + 10);
    bool good = !rc && has_text(out, "0e3b18ec7c1684bb00bcaa65b0bf0a87352a6212c7f36f2d784b456ec00f9e87") && s_native_done && !s_native_bad && s_native_ok >= 10;
    char t[96]; ksprintf(t, "native fetches: %u good, %u bad\n", s_native_ok, s_native_bad);
    report("both-stacks", good ? 0 : 1, t);
    if (!good) report("both-stacks-linux", rc, out);
}
#endif

void linux_selftest(void) {
#ifdef CAREOS_LINUX_SELFTEST
    extern u32 blk_qa_delay;
    static char out[4096];
    fs_node_t *dir = vfs_resolve_path("/System/linux");
    serial_write("[linux-test] starting\n");
    for (u32 t0 = timer_ms(); !net_is_up() && timer_ms() - t0 < 8000; ) task_sleep_until(timer_ms() + 20);    /* DHCP */
    { char t[64]; u32 ip = net_get_ip(); ksprintf(t, "[linux-test] address %u.%u.%u.%u at %u ms\n", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, timer_ms()); serial_write(t); }
    if (lxdisk_volume()) {
        report("disk", (int)ext2v_block_size(lxdisk_volume()), "");
        disk_lock();
        report("pcache", pcache_selftest(), "");
    }
    lock_lost();
    timer_past();
    background();
    fs_node_t *more = vfs_resolve_path("/System/linux2");             /* a folder holds 32 files */
    for (u32 i = 0; dir && i < dir->child_count + (more ? more->child_count : 0); i++) {
        fs_node_t *c = i < dir->child_count ? dir->children[i] : more->children[i - dir->child_count];
        if (!c || c->type != FS_FILE) continue;
        if (!kstrncmp(c->name, "x_", 2) || !kstrcmp(c->name, "busybox") || !kstrcmp(c->name, "perm_test")) continue;
        char path[FS_PATH_MAX + 8]; ksprintf(path, i < dir->child_count ? "/careos/System/linux/%s" : "/careos/System/linux2/%s", c->name);
        char *argv[1] = { path };
        blk_qa_delay = !kstrcmp(c->name, "pipe_fault_test");       /* so that a page fault does wait for the disk */
        int rc = linux_run(path, 1, argv, "abc\n", out, sizeof out);
        blk_qa_delay = 0;
        report(c->name, rc, out);
    }
    if (vfs_resolve_path("/System/linux/busybox")) {   /* a real-world program: busybox applets */
        static const struct { const char *name, *input; int argc; const char *argv[4]; const char *want; } bb[] = {
            { "bb-echo", "",          3, { "busybox", "echo", "hi" }, "hi\n" },
            { "bb-ls",   "",          3, { "busybox", "ls", "/careos/System" }, 0 },
            { "bb-cat",  "",          3, { "busybox", "cat", "/careos/System/install-native.cl" }, 0 },
            { "bb-sh",   "",          4, { "busybox", "sh", "-c", "echo a; pwd; echo $((2+3))" }, 0 },
            { "bb-wc",   "1\n2\n3\n", 3, { "busybox", "wc", "-l" }, "3\n" },
            { "bb-pipe1", "", 4, { "busybox", "sh", "-c", "echo hello world | wc -w" }, "2\n" },
            { "bb-pipe2", "", 4, { "busybox", "sh", "-c", "ls /careos/System | sort -r | head -n 2" }, "version\nsamples\n" },
            { "bb-pipe3", "", 4, { "busybox", "sh", "-c", "for i in 1 2 3; do echo $i; done | wc -l" }, "3\n" },
            { "bb-pipe4", "", 4, { "busybox", "sh", "-c", "grep -c app_ /careos/System/install-native.cl" }, "4\n" },
        };
        for (u32 i = 0; i < sizeof bb / sizeof bb[0]; i++) {
            char *argv[4];
            for (int k = 0; k < bb[i].argc; k++) argv[k] = (char *)bb[i].argv[k];
            int rc = linux_run("busybox", bb[i].argc, argv, bb[i].input, out, sizeof out);
            report(bb[i].name, rc, out);
            if (bb[i].want && kstrcmp(out, bb[i].want)) serial_write("[linux-test]   FAIL output differs\n");
        }
    }
    if (dir && vfs_find(dir, "perm_test")) {   /* CareOS mode bits bind Linux programs too */
        fs_node_t *secret = vfs_mkfile(dir, "x_secret");
        fs_node_t *priv = vfs_mkdir(dir, "x_private");
        fs_node_t *inner = priv ? vfs_mkfile(priv, "inner") : 0;
        fs_node_t *noexec = vfs_mkfile(vfs_resolve_path("/System"), "x_noexec");      /* a folder holds 32, this one is nearly full */
        fs_node_t *prog = vfs_find(dir, "exit42");
        if (secret) { vfs_write(secret, "secret\n", 7); secret->permissions = 0600; secret->uid = secret->gid = 0; }
        if (priv) { priv->permissions = 0700; priv->uid = priv->gid = 0; }
        if (inner) { vfs_write(inner, "x", 1); inner->permissions = 0644; inner->uid = inner->gid = 0; }
        if (noexec && prog && prog->data) { vfs_write(noexec, (const char *)prog->data, prog->size); noexec->permissions = 0644; }
        if (!secret || !priv || !inner || !noexec || !prog) serial_write("[linux-test]   FAIL fixtures of perm_test\n");
        lx_vfs_mkfile_owned("/tmp/x_rootfile", 0644, 0, 0, "root\n", 5);   /* tmpfs files of root's */
        lx_vfs_mkfile_owned("/tmp/x_wonly", 0622, 0, 0, "wonly\n", 6);
        s_as_uid = 4242;                         /* an ordinary user, not an admin */
        char *argv[1] = { (char *)"perm_test" };
        int rc = linux_run("perm_test", 1, argv, "", out, sizeof out);
        report("perm_test", rc, out);
        argv[0] = (char *)"/careos/System/x_noexec";
        rc = linux_run(argv[0], 1, argv, "", out, sizeof out);
        report("noexec", rc <= -1000 ? rc + 1000 : rc, out);   /* -13: refused before loading */
        s_as_uid = -1;
        lx_vfs_unlink_path("/tmp/x_rootfile");
        lx_vfs_unlink_path("/tmp/x_wonly");
    }
    if (lxdisk_volume()) {   /* Debian's own programs, from the Linux disk */
        static const struct { const char *name; int argc; const char *argv[8]; const char *want, *has; } deb[] = {
            { "python",   3, { "/usr/bin/python3", "-c", "print('hi')" }, "hi\n", 0 },
            { "pyimport", 3, { "/usr/bin/python3", "-c",
                "import json,os,re,hashlib; print(json.dumps(sorted(os.listdir('/opt/careos-test'))[:2]))" }, 0, "[\"" },
            { "ls",       3, { "/usr/bin/ls", "-l", "/opt/careos-test" }, 0, "-> hello.txt" },
            { "cat",      2, { "/usr/bin/cat", "/opt/careos-test/chain1" }, 0, 0 },
            { "bash",     3, { "/bin/bash", "-c", "echo $((6*7)) | /usr/bin/wc -c" }, "3\n", 0 },
#define CA   "/careos/System/linux/x_ca"                  /* qa/linux/netserver.py, made anew for every run */
#define HOST "https://10.0.2.2:18443"
            { "curl-https", 5, { "/usr/bin/curl", "-sS", "--cacert", CA, HOST "/hello" }, "hello over tls\n", 0 },
            { "curl-badca", 3, { "/usr/bin/curl", "-sS", HOST "/hello" }, 0, "certificate" },
            { "py-net",   3, { "/usr/bin/python3", "-c",
                "import ssl,urllib.request as u; r=u.urlopen('" HOST "/hello',context=ssl.create_default_context(cafile='" CA "')); print(r.status,r.read())" },
                "200 b'hello over tls\\n'\n", 0 },
            { "slow_reader", 3, { "/bin/bash", "-c", "curl -sS --limit-rate 4M --cacert " CA " " HOST "/big | sha256sum" },
                "0e3b18ec7c1684bb00bcaa65b0bf0a87352a6212c7f36f2d784b456ec00f9e87  -\n", 0 },
            { "curl-dns", 6, { "/usr/bin/curl", "-sS", "-o", "/dev/null", "-w%{http_code}", "https://example.com" }, 0, 0 },
            { "sha256",   2, { "/usr/bin/sha256sum", "/opt/careos-test/hello.txt" }, 0, "  /opt/careos-test/hello.txt" },
        };
        u32 before = lx_unimpl_count;
        for (u32 i = 0; i < sizeof deb / sizeof deb[0]; i++) {
            char *argv[8];
            for (int k = 0; k < deb[i].argc; k++) argv[k] = (char *)deb[i].argv[k];
            int rc = linux_run(deb[i].argv[0], deb[i].argc, argv, "", out, sizeof out);
            report(deb[i].name, rc, out);
            if ((deb[i].want && kstrcmp(out, deb[i].want)) || (deb[i].has && !has_text(out, deb[i].has)))
                serial_write("[linux-test]   FAIL output differs\n");
        }
        both_stacks(out, sizeof out);
        arp_lost(out, sizeof out);
        report("unimplemented", (int)(lx_unimpl_count - before), "");
    }
    {   /* frames must come back after many runs, forks and copy-on-write included */
        static const char *const loop[] = { "x_leak", "fork_test", "pthread_test", "hello_dyn", "kill_blocked", "vfs_test", "mmap_file_test", "tmpfs_test", "unix_test", "epoll_test", "inet_test", "memfd_test", "timer_test" };
        static const int times[] = { 50, 10, 3, 5, 5, 5, 3, 3, 2, 2, 2, 3, 1 };
        #define NLOOP (sizeof times / sizeof times[0])
        /* One warm-up round first: the page cache and the guest node caches keep
         * what it reads for good (phase-3 ruling P3), which is not a leak. */
        u32 before = 0, hbefore = 0;
        u64 pc0 = 0, pc1 = 0;
        for (int round = 0; round < 2; round++) {
            task_sleep_until(timer_ms() + 300);        /* the network task sends the last FINs */
            u32 left = inet_settle();                  /* closed connections linger for ten seconds */
            if (left) { char l[64]; ksprintf(l, "[linux-test]   FAIL %u network endpoints left\n", left); serial_write(l); }
            if (round == 1) { before = pmm_free_count(); hbefore = kmem_used(); pc_stats(&pc0, 0, 0); }
            for (u32 k = 0; k < NLOOP; k++)
                for (int i = 0; i < (round ? times[k] : 1); i++) {
                    char *argv[1] = { (char *)loop[k] };
                    linux_run(loop[k], 1, argv, "abc\n", out, sizeof out);
                }
        }
        task_sleep_until(timer_ms() + 300);
        if (inet_settle()) serial_write("[linux-test]   FAIL network endpoints left at the end\n");
        u32 after = pmm_free_count(), hafter = kmem_used();
        pc_stats(&pc1, 0, 0);
        char t[160]; ksprintf(t, "[linux-test] leak: %u %u heap %u %u pcache %u %u\n", before, after, hbefore, hafter, (u32)pc0, (u32)pc1); serial_write(t);
        u32 d = before > after ? before - after : after - before;
        bool heap_ok = hafter <= hbefore + 16384;              /* kernel heap, not only frames */
        serial_write(d <= 16 && heap_ok ? "[linux-test] leak ok\n" : "[linux-test] LEAK\n");
    }
    int rc = native_run("/System/apps/hello", "", out, sizeof out);
    report("native-hello", rc, out);
    serial_write("[linux-test] done\n");
#endif
}
