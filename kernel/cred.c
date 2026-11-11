/* =============================================================================
 * CareOS - kernel/cred.c
 * Per-process credentials, capability mask, manifest path allow-list,
 * mode-bit access checks and the syscall denial audit trail.
 * ============================================================================= */
#include "kernel.h"

#define EACCES_ 13
#define EPERM_   1

static cred_t cred_table[MAX_TASKS];

static cred_t *slot_for_id(u32 id) {
    if (!id || id > MAX_TASKS) return NULL;
    return &cred_table[id - 1];
}

/* Index convention matches syscall.c: tid is the scheduler slot, task id = tid+1 */
cred_t *cred_of_tid(int tid) {
    if (tid < 0 || tid >= MAX_TASKS) return NULL;
    return &cred_table[tid];
}

void cred_init_task(int tid, u32 uid, u32 gid) {
    cred_t *c = cred_of_tid(tid);
    if (!c) return;
    kmemset(c, 0, sizeof *c);
    c->valid = true;
    c->uid = c->euid = uid;
    c->gid = c->egid = gid;
    c->umask = 022;
    c->caps = user_is_admin(uid) ? CAP_DEFAULT_ADMIN : CAP_DEFAULT_USER;
}

void cred_release(int tid) {
    cred_t *c = cred_of_tid(tid);
    if (c) kmemset(c, 0, sizeof *c);
}

/* NULL = trusted kernel task. A ring-3 task without credentials gets a
 * zero-capability "nobody" record so it fails closed. */
cred_t *cred_of_current(void) {
    if (task_current_cr3() == 0) return NULL;
    task_t *t = task_current();
    cred_t *c = t ? slot_for_id(t->id) : NULL;
    static cred_t nobody = { .valid = true, .uid = CRED_NOBODY, .gid = CRED_NOBODY,
                             .euid = CRED_NOBODY, .egid = CRED_NOBODY, .caps = 0, .umask = 077 };
    return (c && c->valid) ? c : &nobody;
}

int cred_set_caps(int tid, u32 caps) {
    cred_t *c = cred_of_tid(tid);
    if (!c || !c->valid) return -1;
    c->caps &= caps;                     /* can only narrow */
    return 0;
}

int cred_fs_allow(int tid, const char *prefix, bool write) {
    cred_t *c = cred_of_tid(tid);
    if (!c || !c->valid || !prefix || prefix[0] != '/') return -1;
    c->fs_restricted = true;
    if (c->fs_nrules >= CRED_FS_RULES || kstrlen(prefix) >= CRED_FS_PATH) return -1;
    kstrcpy(c->fs_rules[c->fs_nrules].prefix, prefix);
    c->fs_rules[c->fs_nrules].write = write;
    c->fs_nrules++;
    return 0;
}

bool cred_has_cap(const cred_t *c, u32 cap) { return !c || (c->caps & cap) == cap; }
bool cred_current_has_cap(u32 cap) { return cred_has_cap(cred_of_current(), cap); }

/* Prefix match on a path-component boundary. */
int cred_fs_path_ok(const cred_t *c, const char *path, bool write) {
    if (!c || !c->fs_restricted) return 0;
    for (u32 i = 0; i < c->fs_nrules; i++) {
        u32 n = (u32)kstrlen(c->fs_rules[i].prefix);
        if (kstrncmp(path, c->fs_rules[i].prefix, n)) continue;
        if (path[n] && path[n] != '/' && (n == 0 || c->fs_rules[i].prefix[n - 1] != '/')) continue;
        if (write && !c->fs_rules[i].write) continue;
        return 0;
    }
    return -EACCES_;
}

int vfs_access(const cred_t *c, const fs_node_t *n, u32 want) {
    if (!c) return 0;                                   /* kernel task */
    if (!n) return -2;
    want &= 7;
    u32 perm = n->permissions & 0777;
    if (c->caps & CAP_DAC_OVERRIDE) {
        /* Like Unix root: rwx on anything, but exec needs at least one x bit. */
        if ((want & ACC_X) && n->type == FS_FILE && !(perm & 0111)) return -EACCES_;
        return 0;
    }
    u32 shift = (c->euid == n->uid) ? 6 : (c->egid == n->gid ? 3 : 0);
    u32 bits = (perm >> shift) & 7;
    return (bits & want) == want ? 0 : -EACCES_;
}

int vfs_access_path(const cred_t *c, const fs_node_t *n, u32 want) {
    if (!c) return 0;
    for (const fs_node_t *d = n ? n->parent : NULL; d; d = d->parent)
        if (vfs_access(c, d, ACC_X)) return -EACCES_;
    return vfs_access(c, n, want);
}

bool vfs_enforce(const fs_node_t *n, u32 want) {
    cred_t *c = cred_of_current();
    if (!c) return true;
    if (vfs_access_path(c, n, want) == 0) return true;
    cred_audit_deny("vfs", "mode bits");
    return false;
}

int vfs_chmod(fs_node_t *n, u32 mode) {
    if (!n) return -2;
    cred_t *c = cred_of_current();
    if (c && !(c->caps & CAP_DAC_OVERRIDE) && c->euid != n->uid) return -EPERM_;
    n->permissions = mode & 0777;
    if (n->inode_num) return ext2_set_attrs(n->inode_num, n->permissions, n->uid, n->gid) ? -5 : 0;
    return 0;
}

int vfs_chown(fs_node_t *n, u32 uid, u32 gid) {
    if (!n) return -2;
    cred_t *c = cred_of_current();
    if (c && !(c->caps & CAP_CHOWN)) return -EPERM_;
    n->uid = uid; n->gid = gid;
    if (n->inode_num) return ext2_set_attrs(n->inode_num, n->permissions, uid, gid) ? -5 : 0;
    return 0;
}

/* New nodes belong to whoever created them: the calling ring-3 task, else the
 * logged-in desktop user. Persisted for ext2-backed nodes. */
void vfs_set_owner_current(fs_node_t *n) {
    if (!n) return;
    cred_t *c = cred_of_current();
    u32 uid = c ? c->euid : user_current_uid();
    u32 gid = c ? c->egid : uid;
    if (uid == CRED_NOBODY && !c) { uid = 0; gid = 0; }  /* pre-login boot */
    n->uid = uid; n->gid = gid;
    if (n->inode_num) ext2_set_attrs(n->inode_num, n->permissions, uid, gid);
}

/* ── Audit trail ────────────────────────────────────────────────────────── */
#define AUDIT_RING 32
static struct { u32 tid, uid; const char *sc, *why; } audit[AUDIT_RING];
static u32 audit_n;

void cred_audit_deny(const char *syscall, const char *why) {
    task_t *t = task_current();
    cred_t *c = cred_of_current();
    u32 i = audit_n++ % AUDIT_RING;
    audit[i].tid = t ? t->id : 0;
    audit[i].uid = c ? c->euid : 0;
    audit[i].sc = syscall; audit[i].why = why;
    serial_write("[perm] deny ");
    serial_write(syscall);
    serial_write(": ");
    serial_write(why);
    serial_write("\n");
}
u32 cred_audit_count(void) { return audit_n; }
